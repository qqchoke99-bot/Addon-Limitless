# M17 R2 native implementation, staged separately from the legacy fallback.
# The supplied source targets 1.26.66.01_RC0. Do not treat successful linking
# as a 1.26.62 port or package it as one until the engine bridge is adapted.
if(NOT ANDROID)
    message(FATAL_ERROR "The M17 native target requires the Android NDK")
endif()

set(TACZ_M17_LCT_ROOT "" CACHE PATH "Optional LeviCreativeTabs 1.0.3 source root")
FetchContent_Declare(m17_stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG 6b5799bae8a1fe3792691ef4b72ae26434c3e799)
FetchContent_Populate(m17_stb)

set(M17_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated_m17")
set(M17_ASSETS_HEADER "${M17_GENERATED_DIR}/TaczBuiltinAssets.h")
file(GLOB_RECURSE M17_ASSET_INPUTS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/*"
    "${PROJECT_SOURCE_DIR}/resources/tacz/*")
add_custom_command(
    OUTPUT "${M17_ASSETS_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gen_builtin_assets.py"
            "${PROJECT_SOURCE_DIR}" "${M17_ASSETS_HEADER}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/gen_builtin_assets.py" ${M17_ASSET_INPUTS}
    VERBATIM)
add_custom_target(tacz_m17_builtin_assets DEPENDS "${M17_ASSETS_HEADER}")

# GunAudio includes stb_vorbis.c in declaration-only mode. Compile one separate
# implementation, exactly as the M17 build script does.
add_library(tacz_m17_vorbis STATIC "${m17_stb_SOURCE_DIR}/stb_vorbis.c")
target_compile_definitions(tacz_m17_vorbis PRIVATE STB_VORBIS_NO_STDIO STB_VORBIS_NO_PUSHDATA_API)
set_target_properties(tacz_m17_vorbis PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(tacz_m17_android SHARED
    src/StbImage.cpp src/CreativeTabsBridge.cpp src/EngineAnchors.cpp
    src/GunAudio.cpp src/GunRenderer3D.cpp src/GunRuntime.cpp
    src/HudOverlay.cpp src/TouchControls.cpp src/Main.cpp)
add_dependencies(tacz_m17_android tacz_m17_builtin_assets)
# This header extends the portable core's builtins with M17 button/ingredient
# icons and font. It must be found before the original generated header.
target_include_directories(tacz_m17_android BEFORE PRIVATE
    "${M17_GENERATED_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${m17_stb_SOURCE_DIR}" "${preloader_android_SOURCE_DIR}/include")
target_compile_definitions(tacz_m17_android PRIVATE FMT_HEADER_ONLY=1 SOL_ALL_SAFETIES_ON=1)
target_link_libraries(tacz_m17_android PRIVATE tacz_core tacz_m17_vorbis log android EGL GLESv3 z dl)
target_compile_options(tacz_m17_android PRIVATE -ffunction-sections -fdata-sections)
target_link_options(tacz_m17_android PRIVATE
    "-Wl,-z,max-page-size=16384" "-Wl,-z,noexecstack"
    "-Wl,--gc-sections" "-Wl,--exclude-libs,ALL"
    "-Wl,--unresolved-symbols=ignore-all")
if(TACZ_LINK_PRELOADER)
    add_dependencies(tacz_m17_android tacz_preloader_stub)
    target_link_options(tacz_m17_android PRIVATE "-Wl,--no-as-needed" "$<TARGET_FILE:tacz_preloader_stub>")
endif()
set_target_properties(tacz_m17_android PROPERTIES
    OUTPUT_NAME "tacz_m17" CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

# The supplied archive includes only LCT's three patched files, not its other
# sources. With the exact source tree supplied, restore its embedded mode;
# otherwise M17's original external-LCT path remains available.
if(TACZ_M17_LCT_ROOT)
    set(LCT "${TACZ_M17_LCT_ROOT}")
    foreach(required src/api/Api.cpp src/engine/GameProfile.cpp src/ui/JsonUiComposer.cpp include)
        if(NOT EXISTS "${LCT}/${required}")
            message(FATAL_ERROR "Missing LeviCreativeTabs source: ${LCT}/${required}")
        endif()
    endforeach()
    add_library(tacz_m17_lct STATIC
        "${LCT}/src/api/Api.cpp" "${LCT}/src/config/Config.cpp"
        "${LCT}/src/core/ItemCatalog.cpp" "${LCT}/src/core/Registry.cpp"
        "${LCT}/src/core/TabModel.cpp" "${LCT}/src/core/Validation.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/lct_patch/EngineBridge.cpp"
        "${LCT}/src/engine/GameProfile.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/lct_patch/Sessions.cpp"
        "${LCT}/src/ui/JsonUiComposer.cpp")
    set_target_properties(tacz_m17_lct PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_include_directories(tacz_m17_lct PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/lct_patch" "${LCT}/include" "${LCT}/src"
        "${LCT}/third_party/fmt/include" "${nlohmann_json_SOURCE_DIR}/include"
        "${preloader_android_SOURCE_DIR}/include")
    target_compile_definitions(tacz_m17_lct PRIVATE FMT_HEADER_ONLY=1)
    target_compile_definitions(tacz_m17_android PRIVATE TACZ_EMBED_LCT=1)
    target_include_directories(tacz_m17_android PRIVATE "${LCT}/include" "${LCT}/src")
    target_link_libraries(tacz_m17_android PRIVATE tacz_m17_lct)
else()
    message(WARNING "M17 embedded CreativeTabs source is missing; only external CreativeTabs support is compiled")
endif()
