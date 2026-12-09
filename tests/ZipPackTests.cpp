#include <doctest/doctest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include <zlib.h>

#include "pack/GunPackLoader.h"
#include "pack/ZipPackSource.h"

namespace {

namespace fs = std::filesystem;

void pushU16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void pushU32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void pushU64(std::vector<uint8_t>& out, uint64_t v) {
    pushU32(out, static_cast<uint32_t>(v & 0xFFFFFFFFu));
    pushU32(out, static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFu));
}

struct ZipSpecEntry {
    std::string name;
    std::string payload;
    uint16_t    method            = 8; // 0 = STORED, 8 = DEFLATED
    bool        corruptCrc        = false;
    bool        forceZip64Extra   = false;
    uint64_t    overrideUncompSize = UINT64_MAX;
    bool        useRawPayload     = false;
};

std::vector<uint8_t> rawDeflate(std::string_view input) {
    z_stream zs{};
    REQUIRE(::deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) == Z_OK);
    struct Guard {
        z_stream& s;
        ~Guard() { ::deflateEnd(&s); }
    } guard{zs};

    std::vector<uint8_t> buf(input.size() + 64);
    zs.next_in  = reinterpret_cast<Bytef*>(const_cast<char*>(input.data()));
    zs.avail_in = static_cast<uInt>(input.size());
    zs.next_out  = buf.data();
    zs.avail_out = static_cast<uInt>(buf.size());

    int ret = ::deflate(&zs, Z_FINISH);
    while (ret == Z_OK) {
        size_t oldSize = buf.size();
        buf.resize(oldSize * 2);
        zs.next_out  = buf.data() + oldSize;
        zs.avail_out = static_cast<uInt>(buf.size() - oldSize);
        ret          = ::deflate(&zs, Z_FINISH);
    }
    REQUIRE(ret == Z_STREAM_END);
    buf.resize(zs.total_out);
    return buf;
}

std::vector<uint8_t> buildZipBytes(
    std::vector<ZipSpecEntry> const& entries,
    bool                             writeZip64Eocd = false,
    std::string_view                 archiveComment = {}
) {
    struct CdRecord {
        std::string          name;
        uint16_t             method;
        uint32_t             crc;
        uint64_t             compSize;
        uint64_t             uncompSize;
        uint64_t             localOffset;
        bool                 forceZip64Extra;
    };

    std::vector<uint8_t>  archive;
    std::vector<CdRecord> cdRecords;
    cdRecords.reserve(entries.size());

    for (auto const& entry : entries) {
        std::vector<uint8_t> compressed;
        if (entry.useRawPayload || entry.method == 0) {
            compressed.assign(entry.payload.begin(), entry.payload.end());
        } else if (entry.method == 8) {
            compressed = rawDeflate(entry.payload);
        } else {
            compressed.assign(entry.payload.begin(), entry.payload.end());
        }

        uint32_t crc = entry.payload.empty()
            ? 0u
            : static_cast<uint32_t>(::crc32_z(0L, reinterpret_cast<Bytef const*>(entry.payload.data()), entry.payload.size()));
        if (entry.corruptCrc) {
            crc ^= 0xDEADBEEFu;
        }

        uint64_t const localOffset = archive.size();
        uint64_t const compSize    = compressed.size();
        uint64_t const uncompSize  = entry.overrideUncompSize != UINT64_MAX ? entry.overrideUncompSize : entry.payload.size();

        // Local File Header (30 bytes)
        pushU32(archive, 0x04034b50u);
        pushU16(archive, 20);
        pushU16(archive, 0);
        pushU16(archive, entry.method);
        pushU16(archive, 0);
        pushU16(archive, 0);
        pushU32(archive, crc);
        pushU32(archive, static_cast<uint32_t>(std::min<uint64_t>(compSize, 0xFFFFFFFFu)));
        pushU32(archive, static_cast<uint32_t>(std::min<uint64_t>(uncompSize, 0xFFFFFFFFu)));
        pushU16(archive, static_cast<uint16_t>(entry.name.size()));
        pushU16(archive, 0); // local extra len
        archive.insert(archive.end(), entry.name.begin(), entry.name.end());
        archive.insert(archive.end(), compressed.begin(), compressed.end());

        cdRecords.push_back(CdRecord{
            .name            = entry.name,
            .method          = entry.method,
            .crc             = crc,
            .compSize        = compSize,
            .uncompSize      = uncompSize,
            .localOffset     = localOffset,
            .forceZip64Extra = entry.forceZip64Extra,
        });
    }

    uint64_t const cdOffset = archive.size();
    for (auto const& rec : cdRecords) {
        std::vector<uint8_t> extra;
        uint32_t cdUncomp  = static_cast<uint32_t>(rec.uncompSize);
        uint32_t cdComp    = static_cast<uint32_t>(rec.compSize);
        uint32_t cdLocal   = static_cast<uint32_t>(rec.localOffset);

        if (rec.forceZip64Extra) {
            cdUncomp = 0xFFFFFFFFu;
            cdComp   = 0xFFFFFFFFu;
            cdLocal  = 0xFFFFFFFFu;
            pushU16(extra, 0x0001u);
            pushU16(extra, 24);
            pushU64(extra, rec.uncompSize);
            pushU64(extra, rec.compSize);
            pushU64(extra, rec.localOffset);
        }

        pushU32(archive, 0x02014b50u);
        pushU16(archive, 45);
        pushU16(archive, 45);
        pushU16(archive, 0);
        pushU16(archive, rec.method);
        pushU16(archive, 0);
        pushU16(archive, 0);
        pushU32(archive, rec.crc);
        pushU32(archive, cdComp);
        pushU32(archive, cdUncomp);
        pushU16(archive, static_cast<uint16_t>(rec.name.size()));
        pushU16(archive, static_cast<uint16_t>(extra.size()));
        pushU16(archive, 0);
        pushU16(archive, 0);
        pushU16(archive, 0);
        pushU32(archive, 0);
        pushU32(archive, cdLocal);
        archive.insert(archive.end(), rec.name.begin(), rec.name.end());
        archive.insert(archive.end(), extra.begin(), extra.end());
    }
    uint64_t const cdSize = archive.size() - cdOffset;

    if (writeZip64Eocd) {
        uint64_t const zip64EocdOffset = archive.size();
        pushU32(archive, 0x06064b50u);
        pushU64(archive, 44);
        pushU16(archive, 45);
        pushU16(archive, 45);
        pushU32(archive, 0);
        pushU32(archive, 0);
        pushU64(archive, cdRecords.size());
        pushU64(archive, cdRecords.size());
        pushU64(archive, cdSize);
        pushU64(archive, cdOffset);

        // ZIP64 EOCD Locator (20 bytes)
        pushU32(archive, 0x07064b50u);
        pushU32(archive, 0);
        pushU64(archive, zip64EocdOffset);
        pushU32(archive, 1);

        // Standard EOCD with 0xFFFF / 0xFFFFFFFF sentinels
        pushU32(archive, 0x06054b50u);
        pushU16(archive, 0);
        pushU16(archive, 0);
        pushU16(archive, 0xFFFFu);
        pushU16(archive, 0xFFFFu);
        pushU32(archive, 0xFFFFFFFFu);
        pushU32(archive, 0xFFFFFFFFu);
        pushU16(archive, static_cast<uint16_t>(archiveComment.size()));
        archive.insert(archive.end(), archiveComment.begin(), archiveComment.end());
    } else {
        pushU32(archive, 0x06054b50u);
        pushU16(archive, 0);
        pushU16(archive, 0);
        pushU16(archive, static_cast<uint16_t>(cdRecords.size()));
        pushU16(archive, static_cast<uint16_t>(cdRecords.size()));
        pushU32(archive, static_cast<uint32_t>(cdSize));
        pushU32(archive, static_cast<uint32_t>(cdOffset));
        pushU16(archive, static_cast<uint16_t>(archiveComment.size()));
        archive.insert(archive.end(), archiveComment.begin(), archiveComment.end());
    }

    return archive;
}

struct TempDir {
    fs::path path;
    TempDir() {
        auto stamp = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        path       = fs::temp_directory_path() / ("tacz-zip-test-" + stamp);
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void writeBinaryFile(fs::path const& path, std::vector<uint8_t> const& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.good());
    if (!data.empty()) {
        out.write(reinterpret_cast<char const*>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    REQUIRE(out.good());
}

} // namespace

TEST_CASE("ZipPackSource reads STORED and DEFLATED entries, normalizes paths, and supports UTF-8 filenames") {
    TempDir tmp;
    fs::path const zipPath = tmp.path / fs::path(u8"测试枪包.zip");

    std::string const pngBytes = std::string("\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR", 16);
    auto const        zipBytes = buildZipBytes(
        {
            {"data/", "", 0},
            {"assets/", "", 0},
            {"gunpack.meta.json", R"({"namespace":"zippack"})", 0},
            {"data\\zippack\\index\\guns\\ak.json", R"({"name":"ak"})", 8},
            {"./assets/zippack/empty.bin", "", 8},
            {"/assets/zippack/textures/icon.png", pngBytes, 8},
            {"assets/zippack/textures/raw.png", pngBytes, 0},
        },
        false,
        "test zip comment"
    );
    writeBinaryFile(zipPath, zipBytes);

    auto pack = tacz::pack::openZipPack(zipPath);
    REQUIRE(pack != nullptr);
    CHECK(pack->name() == "\xE6\xB5\x8B\xE8\xAF\x95\xE6\x9E\xAA\xE5\x8C\x85.zip");

    CHECK(pack->contains("gunpack.meta.json"));
    CHECK(pack->contains("./gunpack.meta.json"));
    CHECK(pack->contains("/gunpack.meta.json"));
    CHECK(pack->contains("data/zippack/index/guns/ak.json"));
    CHECK(pack->contains("data\\zippack\\index\\guns\\ak.json"));
    CHECK(pack->contains("assets/zippack/empty.bin"));
    CHECK(pack->contains("assets/zippack/textures/icon.png"));
    CHECK_FALSE(pack->contains("data/"));
    CHECK_FALSE(pack->contains("missing.json"));

    CHECK(pack->list("data/") == std::vector<std::string>{"data/zippack/index/guns/ak.json"});
    CHECK(
        pack->list("assets/")
        == std::vector<std::string>{
            "assets/zippack/empty.bin",
            "assets/zippack/textures/icon.png",
            "assets/zippack/textures/raw.png",
        }
    );
    CHECK(
        pack->list("")
        == std::vector<std::string>{
            "assets/zippack/empty.bin",
            "assets/zippack/textures/icon.png",
            "assets/zippack/textures/raw.png",
            "data/zippack/index/guns/ak.json",
            "gunpack.meta.json",
        }
    );

    CHECK(pack->read("gunpack.meta.json") == R"({"namespace":"zippack"})");
    CHECK(pack->read("data/zippack/index/guns/ak.json") == R"({"name":"ak"})");
    CHECK(pack->read("assets/zippack/empty.bin") == std::string{});
    CHECK(pack->read("assets/zippack/textures/icon.png") == pngBytes);
    CHECK(pack->read("assets/zippack/textures/raw.png") == pngBytes);
    CHECK_FALSE(pack->read("data/"));
}

TEST_CASE("ZipPackSource integrates with GunPackRegistry::load for complete minimal synthetic gunpack") {
    TempDir tmp;
    fs::path const zipPath = tmp.path / "synthetic_pack.zip";

    std::string const textureBytes = std::string("\x89PNG\r\n\x1a\n\x00\x01\x02\x03", 12);
    auto const        zipBytes     = buildZipBytes({
        {"gunpack.meta.json", R"({"namespace":"zippack"})", 0},
        {"data/zippack/index/ammo/9mm.json", R"({"name":"zippack.ammo.9mm","display":"zippack:9mm","stack_size":60})", 8},
        {"assets/zippack/display/ammo/9mm.json", R"({"slot":"zippack:ammo/slot/9mm"})", 8},
        {"data/zippack/data/guns/zip_pistol.json",
         R"({"ammo":"zippack:9mm","ammo_amount":15,"bolt":"closed_bolt","rpm":300,"fire_mode":["semi"],"reload":{"type":"magazine"}})",
         8},
        {"data/zippack/index/guns/zip_pistol.json",
         R"({"name":"zippack.gun.pistol","display":"zippack:zip_pistol","data":"zippack:zip_pistol","type":"pistol"})",
         8},
        {"assets/zippack/display/guns/zip_pistol.json",
         R"({"model":"zippack:gun/zip_pistol_geo","texture":"zippack:gun/uv/zip_pistol","hud":"zippack:gun/hud/zip_pistol","slot":"zippack:gun/slot/zip_pistol"})",
         8},
        {"assets/zippack/lang/en_us.json",
         R"({"zippack.gun.pistol":"Zip Pistol","zippack.ammo.9mm":"9mm Zip"})",
         8},
        {"assets/zippack/textures/gun/uv/zip_pistol.png", textureBytes, 8},
    });
    writeBinaryFile(zipPath, zipBytes);

    auto pack = tacz::pack::openZipPack(zipPath);
    REQUIRE(pack != nullptr);

    std::vector<std::unique_ptr<tacz::pack::PackSource>> sources;
    sources.push_back(std::move(pack));

    std::vector<std::string> warnings;
    tacz::pack::GunPackRegistry registry;
    registry.load(
        std::move(sources),
        [](std::string const&) {},
        [&](std::string const& msg) { warnings.push_back(msg); }
    );

    CHECK(warnings.empty());
    REQUIRE(registry.packs().size() == 1);
    CHECK(registry.packs().front().name == "synthetic_pack.zip");
    CHECK(registry.packs().front().meta.ns == "zippack");

    auto const* gun = registry.gun(tacz::pack::ResourceId{"zippack", "zip_pistol"});
    REQUIRE(gun != nullptr);
    CHECK(gun->data.ammoAmount == 15);
    CHECK(gun->data.rpm == 300);

    auto const* ammo = registry.ammo(tacz::pack::ResourceId{"zippack", "9mm"});
    REQUIRE(ammo != nullptr);
    CHECK(ammo->index.stackSize == 60);

    CHECK(registry.localize("zippack.gun.pistol", "en_us") == "Zip Pistol");
    CHECK(registry.readFile("assets/zippack/textures/gun/uv/zip_pistol.png") == textureBytes);
}

TEST_CASE("ZipPackSource supports ZIP64 EOCD, Locator, and Extra Field 0x0001") {
    TempDir tmp;
    fs::path const zipPath = tmp.path / "zip64.zip";

    auto const zipBytes = buildZipBytes(
        {
            {"gunpack.meta.json", R"({"namespace":"z64"})", 0, false, true},
            {"data/z64/data.txt", "zip64-payload-data", 8, false, true},
        },
        true
    );
    writeBinaryFile(zipPath, zipBytes);

    auto pack = tacz::pack::openZipPack(zipPath);
    REQUIRE(pack != nullptr);
    CHECK(pack->read("gunpack.meta.json") == R"({"namespace":"z64"})");
    CHECK(pack->read("data/z64/data.txt") == "zip64-payload-data");
}

TEST_CASE("ZipPackSource rejects corrupt archives, bad CRC, unsupported methods, traversal, and zip bombs") {
    TempDir tmp;

    SUBCASE("Non-existent and non-zip files return nullptr") {
        CHECK(tacz::pack::openZipPack(tmp.path / "does_not_exist.zip") == nullptr);

        fs::path const notZip = tmp.path / "not_a_zip.zip";
        std::string const text = "This is definitely not a zip archive!";
        writeBinaryFile(notZip, std::vector<uint8_t>(text.begin(), text.end()));
        CHECK(tacz::pack::openZipPack(notZip) == nullptr);
    }

    SUBCASE("Truncated zip returns nullptr") {
        fs::path const truncPath = tmp.path / "truncated.zip";
        auto bytes = buildZipBytes({{"gunpack.meta.json", R"({"namespace":"t"})", 0}});
        bytes.resize(bytes.size() - 10);
        writeBinaryFile(truncPath, bytes);
        CHECK(tacz::pack::openZipPack(truncPath) == nullptr);
    }

    SUBCASE("CRC mismatch, unsupported method 9, traversal entries, and zip-bomb header") {
        fs::path const edgePath = tmp.path / "edges.zip";
        std::string const nulName = std::string("bad") + '\0' + "name.txt";
        auto bytes = buildZipBytes({
            {"gunpack.meta.json", R"({"namespace":"edge"})", 0},
            {"bad_crc.txt", "hello world", 8, true},
            {"method9.txt", "raw bytes", 9},
            {"../evil.txt", "traversal", 0},
            {"data/../../secret.txt", "nested traversal", 0},
            {nulName, "nul", 0},
            {"bomb_header.bin", "tiny", 0, false, false, 300ULL * 1024ULL * 1024ULL},
            {"bomb_deflate.bin", "this expands to much more than 4 bytes!", 8, false, false, 4},
        });
        writeBinaryFile(edgePath, bytes);

        auto pack = tacz::pack::openZipPack(edgePath);
        REQUIRE(pack != nullptr);

        // Valid entry works
        CHECK(pack->read("gunpack.meta.json") == R"({"namespace":"edge"})");

        // CRC mismatch & unsupported method: discovered in directory, fail cleanly on read
        CHECK(pack->contains("bad_crc.txt"));
        CHECK_FALSE(pack->read("bad_crc.txt"));
        CHECK(pack->contains("method9.txt"));
        CHECK_FALSE(pack->read("method9.txt"));

        // Path traversal and NUL entries never appear in index or queries
        CHECK_FALSE(pack->contains("../evil.txt"));
        CHECK_FALSE(pack->contains("evil.txt"));
        CHECK_FALSE(pack->read("../evil.txt"));
        CHECK_FALSE(pack->contains("data/../../secret.txt"));
        CHECK_FALSE(pack->read("data/../../secret.txt"));
        CHECK_FALSE(pack->read(nulName));
        for (auto const& listed : pack->list("")) {
            CHECK(listed.find("evil") == std::string::npos);
            CHECK(listed.find("secret") == std::string::npos);
            CHECK(listed.find('\0') == std::string::npos);
        }

        // Zip-bomb header / inflated stream size mismatch rejected
        CHECK_FALSE(pack->read("bomb_header.bin"));
        CHECK_FALSE(pack->read("bomb_deflate.bin"));
    }
}

TEST_CASE("ZipPackSource holds no persistent file lock and reads from in-memory snapshot after deletion") {
    TempDir tmp;
    fs::path const zipPath = tmp.path / "hot_unload.zip";
    writeBinaryFile(zipPath, buildZipBytes({{"gunpack.meta.json", R"({"namespace":"hot"})", 8}}));

    auto pack = tacz::pack::openZipPack(zipPath);
    REQUIRE(pack != nullptr);
    CHECK(pack->read("gunpack.meta.json") == R"({"namespace":"hot"})");

    std::error_code ec;
    REQUIRE(fs::remove(zipPath, ec));
    CHECK_FALSE(ec);
    CHECK_FALSE(fs::exists(zipPath));

    // In-memory snapshot continues serving models, textures, and sounds after the zip moves/unlinks.
    CHECK(pack->contains("gunpack.meta.json"));
    CHECK(pack->list("") == std::vector<std::string>{"gunpack.meta.json"});
    CHECK(pack->read("gunpack.meta.json") == R"({"namespace":"hot"})");
}

TEST_CASE("FolderPack snapshots files into memory and serves reads after folder deletion") {
    TempDir tmp;
    fs::path const packDir = tmp.path / "folder_snapshot";
    fs::create_directories(packDir / "data" / "snap" / "index" / "ammo");
    {
        std::ofstream meta(packDir / "gunpack.meta.json", std::ios::binary);
        meta << R"({"namespace":"snap"})";
        std::ofstream ammo(packDir / "data" / "snap" / "index" / "ammo" / "9mm.json", std::ios::binary);
        ammo << R"({"name":"snap.ammo.9mm","stack_size":30})";
    }

    auto pack = tacz::pack::openFolderPack(packDir);
    REQUIRE(pack != nullptr);

    std::error_code ec;
    REQUIRE(fs::remove_all(packDir, ec) > 0);
    CHECK_FALSE(ec);
    CHECK_FALSE(fs::exists(packDir));

    CHECK(pack->contains("gunpack.meta.json"));
    CHECK(pack->contains("data/snap/index/ammo/9mm.json"));
    CHECK(pack->list("data/snap/") == std::vector<std::string>{"data/snap/index/ammo/9mm.json"});
    CHECK(pack->read("gunpack.meta.json") == R"({"namespace":"snap"})");
}

TEST_CASE("GunPackRegistry::loadFolder scans both unpacked folders and .zip archives") {
    TempDir tmp;

    // Unpacked folder pack
    fs::create_directories(tmp.path / "folder_pack" / "data" / "fld" / "index" / "ammo");
    {
        std::ofstream meta(tmp.path / "folder_pack" / "gunpack.meta.json", std::ios::binary);
        meta << R"({"namespace":"fld"})";
        std::ofstream ammo(tmp.path / "folder_pack" / "data" / "fld" / "index" / "ammo" / "556.json", std::ios::binary);
        ammo << R"({"name":"fld.ammo.556","stack_size":60})";
    }

    // Valid .zip gunpack (with uppercase .ZIP extension to test case-insensitivity)
    writeBinaryFile(
        tmp.path / "zip_gunpack.ZIP",
        buildZipBytes({
            {"gunpack.meta.json", R"({"namespace":"zipf"})", 0},
            {"data/zipf/index/ammo/9mm.json", R"({"name":"zipf.ammo.9mm","stack_size":45})", 8},
        })
    );

    // Non-gunpack .zip (no gunpack.meta.json) is ignored without breaking valid packs
    writeBinaryFile(tmp.path / "random_other.zip", buildZipBytes({{"readme.txt", "not a gunpack", 0}}));

    // Corrupt .zip produces warning and does not crash
    std::string const garbage = "not-a-zip";
    writeBinaryFile(tmp.path / "broken.zip", std::vector<uint8_t>(garbage.begin(), garbage.end()));

    std::vector<std::string> warnings;
    tacz::pack::GunPackRegistry registry;
    registry.loadFolder(tmp.path, [](std::string const&) {}, [&](std::string const& w) { warnings.push_back(w); });

    REQUIRE(registry.packs().size() == 2);
    CHECK(registry.ammo(tacz::pack::ResourceId{"fld", "556"}) != nullptr);
    CHECK(registry.ammo(tacz::pack::ResourceId{"zipf", "9mm"}) != nullptr);
    CHECK(std::any_of(warnings.begin(), warnings.end(), [](std::string const& w) {
        return w.find("broken.zip") != std::string::npos;
    }));
}
