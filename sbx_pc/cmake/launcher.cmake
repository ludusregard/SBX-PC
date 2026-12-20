# The launcher and installer (src/launcher/, docs/launcher.md): sbx.exe, which
# installs the game's content from the player's disc and starts the engine
# (sbx_pc.exe). Standalone: no renderer, no game code.

enable_language(C)

# zstd (thirdparty/zstd, BSD) for ZArchive sources: the decoder only. The
# tests also take the encoder to make their own archives.
file(GLOB SBX_ZSTD_COMMON thirdparty/zstd/lib/common/*.c)
file(GLOB SBX_ZSTD_DECOMPRESS thirdparty/zstd/lib/decompress/*.c)
file(GLOB SBX_ZSTD_COMPRESS thirdparty/zstd/lib/compress/*.c)
add_library(sbx_zstd STATIC ${SBX_ZSTD_COMMON} ${SBX_ZSTD_DECOMPRESS})
target_include_directories(sbx_zstd PUBLIC thirdparty/zstd/lib)
target_compile_definitions(sbx_zstd PRIVATE ZSTD_DISABLE_ASM ZSTD_MULTITHREAD=0)
add_library(sbx_zstd_compress STATIC ${SBX_ZSTD_COMPRESS})
target_compile_definitions(sbx_zstd_compress PRIVATE ZSTD_DISABLE_ASM ZSTD_MULTITHREAD=0)
target_link_libraries(sbx_zstd_compress PUBLIC sbx_zstd)

# libmspack's LZX decoder (thirdparty/libmspack, LGPL 2.1) for the game's
# executable, which the launcher loads at install time.
add_library(sbx_mspack STATIC
    thirdparty/libmspack/libmspack/mspack/lzxd.c
    thirdparty/libmspack/libmspack/mspack/system.c
)
target_include_directories(sbx_mspack PUBLIC thirdparty/libmspack/libmspack/mspack)
target_compile_definitions(sbx_mspack PRIVATE HAVE_STDLIB_H HAVE_STRING_H HAVE_LIMITS_H)

# game/ucl.cpp (the archives' decompressor, host memory only) is here so the
# launcher unpacks the game data with the engine's own code; the engine links
# it from this library.
add_library(sbx_install STATIC
    src/game/ucl.cpp
    src/launcher/aes128.cpp
    src/launcher/car_addons.cpp
    src/launcher/car_saves.cpp
    src/launcher/engine_tables.cpp
    src/launcher/engine_info.cpp
    src/launcher/engine_tables.cpp
    src/launcher/game_data.cpp
    src/launcher/games.cpp
    src/launcher/hashing.cpp
    src/launcher/identify.cpp
    src/launcher/image_map.cpp
    src/launcher/image_map_sbx.cpp
    src/launcher/image_translation.cpp
    src/launcher/install.cpp
    src/launcher/known_builds.cpp
    src/launcher/known_files.cpp
    src/launcher/loose_data.cpp
    src/launcher/manifests.cpp
    src/launcher/mods.cpp
    src/launcher/overlay_files.cpp
    src/launcher/part_addons.cpp
    src/launcher/profiles.cpp
    src/launcher/settings_files.cpp
    src/launcher/source.cpp
    src/launcher/table_dump.cpp
    src/launcher/table_patch.cpp
    src/launcher/xex_identity.cpp
    src/launcher/xex_loader.cpp
    src/launcher/xdbf.cpp
    src/launcher/xml.cpp
    src/launcher/zarchive.cpp
)
target_include_directories(sbx_install PUBLIC src)
target_include_directories(sbx_install PRIVATE thirdparty/xxHash)
target_link_libraries(sbx_install PRIVATE sbx_zstd sbx_mspack)
if(WIN32)
    # The known folders (profiles.cpp).
    target_link_libraries(sbx_install PRIVATE shell32 ole32)
endif()

add_executable(sbx src/launcher/main.cpp)
target_link_libraries(sbx PRIVATE sbx_install)
if(WIN32)
    # The launcher's icon (the game's window takes the disc's title image).
    target_sources(sbx PRIVATE src/resources/app.rc)
endif()

# The window: SDL3 and Dear ImGui, the copies the engine builds with
# (SBX_LAUNCHER_IMGUI_DIR: Dear ImGui's source folder, its backends inside).
# Without them sbx is the command line only.
if(NOT DEFINED SBX_LAUNCHER_IMGUI_DIR)
    set(SBX_LAUNCHER_IMGUI_DIR "${SBX_IMGUI_DIR}")
endif()
if(TARGET SDL3::SDL3 AND EXISTS "${SBX_LAUNCHER_IMGUI_DIR}/imgui.cpp")
    add_library(sbx_launcher_window STATIC
        src/launcher/achievements_page.cpp
        src/launcher/settings_page.cpp
        src/launcher/text.cpp
        src/launcher/window.cpp
        ${SBX_LAUNCHER_IMGUI_DIR}/imgui.cpp
        ${SBX_LAUNCHER_IMGUI_DIR}/imgui_draw.cpp
        ${SBX_LAUNCHER_IMGUI_DIR}/imgui_tables.cpp
        ${SBX_LAUNCHER_IMGUI_DIR}/imgui_widgets.cpp
        ${SBX_LAUNCHER_IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
        ${SBX_LAUNCHER_IMGUI_DIR}/backends/imgui_impl_sdlgpu3.cpp
    )
    target_include_directories(sbx_launcher_window PRIVATE
        ${SBX_LAUNCHER_IMGUI_DIR} ${SBX_LAUNCHER_IMGUI_DIR}/backends)
    target_link_libraries(sbx_launcher_window PUBLIC sbx_install SDL3::SDL3)
    target_link_libraries(sbx PRIVATE sbx_launcher_window)
    target_compile_definitions(sbx PRIVATE SBX_LAUNCHER_WINDOW=1)
    # The window's text (data/LAUNCHER/LANGUAGE/<CODE>.xml) beside the launcher.
    add_custom_command(TARGET sbx POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/data/LAUNCHER" "$<TARGET_FILE_DIR:sbx>/LAUNCHER")
    if(WIN32)
        # A window program that still starts at wmain (the command line).
        set_target_properties(sbx PROPERTIES WIN32_EXECUTABLE ON)
        target_link_options(sbx PRIVATE "LINKER:/ENTRY:wmainCRTStartup")
    endif()
endif()

# Unit tests on a disc image the test makes itself; no game data needed.
add_executable(sbx_launcher_tests tests/launcher/launcher_tests.cpp)
target_link_libraries(sbx_launcher_tests PRIVATE sbx_install sbx_zstd_compress)
# The golden image test reads the shipped install table (it runs only when
# SBX_TEST_SBX_XEX and SBX_TEST_ITC_XEX name the two discs).
target_compile_definitions(sbx_launcher_tests PRIVATE SBX_TEST_ASSETS="${CMAKE_CURRENT_SOURCE_DIR}/../assets")
# The table round trip reads the shipped schema (and the repo's decrypted image, if any).
target_compile_definitions(sbx_launcher_tests PRIVATE SBX_TEST_SCHEMA="${CMAKE_CURRENT_SOURCE_DIR}/data/TABLES.xml")

enable_testing()
add_test(NAME launcher_unit COMMAND sbx_launcher_tests)
