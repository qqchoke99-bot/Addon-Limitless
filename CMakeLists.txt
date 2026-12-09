cmake_minimum_required(VERSION 3.22)

project(tacz_android LANGUAGES C CXX VERSION 1.2.0)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(TACZ_BUILD_TESTS "Build the host unit-test binary" ON)
option(TACZ_BUILD_MOD "Build the LeviLauncher Android preload-native mod" OFF)
option(TACZ_BUILD_M17 "Also build the imported M17 native implementation (not yet a 1.26.62 port)" OFF)
# ON = record a DT_NEEDED on libpreloader.so so the launcher's bundled preloader
# satisfies pl::memory::hook at dlopen time (see src/android/PreloaderStub.cpp).
# OFF = leave the reference unresolved, which fails to load on device.
option(TACZ_LINK_PRELOADER "Add a DT_NEEDED on libpreloader.so" ON)
option(TACZ_BUNDLE_GUNPACKS "Bundle packs/gunpacks into the .levipack (large)" ON)

if(ANDROID)
    set(TACZ_BUILD_MOD ON CACHE BOOL "" FORCE)
    set(TACZ_BUILD_TESTS OFF CACHE BOOL "" FORCE)
endif()

set(TACZ_MOD_ID "tacz_android" CACHE STRING "LeviLauncher mod package directory name")
set(TACZ_MOD_NAME "TaCZ Bedrock Android" CACHE STRING "LeviLauncher mod display name")
set(TACZ_MOD_AUTHOR "TACZ Android port" CACHE STRING "LeviLauncher mod author")
set(TACZ_MOD_VERSION "${PROJECT_VERSION}" CACHE STRING "LeviLauncher mod version")
set(TACZ_MOD_LIBRARY "tacz_android" CACHE STRING "Native library name without lib prefix / .so suffix")
set(TACZ_MOD_MINECRAFT_VERSIONS "[\"1.26.62.*\"]" CACHE STRING "Raw JSON array for manifest minecraft_versions")
# The reference Java 1.1.8 pack the upstream test suite was written against
# (54 guns). The Bedrock pack that ships with the mod lives in packs/gunpacks.
set(TACZ_DEFAULT_PACK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/_reference/TACZ-1.1.8/src/main/resources/assets/tacz/custom/tacz_default_gun" CACHE PATH
        "Reference TaCZ gun pack used by the host tests")

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# ---------------------------------------------------------------------------
# Third-party dependencies (all fetched from GitHub; no system packages needed)
# ---------------------------------------------------------------------------
include(FetchContent)

set(FETCH_CONTENT_QUIET OFF)

FetchContent_Declare(nlohmann_json
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG v3.12.0)
FetchContent_Declare(glm
        GIT_REPOSITORY https://github.com/g-truc/glm.git
        GIT_TAG 1.0.1)
FetchContent_Declare(fmt
        GIT_REPOSITORY https://github.com/fmtlib/fmt.git
        GIT_TAG 11.2.0)
FetchContent_Declare(sol2
        GIT_REPOSITORY https://github.com/ThePhD/sol2.git
        GIT_TAG v3.5.0)
FetchContent_Declare(doctest
        GIT_REPOSITORY https://github.com/doctest/doctest.git
        GIT_TAG v2.5.3)
FetchContent_Declare(zlib
        GIT_REPOSITORY https://github.com/madler/zlib.git
        GIT_TAG v1.3.2)
FetchContent_Declare(lua
        GIT_REPOSITORY https://github.com/lua/lua.git
        GIT_TAG v5.4.8)

# Header-only libraries: populate without adding their CMake projects.
FetchContent_Populate(nlohmann_json)
FetchContent_Populate(glm)
FetchContent_Populate(fmt)
FetchContent_Populate(sol2)
FetchContent_Populate(doctest)
FetchContent_Populate(lua)

# zlib ships a real CMake project; build it as a static library. Its own test suite
# must not leak into CTest, otherwise `ctest` runs 18 zlib tests instead of ours.
set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(zlib)

# Lua 5.4 is plain C with no CMakeLists; compile the interpreter-free sources.
set(LUA_SOURCES
        ${lua_SOURCE_DIR}/lapi.c
        ${lua_SOURCE_DIR}/lauxlib.c
        ${lua_SOURCE_DIR}/lbaselib.c
        ${lua_SOURCE_DIR}/lcode.c
        ${lua_SOURCE_DIR}/lcorolib.c
        ${lua_SOURCE_DIR}/lctype.c
        ${lua_SOURCE_DIR}/ldblib.c
        ${lua_SOURCE_DIR}/ldebug.c
        ${lua_SOURCE_DIR}/ldo.c
        ${lua_SOURCE_DIR}/ldump.c
        ${lua_SOURCE_DIR}/lfunc.c
        ${lua_SOURCE_DIR}/lgc.c
        ${lua_SOURCE_DIR}/linit.c
        ${lua_SOURCE_DIR}/liolib.c
        ${lua_SOURCE_DIR}/llex.c
        ${lua_SOURCE_DIR}/lmathlib.c
        ${lua_SOURCE_DIR}/lmem.c
        ${lua_SOURCE_DIR}/loadlib.c
        ${lua_SOURCE_DIR}/lobject.c
        ${lua_SOURCE_DIR}/lopcodes.c
        ${lua_SOURCE_DIR}/loslib.c
        ${lua_SOURCE_DIR}/lparser.c
        ${lua_SOURCE_DIR}/lstate.c
        ${lua_SOURCE_DIR}/lstring.c
        ${lua_SOURCE_DIR}/lstrlib.c
        ${lua_SOURCE_DIR}/ltable.c
        ${lua_SOURCE_DIR}/ltablib.c
        ${lua_SOURCE_DIR}/ltm.c
        ${lua_SOURCE_DIR}/lutf8lib.c
        ${lua_SOURCE_DIR}/lundump.c
        ${lua_SOURCE_DIR}/lvm.c
        ${lua_SOURCE_DIR}/lzio.c
        ${lua_SOURCE_DIR}/lapi.c)

add_library(tacz_lua STATIC ${LUA_SOURCES})
target_include_directories(tacz_lua PUBLIC ${lua_SOURCE_DIR})
target_compile_definitions(tacz_lua PUBLIC LUA_USE_POSIX LUA_USE_DLOPEN)
target_link_libraries(tacz_lua PUBLIC ${CMAKE_DL_LIBS})

# ---------------------------------------------------------------------------
# Embedded fallback assets (default animations, languages, recipes, textures)
# ---------------------------------------------------------------------------
set(TACZ_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(TACZ_BUILTIN_HEADER "${TACZ_GENERATED_DIR}/TaczBuiltinAssets.h")
add_custom_command(
        OUTPUT "${TACZ_BUILTIN_HEADER}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${TACZ_GENERATED_DIR}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen_builtin_assets.py"
                --resources "${CMAKE_CURRENT_SOURCE_DIR}/resources/tacz"
                --output "${TACZ_BUILTIN_HEADER}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen_builtin_assets.py"
        COMMENT "Generating TaczBuiltinAssets.h"
        VERBATIM)
add_custom_target(tacz_builtin_assets DEPENDS "${TACZ_BUILTIN_HEADER}")

# ---------------------------------------------------------------------------
# TaCZ platform-independent core (ported verbatim from TACZ-Bedrock)
# ---------------------------------------------------------------------------
file(GLOB_RECURSE TACZ_CORE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/core/*.cpp")

add_library(tacz_core STATIC ${TACZ_CORE_SOURCES})
add_dependencies(tacz_core tacz_builtin_assets)

target_include_directories(tacz_core
        PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/core"
        "${TACZ_GENERATED_DIR}"
        "${nlohmann_json_SOURCE_DIR}/include"
        "${nlohmann_json_SOURCE_DIR}/single_include"
        "${glm_SOURCE_DIR}"
        "${fmt_SOURCE_DIR}/include"
        "${sol2_SOURCE_DIR}/include"
        "${lua_SOURCE_DIR}")

target_link_libraries(tacz_core
        PUBLIC
        tacz_lua
        zlibstatic
        ${CMAKE_DL_LIBS})

target_compile_definitions(tacz_core
        PUBLIC
        FMT_HEADER_ONLY
        TACZ_PROJECT_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

if(NOT ANDROID)
    target_compile_options(tacz_core PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# ---------------------------------------------------------------------------
# Host unit tests (the upstream tacz-tests suite, run natively)
# ---------------------------------------------------------------------------
if(TACZ_BUILD_TESTS)
    set(BUILD_TESTING ON CACHE BOOL "" FORCE)
    enable_testing()
    file(GLOB_RECURSE TACZ_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp")
    # Windows-only skin-memory probe (SEH + VirtualQuery); ported separately.
    list(REMOVE_ITEM TACZ_TEST_SOURCES
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/SkinPixelMemoryTests.cpp")
    add_executable(tacz_host_tests ${TACZ_TEST_SOURCES})
    target_link_libraries(tacz_host_tests PRIVATE tacz_core)
    target_include_directories(tacz_host_tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/tests"
            "${doctest_SOURCE_DIR}")
    target_compile_definitions(tacz_host_tests PRIVATE
            TACZ_DEFAULT_PACK_DIR="${TACZ_DEFAULT_PACK_DIR}"
            TACZ_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(tacz_host_tests PRIVATE
            TACZ_RP_TEXTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/packs/resource_packs/tacz_rp/texts"
            TACZ_GUNPACK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/packs/gunpacks/tacz_default_gun"
            TACZ_GUNPACK_LANG_DIR="${CMAKE_CURRENT_SOURCE_DIR}/packs/gunpacks/tacz_default_gun/assets/tacz/lang")
    # Platform-independent pieces of the Android bridge, unit-tested on the host.
    target_sources(tacz_host_tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/SignatureScanner.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/ModuleMap.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/GunSession.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/GunTick.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/ScriptEventBridge.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/GunButtons.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/ModSettings.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/WorldPackActivator.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/HeldItemProbe.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/GunTagProbe.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/ClientInstance.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/EnginePorts.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/SettingsValues.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/SessionInput.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/AndroidEnginePort.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/VtableTable.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/ClientVtableProbe.cpp")
    # `pl::log::Logger` is header-only, but it needs `__android_log_print`; the host
    # stand-ins live in tests/pl (see tests/pl_stub.cpp).
    target_compile_definitions(tacz_host_tests PRIVATE TACZ_HOST_PL_STUB=1)
    target_include_directories(tacz_host_tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/pl")
    target_include_directories(tacz_host_tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
    add_test(NAME tacz_host_tests COMMAND tacz_host_tests)
endif()

# ---------------------------------------------------------------------------
# Host tools
# ---------------------------------------------------------------------------
if(NOT ANDROID)
    add_executable(tacz_catalog_dump "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/catalog_dump.cpp")
    target_link_libraries(tacz_catalog_dump PRIVATE tacz_core)
    target_include_directories(tacz_catalog_dump PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src/core"
            "${TACZ_GENERATED_DIR}")
    target_compile_definitions(tacz_catalog_dump PRIVATE FMT_HEADER_ONLY)
endif()

# ---------------------------------------------------------------------------
# LeviLauncher Android preload-native mod
# ---------------------------------------------------------------------------
if(TACZ_BUILD_MOD)
    # Launcher 1.7.2's preloader reads the appended ModuleInfo::onKeybind field;
    # 0.2.3's shorter ModuleInfo causes an out-of-bounds read. Keep this SDK
    # revision pinned to the inspected layout (see docs/LAUNCHER-172-LIBRARIES.md).
    FetchContent_Declare(preloader_android
            GIT_REPOSITORY https://github.com/LiteLDev/preloader-android.git
            GIT_TAG cc08b40a31471d3e2dedb267f5f17b28da2b0604)
    FetchContent_Populate(preloader_android)

    # SONAME-only stand-in for libpreloader.so; see PreloaderStub.cpp.
    if(ANDROID AND TACZ_LINK_PRELOADER)
        add_library(tacz_preloader_stub SHARED
                "${CMAKE_CURRENT_SOURCE_DIR}/src/android/PreloaderStub.cpp")
        set_target_properties(tacz_preloader_stub PROPERTIES
                OUTPUT_NAME "preloader"
                LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/preloader_stub")
        target_link_options(tacz_preloader_stub PRIVATE
                "-Wl,-soname,libpreloader.so")
    endif()

    if(TACZ_BUILD_M17)
        add_subdirectory(src/m17)
    endif()

    add_library(${TACZ_MOD_LIBRARY} SHARED
            "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/Bridge.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/ClientInstance.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/ModuleMap.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/SignatureScanner.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/WorldPackActivator.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/GunSession.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/EnginePorts.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/AndroidEnginePort.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/GunTick.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/ScriptEventBridge.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/HeldItemProbe.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/GunTagProbe.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/GunButtons.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/ModSettings.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/SettingsValues.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/SessionInput.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/VtableTable.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/android/ClientVtableProbe.cpp")
    target_link_libraries(${TACZ_MOD_LIBRARY} PRIVATE tacz_core)
    target_include_directories(${TACZ_MOD_LIBRARY} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${preloader_android_SOURCE_DIR}/include")

    target_compile_definitions(${TACZ_MOD_LIBRARY} PRIVATE
            FMT_HEADER_ONLY
            TACZ_MOD_ID="${TACZ_MOD_ID}"
            TACZ_MOD_VERSION="${TACZ_MOD_VERSION}")

    if(ANDROID)
        target_link_libraries(${TACZ_MOD_LIBRARY} PRIVATE log android)
        # Bundle libc++ instead of DT_NEEDED-ing libc++_shared.so: the launcher's
        # bundled libc++ predates libc++'s floating-point std::from_chars, so a
        # c++_shared mod dies at dlopen with
        #   cannot locate symbol "__ndk1::__from_chars_floating_point<double>"
        # (same recipe as the working SoundPhysics/TaczLean Android ports).
        target_compile_options(${TACZ_MOD_LIBRARY} PRIVATE
                -ffunction-sections -fdata-sections)
        target_link_options(${TACZ_MOD_LIBRARY} PRIVATE
                "-Wl,-z,max-page-size=16384"
                "-Wl,--gc-sections"
                "-Wl,--exclude-libs,ALL")
        # pl::memory::hook lives in libpreloader.so. Leave it unresolved at
        # static link time and let the DT_NEEDED below resolve it at load time;
        # without that entry dlopen() fails with "cannot locate symbol".
        target_link_options(${TACZ_MOD_LIBRARY} PRIVATE
                "-Wl,--unresolved-symbols=ignore-all")
        if(TACZ_LINK_PRELOADER)
            add_dependencies(${TACZ_MOD_LIBRARY} tacz_preloader_stub)
            target_link_options(${TACZ_MOD_LIBRARY} PRIVATE
                    "-Wl,--no-as-needed"
                    "$<TARGET_FILE:tacz_preloader_stub>")
        endif()
    endif()

    set_target_properties(${TACZ_MOD_LIBRARY} PROPERTIES
            OUTPUT_NAME "${TACZ_MOD_LIBRARY}"
            CXX_VISIBILITY_PRESET hidden
            VISIBILITY_INLINES_HIDDEN ON)

    if(CMAKE_STRIP)
        add_custom_command(TARGET ${TACZ_MOD_LIBRARY} POST_BUILD
                COMMAND "${CMAKE_STRIP}" --strip-unneeded "$<TARGET_FILE:${TACZ_MOD_LIBRARY}>"
                COMMENT "Stripping ${TACZ_MOD_LIBRARY}"
                VERBATIM)
    endif()

    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/manifest.json.in"
            "${CMAKE_CURRENT_BINARY_DIR}/manifest.json" @ONLY)

    # Optional prebuilt item catalog (generated by the host tacz_catalog_dump tool and
    # bundled as data/tacz_item_catalog.json). Empty = the mod reads the packs directly.
    set(TACZ_CATALOG_JSON "" CACHE FILEPATH "Prebuilt tacz_item_catalog.json to bundle")

    set(_package_args
            --library "$<TARGET_FILE:${TACZ_MOD_LIBRARY}>"
            --manifest "${CMAKE_CURRENT_BINARY_DIR}/manifest.json"
            --mod-id "${TACZ_MOD_ID}"
            --license-file "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
            --ui-notice-dir "${CMAKE_CURRENT_SOURCE_DIR}/resources/android/touch_buttons"
            --output "${CMAKE_CURRENT_BINARY_DIR}/${TACZ_MOD_ID}-${TACZ_MOD_VERSION}-${CMAKE_ANDROID_ARCH_ABI}.levipack")
    if(TACZ_CATALOG_JSON)
        list(APPEND _package_args --catalog "${TACZ_CATALOG_JSON}")
    endif()
    # The default gun pack is ~107 MB of assets but only ~50 MB compressed, and the
    # mod cannot do anything useful without it: bundle it by default so a single
    # .levipack is a complete install (TACZ_BUNDLE_GUNPACKS=OFF for a slim build).
    if(TACZ_BUNDLE_GUNPACKS)
        list(APPEND _package_args --data-dir "${CMAKE_CURRENT_SOURCE_DIR}/packs")
    endif()
    # The behavior/resource packs ride along inside the mod so LeviLauncher's
    # BundledResourcePackInstaller installs them automatically — the same way
    # the Windows port ships them next to tacz.dll for LeviLamina.
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/packs/behavior_packs"
            AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/packs/resource_packs")
        list(APPEND _package_args --addon-packs-dir "${CMAKE_CURRENT_SOURCE_DIR}/packs")
    endif()

    add_custom_target(tacz_package
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/package_levipack.py"
            ${_package_args}
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
            DEPENDS ${TACZ_MOD_LIBRARY}
            COMMENT "Packaging ${TACZ_MOD_ID} for LeviLauncher"
            VERBATIM)
endif()
