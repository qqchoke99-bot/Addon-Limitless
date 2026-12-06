includes("symbol_missing.lua")
add_rules("mode.debug", "mode.release")

-- Single source of the mod version. Keep lip.toml "version" and both pack
-- manifests (header/modules/dependency versions) in sync.
-- Scheme: <TaCZ version>-beta.<n> while the port is in testing, then <TaCZ version>.
local tacz_version = "1.2.0-beta.1"
set_version(tacz_version)

add_repositories("levimc-repo https://github.com/LiteLDev/xmake-repo.git")

option("target_type")
    set_default("server")
    set_showmenu(true)
    set_values("server", "client")
option_end()

-- add_requires("levilamina x.x.x") for a specific version
-- add_requires("levilamina develop") to use develop version
-- please note that you should add bdslibrary yourself if using dev version
add_requires("levilamina 26.60.12", {configs = {target_type = get_config("target_type")}})

add_requires("levibuildscript")

-- Unit tests for game-independent logic (src/pack, src/gun). Not built by default:
--   xmake build tacz-tests && xmake run tacz-tests
add_requires("doctest 2.5.3", "nlohmann_json v3.12.0", "glm 1.0.1")
-- PNG decoding for gun pack textures (client).
add_requires("stb 2025.03.14")
-- Gun pack Lua scripts (TACZ uses LuaJ, Lua 5.2 semantics; the default pack runs on 5.4).
add_requires("lua v5.4.8", {configs = {shared = false}})
add_requires("sol2 v3.5.0", {configs = {includes_lua = false}})
add_requires("zlib v1.3.2", {configs = {shared = false}})

if not has_config("vs_runtime") then
    set_runtimes("MD")
end

-- TACZ's internal fallback assets, embedded so deployed mods do not need the reference tree.
rule("tacz.builtin_assets")
    on_load(function (target)
        local dir = path.join(os.projectdir(), "build/generated")
        local text = "#pragma once\n#include <cstddef>\nnamespace tacz::pack::builtin {\n"
        for _, name in ipairs({"rifle_default", "pistol_default", "default_state_machine"}) do
            local ext = name == "default_state_machine" and ".lua" or ".animation.json"
            text = text .. "inline constexpr char " .. name .. "[] = R\"tacz_asset("
                .. io.readfile(path.join(os.projectdir(), "resources/tacz", name .. ext)) .. ")tacz_asset\";\n"
        end
        local lang_files = os.files(path.join(os.projectdir(), "resources/tacz/lang/*.json"))
        table.sort(lang_files)
        for _, file in ipairs(lang_files) do
            local code = path.basename(file)
            local ident = code:gsub("[^%w_]", "_")
            text = text .. "inline constexpr char lang_" .. ident .. "[] = R\"tacz_asset("
                .. io.readfile(file) .. ")tacz_asset\";\n"
        end
        text = text .. "struct LangAsset { char const* code; char const* path; char const* text; };\ninline constexpr LangAsset langs[] = {\n"
        for _, file in ipairs(lang_files) do
            local code = path.basename(file)
            local ident = code:gsub("[^%w_]", "_")
            text = text .. '{"' .. code .. '","assets/tacz/lang/' .. code .. '.json",lang_' .. ident .. '},\n'
        end
        text = text .. "};\n"
        local recipe_root = path.join(os.projectdir(), "resources/tacz/data/recipes")
        local recipe_files = os.files(path.join(recipe_root, "**.json"))
        table.sort(recipe_files)
        for i, file in ipairs(recipe_files) do
            text = text .. "inline constexpr char recipe_" .. i .. "[] = R\"tacz_asset("
                .. io.readfile(file) .. ")tacz_asset\";\n"
        end
        text = text .. "struct RecipeAsset { char const* ns; char const* idPath; char const* path; char const* text; };\ninline constexpr RecipeAsset recipes[] = {\n"
        for i, file in ipairs(recipe_files) do
            local rel = path.relative(file, recipe_root):gsub("\\", "/"):gsub("%.json$", "")
            text = text .. '{"tacz","' .. rel .. '","data/tacz/recipes/' .. rel .. '.json",recipe_' .. i .. '},\n'
        end
        text = text .. "};\n"
        local images = os.files(path.join(os.projectdir(), "resources/tacz/textures/**.png"))
        table.sort(images)
        for i, file in ipairs(images) do
            local bytes = assert(io.readfile(file, {encoding = "binary"}))
            text = text .. "inline constexpr unsigned char image_" .. i .. "[] = {"
            for k = 1, #bytes do text = text .. tostring(bytes:byte(k)) .. "," end
            text = text .. "};\n"
        end
        text = text .. "struct Image { char const* path; unsigned char const* data; std::size_t size; };\ninline constexpr Image images[] = {\n"
        for i, file in ipairs(images) do
            local relative = path.relative(file, path.join(os.projectdir(), "resources/tacz")):gsub("\\", "/")
            text = text .. '{"assets/tacz/' .. relative .. '",image_' .. i .. ',sizeof(image_' .. i .. ')},\n'
        end
        text = text .. "};\n"
        local models = os.files(path.join(os.projectdir(), "resources/tacz/models/**.json"))
        table.sort(models)
        for i, file in ipairs(models) do
            text = text .. "inline constexpr char model_" .. i .. "[] = R\"tacz_asset("
                .. io.readfile(file) .. ")tacz_asset\";\n"
        end
        text = text .. "struct TextAsset { char const* path; char const* text; };\ninline constexpr TextAsset models[] = {\n"
        for i, file in ipairs(models) do
            local relative = path.relative(file, path.join(os.projectdir(), "resources/tacz")):gsub("\\", "/")
            text = text .. '{"assets/tacz/' .. relative .. '",model_' .. i .. '},\n'
        end
        text = text .. "};\n}\n"
        local output = path.join(dir, "TaczBuiltinAssets.h")
        if not os.isfile(output) or io.readfile(output) ~= text then
            os.mkdir(dir)
            io.writefile(output, text)
        end
        target:add("includedirs", dir)
    end)
rule_end()

target("tacz")
    add_rules("symbol_missing")
    -- 26.60.9 still lacks descriptor copy/move support. Generate a local move
    -- declaration without modifying the installed SDK or resolving new symbols.
    on_load(function (target)
        local pkg = target:pkg("levilamina")
        assert(tostring(pkg:version()) == "26.60.12", "Review ItemDescriptor overlay before upgrading SDK")
        local relative = "mc/world/item/ItemDescriptor.h"
        local header = io.readfile(path.join(pkg:installdir(), "include", relative))
        local anchor = "    ItemDescriptor() { mImpl = nullptr; }"
        assert(header:find(anchor, 1, true), "Review ItemDescriptor overlay for this SDK")
        header = header:replace(anchor, anchor .. "\n\n    ItemDescriptor(ItemDescriptor&&) = default;", {plain = true})
        local dir = path.join(os.projectdir(), "build/sdk-overlay")
        os.mkdir(path.directory(path.join(dir, relative)))
        local output = path.join(dir, relative)
        if not os.isfile(output) or io.readfile(output) ~= header then io.writefile(output, header) end
        target:add("includedirs", dir, {before = true})
    end)
    add_rules("tacz.builtin_assets")
    add_rules("@levibuildscript/linkrule")
    -- Ship the behavior/resource packs next to the built mod: LeviLamina loads
    -- them automatically from the mod directory, and the release archive is
    -- the assembled bin/tacz/ tree.
    add_rules("@levibuildscript/modpacker", {modVersion = tacz_version})
    after_build(function (target)
        import("core.project.config")
        local mod_define = target:extraconf("rules", "@levibuildscript/modpacker")
        local outputdir = path.join(os.projectdir(), "bin", mod_define.modName)
        os.mkdir(outputdir)
        os.cp(path.join(os.projectdir(), "packs", "behavior_packs"), outputdir, {recursive = true})
        os.cp(path.join(os.projectdir(), "packs", "resource_packs"), outputdir, {recursive = true})
        -- Bundled default gun pack (TaCZ default pack, redistributed as-is). Loaded from
        -- <mod dir>/gunpacks/ at runtime; users add further packs next to it.
        os.cp(path.join(os.projectdir(), "packs", "gunpacks"), outputdir, {recursive = true})
    end)
    add_defines(format('TACZ_VERSION="%s"', tacz_version))
    if is_plat("windows") then
        add_defines("NOMINMAX", "UNICODE", "_HAS_CXX23=1")
        set_exceptions("none")
        add_cxflags("/EHs", "/utf-8", "/W4", "/w44265", "/w44289", "/w44296", "/w45263", "/w44738", "/w45204")
        add_cxflags(
            "-Wno-microsoft-cast",
            "-Wno-invalid-offsetof",
            "-Wno-c++2b-extensions",
            "-Wno-microsoft-include",
            "-Wno-overloaded-virtual",
            "-Wno-ignored-qualifiers",
            "-Wno-missing-field-initializers",
            "-Wno-potentially-evaluated-expression",
            "-Wno-pragma-system-header-outside-header",
            {tools = {"clang_cl"}}
        )
        set_toolchains("clang-cl")
    end
    add_packages("levilamina", "lua", "sol2", "zlib")
    set_kind("shared")
    set_languages("c++20")
    set_symbols("debug")
    add_headerfiles("src/**.h")
    add_files("src/**.cpp")
    add_includedirs("src")
    -- Server logic is built into both variants: the client hosts an integrated server for
    -- single-player / LAN worlds (same as Java's integrated server), and stays inert when
    -- connected to a remote BDS.
    add_headerfiles("src-server/**.h")
    add_includedirs("src-server")
    add_files("src-server/**.cpp")
    if is_config("target_type", "server") then
        add_defines("TACZ_SERVER")
    else
        add_defines("TACZ_CLIENT")
        add_packages("stb")
        add_syslinks("user32", "shell32", "gdi32") -- GetKeyState, clipboard, ShellExecuteW, GDI text rasterizer
        add_headerfiles("src-client/**.h")
        add_includedirs("src-client")
        add_files("src-client/**.cpp")
    end

target("tacz-tests")
    add_rules("tacz.builtin_assets")
    set_default(false)
    set_kind("binary")
    set_languages("c++20")
    if is_plat("windows") then
        add_defines("NOMINMAX", "UNICODE")
        add_cxflags("/EHsc", "/utf-8")
        set_toolchains("clang-cl")
    end
    add_packages("doctest", "nlohmann_json", "glm", "lua", "sol2", "zlib")
    add_includedirs("src")
    -- OS-only synchronous crash breadcrumbs; no game/LL API dependencies.
    add_includedirs("src-client")
    add_files("src-client/client/render/TrailBreadcrumb.cpp")
    -- Only sources that do not touch the game or LeviLamina.
    add_files("src/pack/**.cpp", "src/model/**.cpp", "src/lua/**.cpp", "tests/**.cpp")
    add_defines(format('TACZ_PROJECT_DIR="%s"', os.projectdir():gsub("\\", "/")))
    -- The reference TACZ checkout supplies the default gun pack for integration tests.
    add_defines(format('TACZ_DEFAULT_PACK_DIR="%s"',
        path.join(os.projectdir(), "_reference/TACZ-1.1.8/src/main/resources/assets/tacz/custom/tacz_default_gun"):gsub("\\", "/")))

target("tacz-pack-audit")
    add_rules("tacz.builtin_assets")
    set_default(false)
    set_kind("binary")
    set_languages("c++20")
    if is_plat("windows") then
        add_defines("NOMINMAX", "UNICODE")
        add_cxflags("/EHsc", "/utf-8")
        set_toolchains("clang-cl")
    end
    add_packages("nlohmann_json", "glm", "zlib")
    add_includedirs("src")
    add_files("src/pack/**.cpp", "src/model/**.cpp", "scripts/pack-audit.cpp")

-- Read-only production resolution/VM report for arbitrary external gun packs.
-- No installed pack or expected winner is a unit-test dependency.
target("tacz-pack-resolve")
    add_rules("tacz.builtin_assets")
    set_default(false)
    set_kind("binary")
    set_languages("c++20")
    if is_plat("windows") then
        add_defines("NOMINMAX", "UNICODE")
        add_cxflags("/EHsc", "/utf-8")
        set_toolchains("clang-cl")
    end
    add_packages("nlohmann_json", "glm", "lua", "sol2", "zlib")
    add_includedirs("src")
    add_files("src/pack/**.cpp", "src/model/**.cpp", "src/lua/**.cpp", "scripts/pack-resolve.cpp")
