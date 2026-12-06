// Host tool: write the pack item catalog as JSON.
//
// The Android mod embeds this file so the native layer can materialise a gun, ammo or
// attachment stack without re-reading every pack. Run it from CMake before packaging:
//
//   tacz_catalog_dump --pack <gunpack dir> --locale en_us --out tacz_item_catalog.json

#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "items/ItemCatalog.h"
#include "pack/GunPackLoader.h"

namespace {

struct Options {
    std::filesystem::path pack;
    std::filesystem::path out;
    std::string           locale = "en_us";
};

std::optional<Options> parseArgs(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        std::string const arg = argv[i];
        auto next = [&](std::string const& name) -> std::optional<std::string> {
            if (i + 1 >= argc) {
                std::cerr << "missing value for " << name << '\n';
                return std::nullopt;
            }
            return std::string(argv[++i]);
        };
        if (arg == "--pack") {
            if (auto value = next(arg)) options.pack = *value;
        } else if (arg == "--out") {
            if (auto value = next(arg)) options.out = *value;
        } else if (arg == "--locale") {
            if (auto value = next(arg)) options.locale = *value;
        } else {
            std::cerr << "unknown argument: " << arg << '\n';
            return std::nullopt;
        }
    }
    if (options.pack.empty() || options.out.empty()) {
        std::cerr << "usage: tacz_catalog_dump --pack <dir> --out <file> [--locale en_us]\n";
        return std::nullopt;
    }
    return options;
}

} // namespace

int main(int argc, char** argv) {
    auto const options = parseArgs(argc, argv);
    if (!options) return 2;

    if (!std::filesystem::exists(options->pack / "gunpack.meta.json")) {
        std::cerr << "not a gun pack: " << options->pack << '\n';
        return 1;
    }

    tacz::pack::GunPackRegistry                          packs;
    std::vector<std::unique_ptr<tacz::pack::PackSource>> sources;
    sources.push_back(tacz::pack::openFolderPack(options->pack));
    std::vector<std::string> warnings;
    packs.load(std::move(sources),
        [](auto const&) {},
        [&](auto const& warning) { warnings.push_back(warning); });

    auto const catalog = tacz::items::buildItemCatalog(packs, options->locale);
    auto const problems = tacz::items::validateItemCatalog(packs, catalog);
    if (!problems.empty()) {
        std::cerr << "catalog validation failed:\n";
        for (auto const& problem : problems) {
            std::cerr << "  " << problem.itemKey << ": " << problem.message << '\n';
        }
        return 1;
    }

    nlohmann::json document = tacz::items::catalogManifest(catalog);
    document["locale"]      = options->locale;
    document["pack"]        = options->pack.filename().string();

    std::error_code error;
    std::filesystem::create_directories(options->out.parent_path(), error);
    std::ofstream out(options->out);
    if (!out) {
        std::cerr << "cannot write " << options->out << '\n';
        return 1;
    }
    out << document.dump(2) << '\n';

    std::cout << "wrote " << options->out << " (guns=" << catalog.gunCount
              << " ammo=" << catalog.ammoCount << " attachments=" << catalog.attachmentCount
              << ", warnings=" << warnings.size() << ")\n";
    return 0;
}
