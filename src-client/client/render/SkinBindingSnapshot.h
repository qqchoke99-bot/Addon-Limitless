#pragma once

#include <array>
#include <string>
#include "client/render/SkinBindingMemory.h"
#include "model/SkinMetadataRules.h"
#include "model/SkinPixelRules.h"
#include "mc/world/actor/player/AnimatedImageData.h"
#include "mc/world/actor/player/SerializedPersonaPieceHandle.h"
#include "mc/world/actor/player/SerializedSkinImpl.h"
#include "mc/world/actor/player/SerializedSkinRef.h"

namespace tacz::client::render::skinsnapshot {
using namespace skinmemory;
using Owner = std::shared_ptr<SerializedSkinRef::SerializedSkinWrapper>;

struct StringHeader { char storage[16]; uint64_t size, capacity; };
struct VectorHeader { uintptr_t begin, end, capacity; };
struct MapHeader { uintptr_t head; uint64_t size; };
struct ImageHeader {
    uint32_t format, width, height, depth;
    uint8_t usage, alpha, padding[6];
    uintptr_t deleter, data;
    uint64_t bytes;
};
static_assert(sizeof(StringHeader) == sizeof(std::string));
static_assert(sizeof(VectorHeader) == sizeof(std::vector<AnimatedImageData>));
static_assert(sizeof(Json::Value::ArrayValues) == sizeof(VectorHeader));
static_assert(sizeof(Json::Value::ObjectValues) == sizeof(MapHeader));
static_assert(sizeof(Json::Value::ValueHolder) == 8);
static_assert(sizeof(ImageHeader) == sizeof(SkinImage));
static_assert(offsetof(ImageHeader, data) == offsetof(mce::Image, mImageBytes) + sizeof(uintptr_t));
static_assert(offsetof(ImageHeader, bytes) == offsetof(mce::Image, mImageBytes) + 2 * sizeof(uintptr_t));
static_assert(offsetof(SerializedSkinRef::SerializedSkinWrapper, mObject) == 0);

inline bool string(void const* object, size_t offset, std::string& out) {
    StringHeader header{}, after{};
    if (!field(object, offset, header) || !model::stringLooksValid(header.size, header.capacity)) return false;
    std::array<char, 2048> bytes{};
    if (header.capacity == 15) std::memcpy(bytes.data(), header.storage, static_cast<size_t>(header.size));
    else {
        uintptr_t buffer = 0;
        std::memcpy(&buffer, header.storage, sizeof(buffer));
        if (!readable(reinterpret_cast<void const*>(buffer), header.capacity + 1)
            || !copy(bytes.data(), reinterpret_cast<void const*>(buffer), header.size)) return false;
    }
    if (!field(object, offset, after) || std::memcmp(&header, &after, sizeof(header))) return false;
    out.assign(bytes.data(), static_cast<size_t>(header.size));
    return true;
}

inline bool emptyVector(void const* object, size_t offset, size_t stride, bool& empty) {
    VectorHeader vector{};
    if (!field(object, offset, vector)
        || !model::vectorRangeLooksValid(vector.begin, vector.end, vector.capacity, stride)
        || !readable(reinterpret_cast<void const*>(vector.begin), vector.capacity - vector.begin)) return false;
    empty = vector.begin == vector.end;
    return true;
}

inline bool jsonMetadata(void const* object, size_t offset, bool& empty, uint8_t& type, uint32_t& size) {
    uint64_t holder = 0;
    if (!field(object, offset + offsetof(Json::Value, type_), type)
        || !model::jsonTypeLooksValid(type)
        || !field(object, offset + offsetof(Json::Value, value_), holder)) {
        return false;
    }
    switch (static_cast<Json::ValueType>(type)) {
    case Json::ValueType::NullValue:
        empty = true;
        size = 0;
        return true;
    case Json::ValueType::IntValue:
    case Json::ValueType::UintValue:
    case Json::ValueType::RealValue:
    case Json::ValueType::StringValue:
    case Json::ValueType::BooleanValue:
        empty = false;
        size = 0;
        return true;
    case Json::ValueType::ArrayValue: {
        if (!holder) {
            empty = true;
            size = 0;
            return true;
        }
        VectorHeader vec{};
        if (!copy(&vec, reinterpret_cast<void const*>(holder), sizeof(VectorHeader))
            || !model::vectorRangeLooksValid(vec.begin, vec.end, vec.capacity, sizeof(Json::Value*))) {
            return false;
        }
        uint64_t const count = (vec.end - vec.begin) / sizeof(Json::Value*);
        if (count > 0xffffffffu) return false;
        size = static_cast<uint32_t>(count);
        empty = (size == 0);
        return true;
    }
    case Json::ValueType::ObjectValue: {
        if (!holder) {
            empty = true;
            size = 0;
            return true;
        }
        MapHeader map{};
        if (!copy(&map, reinterpret_cast<void const*>(holder), sizeof(MapHeader))
            || map.size > 0x1000000u
            || (map.head && !readable(reinterpret_cast<void const*>(map.head), sizeof(uintptr_t)))) {
            return false;
        }
        size = static_cast<uint32_t>(map.size);
        empty = (size == 0);
        return true;
    }
    default:
        return false;
    }
}

inline bool owner(SerializedSkinRef const* ref, Owner& out) {
    if (!ref || !readable(ref, sizeof(*ref))) return false;
    // Do not use sizeof(ThreadOwner): its SDK tail describes removed fields.
    return retainChecked(out, &ref->mSkinImpl, sizeof(SerializedSkinImpl));
}

inline model::SkinOwnerIdentity identity(Owner const& owner) {
    SharedHeader header{};
    std::memcpy(&header, static_cast<void const*>(&owner), sizeof(header)); // our own already retained object
    return {header.object, header.control};
}

struct Metadata : model::SkinMetadataFields {
    std::string id, geometry;
    uint32_t width = 0, height = 0;
    uint8_t arm = 3;
    model::SkinPixelHeader image;
};

inline bool metadata(Owner const& owner, Metadata& out) {
    auto object = static_cast<void const*>(owner.get()); // mObject offset zero, no stale tail
    uint8_t persona = 0;
    StringHeader animation{}, animationAfter{};
    ImageHeader image{};
    if (!readable(object, sizeof(SerializedSkinImpl))
        || !string(object, offsetof(SerializedSkinImpl, mFullId), out.id)
        || !string(object, offsetof(SerializedSkinImpl, mDefaultGeometryName), out.geometry)
        || !field(object, offsetof(SerializedSkinImpl, mAnimationData), animation)
        || !model::stringLooksValid(animation.size, animation.capacity)
        || !field(object, offsetof(SerializedSkinImpl, mAnimationData), animationAfter)
        || std::memcmp(&animation, &animationAfter, sizeof(animation))
        || !field(object, offsetof(SerializedSkinImpl, mSkinImage), image)
        || !field(object, offsetof(SerializedSkinImpl, mArmSizeType), out.arm)
        || out.arm > 3 || !field(object, offsetof(SerializedSkinImpl, mIsPersona), persona)
        || !model::boolLooksValid(persona)
        || !emptyVector(object, offsetof(SerializedSkinImpl, mSkinAnimatedImages), sizeof(AnimatedImageData), out.imagesEmpty)
        || !emptyVector(object, offsetof(SerializedSkinImpl, mPersonaPieces), sizeof(SerializedPersonaPieceHandle), out.piecesEmpty)
        || !jsonMetadata(object, offsetof(SerializedSkinImpl, mGeometryData), out.geometryEmpty, out.geometryType, out.geometrySize)
        || !jsonMetadata(object, offsetof(SerializedSkinImpl, mGeometryDataMutable), out.mutableEmpty, out.mutableType, out.mutableSize)) return false;
    out.width = image.width; out.height = image.height;
    // Pixel validation belongs to SkinPixelRules; malformed image data must not
    // permanently disable the metadata observer or reach an allocation.
    out.image = {image.format, image.width, image.height, image.depth, image.usage, image.alpha, image.bytes};
    out.persona = persona != 0;
    out.animationEmpty = animation.size == 0;
    return true;
}
} // namespace tacz::client::render::skinsnapshot
