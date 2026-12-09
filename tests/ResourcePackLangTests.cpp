#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#if defined(TACZ_GUNPACK_LANG_DIR) && defined(TACZ_RP_TEXTS_DIR)

namespace {

namespace fs = std::filesystem;

std::string normaliseLocale(char const* name) {
    std::string stem = fs::path(name).stem().string();
    for (auto& c : stem) {
        c = static_cast<char>((c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c);
    }
    return stem;
}

std::set<std::string> langKeys(fs::path const& file) {
    std::set<std::string> keys;
    std::ifstream      in(file);
    if (!in) {
        return keys;
    }
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line.front() == '#') {
            continue;
        }
        auto eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        keys.insert(line.substr(0, eq));
    }
    return keys;
}

} // namespace

// The gun pack's own `lang/` folder is invisible to Bedrock; only `texts/*.lang`
// of a loaded resource pack is consulted. scripts/gen_pack_lang.py copies the
// pack's `tacz.gun.*` / `tacz.ammo.*` / `tacz.attachment.*` keys across, and this
// test pins that the copy is complete for every locale the pack defines.
TEST_CASE("Resource pack lang covers every gun-pack item name key") {
    auto const packLangDir = fs::path(TACZ_GUNPACK_LANG_DIR);
    auto const rpTextsDir  = fs::path(TACZ_RP_TEXTS_DIR);
    REQUIRE(fs::is_directory(packLangDir));
    REQUIRE(fs::is_directory(rpTextsDir));

    // Locale file names are matched case-insensitively, but only when the
    // resource pack actually ships that locale: the pack carries a stray
    // `tr-TR.json` alias that has no `tr-TR.lang` counterpart.
    std::map<std::string, fs::path> rpLangByLocale;
    for (auto const& rpEntry : fs::directory_iterator(rpTextsDir)) {
        if (rpEntry.is_regular_file() && rpEntry.path().extension() == ".lang") {
            rpLangByLocale.emplace(normaliseLocale(rpEntry.path().c_str()), rpEntry.path());
        }
    }

    std::set<std::string> locales;
    for (auto const& entry : fs::directory_iterator(packLangDir)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".json") {
            continue;
        }
        auto const locale = normaliseLocale(entry.path().c_str());
        if (rpLangByLocale.contains(locale)) {
            locales.insert(locale);
        }
    }
    REQUIRE_FALSE(locales.empty());

    for (auto const& locale : locales) {
        auto const packLang = packLangDir / (locale + ".json");
        REQUIRE(fs::exists(packLang));
        auto const data = nlohmann::json::parse(std::ifstream(packLang));

        std::set<std::string> required;
        for (auto const& [key, value] : data.items()) {
            if (!value.is_string()) {
                continue;
            }
            static constexpr std::string_view prefixes[] = {
                    "tacz.gun.", "tacz.ammo.", "tacz.attachment."};
            for (auto const prefix : prefixes) {
                if (key.rfind(prefix, 0) == 0) {
                    required.insert(key);
                    break;
                }
            }
        }
        REQUIRE_FALSE(required.empty());

        auto const rpLang = rpLangByLocale.at(locale);
        auto const keys   = langKeys(rpLang);

        std::vector<std::string> missing;
        for (auto const& key : required) {
            if (!keys.contains(key)) {
                missing.push_back(key);
            }
        }
        for (auto const& key : missing) {
            std::cout << "[lang] " << locale << " missing " << key << '\n';
        }
        INFO("locale: ", locale);
        CHECK(missing.empty());
    }
}

#endif
