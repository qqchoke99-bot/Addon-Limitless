// Packet-based script-event approach adapted from TaCZLevi M17 R2
// (https://github.com/1999before2000/TaCZLevi, GPL-3.0), EngineAnchors.cpp.
// The .62 addresses below are separately checked against the reference ELF;
// M17's .66 addresses cannot be used on this target.
#include "android/ScriptEventBridge.h"
#include "android/HeldItemProbe.h"
#include "android/ModuleMap.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

#if defined(__ANDROID__) && defined(__aarch64__)
#include <elf.h>
#include <jni.h>
#include <link.h>
#include <mutex>
#endif

namespace tacz::android {
#if defined(__ANDROID__) && defined(__aarch64__)
namespace {
constexpr std::array<unsigned char, 20> kBuildId{
    0xc6,0x0f,0xa3,0x29,0x08,0x01,0x9e,0xec,0xae,0x39,
    0xeb,0xfe,0x7b,0xac,0x57,0x55,0xdc,0x35,0xcd,0xe2};
constexpr std::uintptr_t kGetSender = 0x09b94f84;
constexpr std::uintptr_t kSendServer = 0x0cc89c04;
constexpr std::uintptr_t kCreatePacket = 0x0cc2d31c;
constexpr std::uintptr_t kCommandConstructor = 0x0c75a638;
constexpr std::array<unsigned char, 8> kGetBytes{0x00,0xe4,0x40,0xf9,0xc0,0x03,0x5f,0xd6};
constexpr std::array<unsigned char, 48> kSendBytes{
    0xfd,0x7b,0xbd,0xa9,0xfc,0x57,0x01,0xa9,0xf4,0x4f,0x02,0xa9,0xfd,0x03,0x00,0x91,
    0xff,0xc3,0x08,0xd1,0x54,0xd0,0x3b,0xd5,0x88,0x16,0x40,0xf9,0xa8,0x83,0x1f,0xf8,
    0x08,0x60,0x40,0x39,0x28,0x40,0x00,0x39,0x08,0x28,0x40,0xb9,0x28,0x09,0x00,0x35};
constexpr std::array<unsigned char, 36> kCreateBytes{
    0x1f,0xa4,0x05,0x71,0x08,0x01,0x00,0x54,0xe9,0x03,0x00,0x2a,0x6a,0x20,0xfb,0xb0,
    0x4a,0x81,0x16,0x91,0x8b,0x00,0x00,0x10,0x4c,0x79,0x69,0x78,0x6b,0x09,0x0c,0x8b,
    0x60,0x01,0x1f,0xd6};
constexpr std::array<unsigned char, 32> kCtorBytes{
    0xff,0x43,0x02,0xd1,0xfd,0x7b,0x06,0xa9,0xf5,0x3b,0x00,0xf9,0xf4,0x4f,0x08,0xa9,
    0xfd,0x83,0x01,0x91,0x00,0xe4,0x00,0x6f,0x55,0xd0,0x3b,0xd5,0xf4,0x03,0x00,0x91};
using GetSender = void* (*)(void*);
using SendServer = void (*)(void*, void*);
using CreatePacket = std::shared_ptr<void> (*)(int);
GetSender gGetSender = nullptr;
SendServer gSendServer = nullptr;
CreatePacket gCreatePacket = nullptr;
std::mutex gJavaMutex;
JavaVM* gVm = nullptr;
jclass gInputClass = nullptr;
jmethodID gHud = nullptr, gMenu = nullptr, gPause = nullptr;

// ELF note data is read through process_vm_readv rather than trusting offsets.
struct NoteSearch { std::uintptr_t base; bool matched = false; };
int findBuildId(dl_phdr_info* info, size_t, void* opaque) {
    auto& search = *static_cast<NoteSearch*>(opaque);
    if (static_cast<std::uintptr_t>(info->dlpi_addr) != search.base) return 0;
    for (size_t i = 0; i < info->dlpi_phnum; ++i) {
        auto const& ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_NOTE || ph.p_memsz > 65536) continue;
        std::uintptr_t at = search.base + ph.p_vaddr;
        std::size_t left = ph.p_memsz;
        while (left >= sizeof(Elf64_Nhdr)) {
            Elf64_Nhdr h{};
            if (!safeReadProcessMemory(at, &h, sizeof(h))) break;
            at += sizeof(h); left -= sizeof(h);
            auto const nameSize = (static_cast<std::size_t>(h.n_namesz) + 3) & ~std::size_t(3);
            auto const descSize = (static_cast<std::size_t>(h.n_descsz) + 3) & ~std::size_t(3);
            if (nameSize > left || descSize > left - nameSize) break;
            if (h.n_type == NT_GNU_BUILD_ID && h.n_namesz == 4 && h.n_descsz == kBuildId.size()) {
                std::array<char, 4> name{};
                std::array<unsigned char, 20> id{};
                if (safeReadProcessMemory(at, name.data(), name.size()) &&
                    safeReadProcessMemory(at + nameSize, id.data(), id.size()) &&
                    name == std::array<char, 4>{'G','N','U','\0'} && id == kBuildId)
                    search.matched = true;
            }
            at += nameSize + descSize; left -= nameSize + descSize;
        }
    }
    return 1;
}

template <std::size_t N>
bool match(Module const& module, std::uintptr_t rva, std::array<unsigned char, N> const& expected) {
    auto const addr = module.base() + rva;
    std::array<unsigned char, N> actual{};
    return module.containsExecutable(addr, N) && safeReadProcessMemory(addr, actual.data(), N) && actual == expected;
}

// Only use public Java methods; if the launcher class or any method is absent,
// do not generate fire events. The global class ref is process-lifetime.
struct Env {
    JNIEnv* env = nullptr;
    JavaVM* vm = nullptr;
    bool attached = false;
    explicit Env(JavaVM* p) : vm(p) {
        if (!vm) return;
        auto status = vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
        if (status == JNI_EDETACHED) {
            if (vm->AttachCurrentThread(&env, nullptr) == JNI_OK) attached = true;
            else env = nullptr;
        } else if (status != JNI_OK) env = nullptr;
    }
    ~Env() { if (attached) vm->DetachCurrentThread(); }
};
bool clearException(JNIEnv* e) {
    if (!e->ExceptionCheck()) return false;
    e->ExceptionClear();
    return true;
}
bool loadInputClass(JNIEnv* env) {
    if (gInputClass) return true;
    auto local = env->FindClass("org/levimc/launcher/preloader/PreloaderInput");
    if (clearException(env) || !local) return false;
    auto hud = env->GetStaticMethodID(local, "isHudScreenOpen", "()Z");
    if (clearException(env) || !hud) { env->DeleteLocalRef(local); return false; }
    auto menu = env->GetStaticMethodID(local, "isShowingMenu", "()Z");
    if (clearException(env) || !menu) { env->DeleteLocalRef(local); return false; }
    auto pause = env->GetStaticMethodID(local, "isPauseMenuOpen", "()Z");
    if (clearException(env) || !pause) { env->DeleteLocalRef(local); return false; }
    auto global = static_cast<jclass>(env->NewGlobalRef(local));
    env->DeleteLocalRef(local);
    if (clearException(env) || !global) return false;
    gInputClass = global; gHud = hud; gMenu = menu; gPause = pause;
    return true;
}
} // namespace
#endif

void setScriptBridgeJavaVm(void* vm) noexcept {
#if defined(__ANDROID__) && defined(__aarch64__)
    std::lock_guard lock(gJavaMutex);
    gVm = static_cast<JavaVM*>(vm);
    Env env(gVm);
    if (env.env) (void)loadInputClass(env.env);
#else
    (void)vm;
#endif
}

bool initializeScriptEventBridge(Module const& module) noexcept {
#if defined(__ANDROID__) && defined(__aarch64__)
    gGetSender = nullptr; gSendServer = nullptr; gCreatePacket = nullptr;
    NoteSearch search{module.base()};
    dl_iterate_phdr(findBuildId, &search);
    if (!search.matched || !match(module, kGetSender, kGetBytes) ||
        !match(module, kSendServer, kSendBytes) || !match(module, kCreatePacket, kCreateBytes) ||
        !match(module, kCommandConstructor, kCtorBytes)) return false;
    gGetSender = reinterpret_cast<GetSender>(module.base() + kGetSender);
    gSendServer = reinterpret_cast<SendServer>(module.base() + kSendServer);
    gCreatePacket = reinterpret_cast<CreatePacket>(module.base() + kCreatePacket);
    return true;
#else
    (void)module; return false;
#endif
}

bool scriptBridgeHudReady() noexcept {
#if defined(__ANDROID__) && defined(__aarch64__)
    std::lock_guard lock(gJavaMutex);
    Env env(gVm);
    if (!env.env || !loadInputClass(env.env)) return false;
    bool const hud = env.env->CallStaticBooleanMethod(gInputClass, gHud) == JNI_TRUE;
    if (clearException(env.env)) return false;
    bool const menu = env.env->CallStaticBooleanMethod(gInputClass, gMenu) == JNI_TRUE;
    if (clearException(env.env)) return false;
    bool const pause = env.env->CallStaticBooleanMethod(gInputClass, gPause) == JNI_TRUE;
    if (clearException(env.env)) return false;
    return hud && !menu && !pause;
#else
    return false;
#endif
}

bool sendScriptEvent(void* client, std::uintptr_t clientVtable, std::string_view command) noexcept {
#if defined(__ANDROID__) && defined(__aarch64__)
    if (!gGetSender || !gSendServer || !gCreatePacket || !client || !clientVtable ||
        (command != "/scriptevent taczf:f 1" &&
         command != "/scriptevent taczf:s 1" &&
         command != "/scriptevent taczf:r 1")) return false;
    std::uintptr_t actualVtable = 0;
    if (!safeReadProcessMemory(reinterpret_cast<std::uintptr_t>(client), &actualVtable, sizeof(actualVtable)) ||
        actualVtable != clientVtable) return false;
    void* sender = gGetSender(client);
    std::uintptr_t senderVtable = 0;
    if (!sender || !safeReadProcessMemory(reinterpret_cast<std::uintptr_t>(sender), &senderVtable, sizeof(senderVtable)) ||
        !senderVtable) return false;
    try {
        // M17 uses id 0x4d and these payload fields. The .62 constructor has
        // independently matching fields at object offsets 0x30, 0x48, 0x84.
        auto packet = gCreatePacket(0x4d);
        if (!packet) return false;
        auto* p = static_cast<std::byte*>(packet.get());
        // The engine and this mod do not share a C++ runtime. Use only short
        // commands and the observed libc++ short-string representation, so no
        // allocator-owned string buffer crosses that boundary. Refuse a packet
        // whose constructor did not produce an empty string.
        std::array<unsigned char, 24> original{}, shortString{};
        if (command.size() > 22 ||
            !safeReadProcessMemory(reinterpret_cast<std::uintptr_t>(p + 0x30),
                                   original.data(), original.size()) || original[0] != 0)
            return false;
        shortString[0] = static_cast<unsigned char>(command.size() << 1);
        std::memcpy(shortString.data() + 1, command.data(), command.size());
        std::memcpy(p + 0x30, shortString.data(), shortString.size());
        *reinterpret_cast<std::uint8_t*>(p + 0x48) = 0; // player origin
        *reinterpret_cast<bool*>(p + 0x84) = true;
        gSendServer(sender, packet.get());
        return true; // sent, not proof the server accepted/executed it
    } catch (...) { return false; }
#else
    (void)client; (void)clientVtable; (void)command; return false;
#endif
}
} // namespace tacz::android
