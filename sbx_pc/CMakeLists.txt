# sbx - ReXGlue Recompiled Project
#
# SDK boilerplate lives in generated/rexglue.cmake.

cmake_minimum_required(VERSION 3.25)
project(sbx LANGUAGES CXX)

# The engine is sbx_pc (sbx_pc.exe); sbx (sbx.exe) is the launcher
# (cmake/launcher.cmake), which starts it.
set(REXGLUE_HOST_TARGET sbx_pc)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The renderer (src/renderer/: the shared passes on the GPU layer in
# src/renderer/gpu/, its Vulkan back end in src/renderer/vulkan/, D3D12 in
# src/renderer/d3d12/; see docs/renderer.md) is the only renderer. The SDK's
# Xenos plugin isn't built.

# Apply this project's patches to the rexglue-sdk submodule, skipping any
# already applied. See patches/rexglue-sdk/ for what each one works around.
if(REXSDK_DIR)
    file(GLOB SBX_SDK_PATCHES "${CMAKE_CURRENT_SOURCE_DIR}/../patches/rexglue-sdk/*.patch")
    list(SORT SBX_SDK_PATCHES)
    if(SBX_SDK_PATCHES)
        # Patches touching nearby lines can't each be checked alone once a
        # later one is applied. They're always applied in order, so if the
        # last one is applied, they all are.
        list(GET SBX_SDK_PATCHES -1 last_patch)
        execute_process(
            COMMAND git -C "${REXSDK_DIR}" apply --reverse --check "${last_patch}"
            RESULT_VARIABLE all_applied OUTPUT_QUIET ERROR_QUIET)
        if(all_applied EQUAL 0)
            set(SBX_SDK_PATCHES "")
        endif()
    endif()
    foreach(patch IN LISTS SBX_SDK_PATCHES)
        execute_process(
            COMMAND git -C "${REXSDK_DIR}" apply --reverse --check "${patch}"
            RESULT_VARIABLE already_applied OUTPUT_QUIET ERROR_QUIET)
        if(NOT already_applied EQUAL 0)
            execute_process(
                COMMAND git -C "${REXSDK_DIR}" apply "${patch}"
                RESULT_VARIABLE apply_result)
            if(NOT apply_result EQUAL 0)
                message(FATAL_ERROR "Failed to apply SDK patch ${patch}")
            endif()
            message(STATUS "Applied SDK patch ${patch}")
        endif()
    endforeach()
endif()

# ThinLTO, Linux (ld.lld) and Windows (lld-link) take different link options.
option(SBX_LTO "Linux: build with ThinLTO (needs lld)" OFF)
if(SBX_LTO AND NOT WIN32)
    add_compile_options(-flto=thin)
    add_link_options(-flto=thin -fuse-ld=lld
        -Wl,--thinlto-cache-dir=${CMAKE_BINARY_DIR}/thinlto-cache)
endif()
option(SBX_MEASURE "The cut's measures: a hook on every generated function and import (--log_recompiled, --log_originals, --log_imports)" OFF)
option(SBX_KERNEL_IMPORTS "SBX defines the kernel imports it answers (--sbx_kernel_*; off: ReXGlue's own, the settings absent)" ON)
# The cut's step 6: SBX's own main() (src/app/main.cpp) in place of ReXGlue's app;
# no ReXGlue app, runtime or kernel is made (the library stays linked until the cut).
option(SBX_OWN_MAIN "SBX's own main(): no ReXApp, no ReXGlue runtime made (needs SBX_KERNEL_IMPORTS)" ON)
if(SBX_OWN_MAIN AND NOT SBX_KERNEL_IMPORTS)
    message(FATAL_ERROR "SBX_OWN_MAIN needs SBX_KERNEL_IMPORTS: SBX's kernel answers the game's imports")
endif()
if(SBX_OWN_MAIN AND SBX_MEASURE)
    message(FATAL_ERROR "SBX_MEASURE's import hooks run ReXGlue's answers, which SBX_OWN_MAIN doesn't make")
endif()
option(SBX_WIN_LTO "Windows: build with ThinLTO (lld-link)" OFF)
if(WIN32 AND SBX_WIN_LTO)
    add_compile_options(-flto=thin)
    add_link_options(-flto=thin "LINKER:/lldltocache:${CMAKE_BINARY_DIR}/thinlto-cache")
endif()

# SBX's renderer needs the SDK's Vulkan headers; the SDK's own D3D12 backend
# is unused (SBX has its own, src/renderer/d3d12/).
set(REXGLUE_USE_VULKAN ON CACHE BOOL "" FORCE)
set(REXGLUE_USE_D3D12 OFF CACHE BOOL "" FORCE)

include(generated/rexglue.cmake)

# Sources
set(SBX_SOURCES
    src/main.cpp
    src/audio/cues/cue_runtime.cpp
    src/audio/cues/output_hook.cpp
    src/audio/cues/wav_recorder.cpp
    src/audio/cues/xact_files.cpp
    src/audio/native_audio.cpp
    src/audio/voices/reverb.cpp
    src/audio/voices/voice_mixer.cpp
    src/audio/output.cpp
    src/audio/output_driver.cpp
    src/audio/output_mix.cpp
    src/debug/crash_log.cpp
    src/debug/frame_state_diff.cpp
    src/debug/import_hooks.cpp
    src/debug/measure.cpp
    src/game/accessories.cpp
    src/game/achievements.cpp
    src/game/action_mappers.cpp
    src/game/after_race_menu.cpp
    src/game/ai_drivers.cpp
    src/game/app_start_up.cpp
    src/game/app_states.cpp
    src/game/archive.cpp
    src/hooks/autosave.cpp
    src/game/boot_mode.cpp
    src/game/c_runtime.cpp
    src/game/c_runtime_exit.cpp
    src/game/c_runtime_format.cpp
    src/game/c_runtime_init.cpp
    src/game/c_runtime_long_double.cpp
    src/game/c_runtime_math.cpp
    src/game/c_runtime_parse.cpp
    src/game/c_runtime_start.cpp
    src/game/c_runtime_strings.cpp
    src/game/camera_modes.cpp
    src/game/camera_projection.cpp
    src/game/cameras.cpp
    src/game/car_dealer.cpp
    src/game/car_list.cpp
    src/game/car_makers.cpp
    src/game/car_models.cpp
    src/game/car_physics.cpp
    src/game/car_settings.cpp
    src/game/car_settings_steps.cpp
    src/game/car_sounds.cpp
    src/game/car_specs.cpp
    src/game/car_voices.cpp
    src/game/career.cpp
    src/game/career_garage.cpp
    src/game/career_picks.cpp
    src/game/career_progress.cpp
    src/game/career_results.cpp
    src/game/collision.cpp
    src/game/collision_world.cpp
    src/game/content_packages.cpp
    src/game/controller_options.cpp
    src/game/course_options.cpp
    src/game/course_scenery.cpp
    src/hooks/create_file.cpp
    src/hooks/custom_music.cpp
    src/hooks/cut_car_wheels.cpp
    src/game/data_file.cpp
    src/game/data_load.cpp
    src/game/data_tables.cpp
    src/game/file_layer.cpp
    src/hooks/font.cpp
    src/game/files.cpp
    src/game/files_system.cpp
    src/game/framework.cpp
    src/game/front_end_car_draw.cpp
    src/game/front_end_helpers.cpp
    src/game/front_end_movies.cpp
    src/game/game_modes.cpp
    src/game/garage_screen.cpp
    src/game/input.cpp
    src/game/library_leftovers.cpp
    src/game/lights.cpp
    src/game/load_poll.cpp
    src/game/location_screen.cpp
    src/game/material_passes.cpp
    src/game/matrix_math.cpp
    src/game/menu_helpers.cpp
    src/game/menu_list.cpp
    src/game/menu_sounds.cpp
    src/game/minimap.cpp
    src/game/mode_tick.cpp
    src/game/model_animation.cpp
    src/game/models.cpp
    src/game/morph.cpp
    src/game/options_load_save.cpp
    src/hooks/parking_area_wheels.cpp
    src/hooks/kd3_test.cpp
    src/hooks/patch_loader.cpp
    src/hooks/post_effects.cpp
    src/hooks/post_race.cpp
    src/hooks/texture_library.cpp
    src/game/options_page_input.cpp
    src/game/options_page_steps.cpp
    src/game/options_pages.cpp
    src/game/options_screen.cpp
    src/game/pause_menu.cpp
    src/game/post_effect_objects.cpp
    src/game/positional_audio.cpp
    src/game/power_graph.cpp
    src/game/race_camera.cpp
    src/game/race_dialog.cpp
    src/game/race_end.cpp
    src/game/race_event.cpp
    src/game/race_flow.cpp
    src/game/race_hud.cpp
    src/game/race_hud_object.cpp
    src/game/race_loading.cpp
    src/game/race_menu.cpp
    src/game/race_overlay_deletes.cpp
    src/game/race_overlay_vectors.cpp
    src/game/race_overlays.cpp
    src/game/race_progress.cpp
    src/game/race_result_screens.cpp
    src/game/race_results.cpp
    src/game/race_mode_zones.cpp
    src/game/race_scene.cpp
    src/game/race_screens.cpp
    src/game/race_setup.cpp
    src/game/race_sounds.cpp
    src/game/race_states.cpp
    src/game/race_update.cpp
    src/game/race_world.cpp
    src/game/racer_controllers.cpp
    src/game/replay_snapshots.cpp
    src/game/replay_theater.cpp
    src/game/rigid_body.cpp
    src/game/rival_list.cpp
    src/game/save_data.cpp
    src/game/save_interface.cpp
    src/game/save_screen.cpp
    src/game/render_commands.cpp
    src/game/render_queue.cpp
    src/game/scene.cpp
    src/game/scene_loaders.cpp
    src/game/scene_models.cpp
    src/game/scene_target.cpp
    src/game/scenery_lists.cpp
    src/game/screen_constructors.cpp
    src/game/screen_movie_handlers.cpp
    src/game/screen_objects.cpp
    src/game/second_set.cpp
    src/game/shader_objects.cpp
    src/game/skinning.cpp
    src/game/sound_cues.cpp
    src/game/spec_sheet_pages.cpp
    src/game/split_pause_menu.cpp
    src/game/sprites.cpp
    src/game/stand_models.cpp
    src/game/start_up.cpp
    src/game/static_init.cpp
    src/game/std_list.cpp
    src/game/std_string.cpp
    src/game/sticker_editor.cpp
    src/game/strings_and_font.cpp
    src/game/system_events.cpp
    src/game/system_library.cpp
    src/game/tables.cpp
    src/game/texture_compression.cpp
    src/hooks/title_screen.cpp
    src/game/text_encoding.cpp
    src/game/threads.cpp
    src/game/threads_system.cpp
    src/game/title_screen.cpp
    src/game/toc_remap.cpp
    src/game/track_collision.cpp
    src/game/track_route.cpp
    src/game/track_zones.cpp
    src/game/tuning_commands.cpp
    src/game/tuning_machine.cpp
    src/game/tuning_menu_input.cpp
    src/game/tuning_menu_pages.cpp
    src/game/tuning_pages.cpp
    src/game/tuning_screen.cpp
    src/game/tuning_tables.cpp
    src/game/type2_dialog.cpp
    src/game/type2_hub.cpp
    src/game/type2_modes.cpp
    src/game/type2_screens.cpp
    src/game/type67_first_screens.cpp
    src/game/type67_lists.cpp
    src/game/type67_modes.cpp
    src/game/type67_panels.cpp
    src/game/type8_list_parts.cpp
    src/game/type8_lists.cpp
    src/game/type8_mode.cpp
    src/game/type8_panel_screen.cpp
    src/game/ucl.cpp
    src/game/ui_movies.cpp
    src/game/ui_movie_draw.cpp
    src/game/ui_movie_nodes.cpp
    src/game/ui_movie_text.cpp
    src/hooks/unlock_cut_cars.cpp
    src/hooks/paint_swatches.cpp
    src/game/units.cpp
    src/game/user_info_screen.cpp
    src/game/users_and_save_slots.cpp
    src/game/allocators.cpp
    src/game/command_list.cpp
    src/game/heap.cpp
    src/game/memory_pages.cpp
    src/game/memory_system.cpp
    src/game/movie_player.cpp
    src/game/network.cpp
    src/game/online_dialogs.cpp
    src/game/online_lobby.cpp
    src/game/online_mode.cpp
    src/game/online_mode_select.cpp
    src/game/online_ranking.cpp
    src/game/online_requests.cpp
    src/game/online_results.cpp
    src/game/online_room.cpp
    src/game/online_sessions.cpp
    src/game/online_time_attack.cpp
    src/game/car_settings_update.cpp
    src/game/kind6_menu.cpp
    src/game/part_draws.cpp
    src/game/platform_objects.cpp
    src/game/shader_compile.cpp
    src/game/type12_screens.cpp
    src/game/type12_car_pick.cpp
    src/game/type12_mode.cpp
    src/game/uv_maps.cpp
    src/game/video_output.cpp
    src/game/xapi.cpp
    src/game/vehicle.cpp
    src/game/vehicle_accessors.cpp
    src/game/vehicle_setup.cpp
    src/game/vehicle_step.cpp
    src/game/vinyl_editor.cpp
    src/game/vinyl_sheet.cpp
    src/game/voice.cpp
    src/game/wheel_setups.cpp
    src/game/xact.cpp
    src/game/xact_runtime.cpp
    src/game/xaudio.cpp
    src/hooks/xma.cpp
    src/input/keyboard.cpp
    src/input/pads.cpp
    src/system/achievements.cpp
    src/system/call_table.cpp
    src/system/image_map.cpp
    src/system/notifications.cpp
    src/system/system_ui.cpp
    src/system/tables.cpp
    src/subtick/camera_cuts.cpp
    src/subtick/car_transforms.cpp
    src/subtick/tick_tags.cpp
    src/subtick/ui_blend.cpp
    src/subtick/ui_samples.cpp
    src/subtick/frame_pacer.cpp
    src/subtick/game_messages.cpp
    src/subtick/input.cpp
    src/subtick/input_weights.cpp
    src/subtick/per_frame_logic.cpp
    src/subtick/renderer_hooks.cpp
    src/online/car_audio_log.cpp
    src/online/eos_link.cpp
    src/online/host_net.cpp
    src/online/lan_link.cpp
    src/online/offline_answers.cpp
    src/online/online.cpp
    src/online/sessions.cpp
    src/online/sockets.cpp
    src/online/stats.cpp
    src/online/tick_sync.cpp
)
list(APPEND SBX_SOURCES
    src/base/launch.cpp
    src/base/log.cpp
    src/base/log_sdk.cpp
    src/base/paths.cpp
    src/base/setting_choices.cpp
    src/base/settings.cpp
    src/base/settings_file.cpp
    src/helpers/executable.cpp
    src/renderer/app_window.cpp
    src/renderer/buffers.cpp
    src/renderer/command_lists.cpp
    src/renderer/kept_frame.cpp
    src/renderer/kept_patches.cpp
    src/renderer/kept_ui.cpp
    src/renderer/debug_camera.cpp
    src/renderer/disk_cache.cpp
    src/renderer/device.cpp
    src/renderer/device_calls.cpp
    src/renderer/device_create.cpp
    src/renderer/device_draws.cpp
    src/renderer/device_link.cpp
    src/renderer/device_present.cpp
    src/renderer/scaler_filters.cpp
    src/renderer/device_resolves.cpp
    src/renderer/device_resources.cpp
    src/renderer/draw_hooks.cpp
    src/renderer/draw_packets.cpp
    src/renderer/link_hooks.cpp
    src/renderer/frame_dump.cpp
    src/renderer/gpu_link.cpp
    src/renderer/gpu_memory.cpp
    src/renderer/host_textures.cpp
    src/renderer/hdr_present.cpp
    src/renderer/pipeline_list.cpp
    src/renderer/replay_hooks.cpp
    src/renderer/resolve_hooks.cpp
    src/renderer/resource_hooks.cpp
    src/renderer/replaced_textures.cpp
    src/renderer/state.cpp
    src/renderer/state_hooks.cpp
    src/renderer/texture_encoding.cpp
    src/renderer/gpu/gpu.cpp
    src/renderer/gpu_defs.cpp
    src/renderer/overlay.cpp
    src/renderer/overlay_system.cpp
    src/renderer/passes.cpp
    src/renderer/passes_ao.cpp
    src/renderer/passes_debug.cpp
    src/renderer/passes_draw.cpp
    src/renderer/passes_kept.cpp
    src/renderer/passes_mirror.cpp
    src/renderer/passes_pipelines.cpp
    src/renderer/passes_post.cpp
    src/renderer/passes_targets.cpp
    src/renderer/upscaler.cpp
    src/renderer/guest_ranges.cpp
    src/renderer/microcode.cpp
    src/renderer/port_spirv.cpp
    src/renderer/present_hooks.cpp
    src/renderer/shader_ports.cpp
    src/renderer/sdk_gpu.cpp
    src/renderer/shaders.cpp
    src/renderer/system_stats.cpp
    src/renderer/renderer.cpp
    src/renderer/textures.cpp
    src/renderer/vblank_clock.cpp
    src/renderer/hitch_log.cpp
    src/renderer/window.cpp
    src/renderer/vulkan/gpu_vulkan.cpp
    src/renderer/vulkan/overlay_vulkan.cpp
    src/renderer/vulkan/presenter_vulkan.cpp
    src/renderer/vulkan/vulkan_functions.cpp
    src/movies/movie.cpp
    src/hooks/movies.cpp
    src/hooks/intro_movie.cpp
)
# Hooks in src/hooks/ override generated functions (docs/functions.md).

# With SBX_OWN_MAIN the program starts in src/app/main.cpp; the generated code's
# calls into ReXGlue's runtime and the video imports are SBX's
# (src/app/runtime_stand_ins.cpp, src/guest/kernel/video_imports.cpp).
if(SBX_OWN_MAIN)
    list(REMOVE_ITEM SBX_SOURCES src/main.cpp)
    list(APPEND SBX_SOURCES
        src/app/main.cpp
        src/app/runtime_stand_ins.cpp
        src/guest/kernel/video_imports.cpp)
endif()

if(WIN32)
    add_executable(sbx_pc WIN32 ${SBX_SOURCES})
else()
    add_executable(sbx_pc ${SBX_SOURCES})
endif()

# No GPU plugin: the native renderer replaces the SDK's Xenos plugin.
rexglue_setup_target(sbx_pc)

# SBX_OWN_MAIN: the SDK's entry point and ReXApp, which rexglue_setup_target
# adds to the program, are left out.
if(SBX_OWN_MAIN)
    get_target_property(SBX_ALL_SOURCES sbx_pc SOURCES)
    list(FILTER SBX_ALL_SOURCES EXCLUDE REGEX "/(windowed_app_main_sdl|rex_app)\\.cpp$")
    set_property(TARGET sbx_pc PROPERTY SOURCES ${SBX_ALL_SOURCES})
    target_compile_definitions(sbx_pc PRIVATE SBX_OWN_MAIN=1)
endif()

# The cut's measures (src/debug/measure.*): first in the generated code's precompiled header,
# so its DEFINE_REX_FUNC gives way to the entry hook's.
if(SBX_MEASURE)
    target_compile_definitions(sbx_pc PRIVATE SBX_MEASURE=1)
    set_property(TARGET sbx_pc_recomp PROPERTY PRECOMPILE_HEADERS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/debug/entry_hook.h"
        "${REXGLUE_ENTRYPOINT_INCLUDE_DIR}/sbx_pch.h")
endif()

# SBX's kernel imports (src/guest/kernel/, the cut's step 3): each import SBX defines takes every
# caller; a group whose --sbx_kernel_* setting is off runs ReXGlue's answer, found by name.
if(SBX_KERNEL_IMPORTS)
    target_sources(sbx_pc PRIVATE
        src/guest/kernel/imports.cpp
        src/guest/kernel/clock.cpp
        src/guest/kernel/format.cpp
        src/guest/kernel/helpers.cpp
        src/guest/kernel/memory_link.cpp
        src/guest/kernel/sync.cpp
        src/guest/kernel/tls.cpp
        src/guest/kernel/threads.cpp
        src/guest/kernel/thread_imports.cpp
        src/guest/kernel/thread_link.cpp
        src/guest/kernel/handles.cpp
        src/guest/kernel/handle_link.cpp
        src/guest/kernel/event_imports.cpp
        src/guest/kernel/system_imports.cpp
        src/guest/memory.cpp
        src/guest/kernel/title.cpp
        src/guest/kernel/memory_imports.cpp
        src/guest/kernel/helper_imports.cpp)
    # files_system.cpp and start_up.cpp reach SBX's threads only when they're built.
    target_compile_definitions(sbx_pc PRIVATE SBX_KERNEL_IMPORTS=1)
endif()
if(NOT WIN32 AND (SBX_MEASURE OR SBX_KERNEL_IMPORTS))
    target_link_libraries(sbx_pc PRIVATE ${CMAKE_DL_LIBS})
endif()

# SBX's call table (src/system/call_table.h): guest address -> native function,
# generated from src/ by tools/derex/call_table.py on every build that changes
# a source; the two files are rewritten only when the table changes, so only
# then do they recompile.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
file(GLOB_RECURSE SBX_CALL_TABLE_INPUTS CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h)
set(SBX_CALL_TABLE_DIR ${CMAKE_CURRENT_BINARY_DIR}/call_table)
add_custom_command(
    OUTPUT ${SBX_CALL_TABLE_DIR}/call_table.stamp
    BYPRODUCTS ${SBX_CALL_TABLE_DIR}/call_table_entries.cpp ${SBX_CALL_TABLE_DIR}/call_table_originals.cpp
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/derex/call_table.py
        --src ${CMAKE_CURRENT_SOURCE_DIR}/src
        --generated ${CMAKE_CURRENT_SOURCE_DIR}/generated/default
        --functions ${CMAKE_CURRENT_SOURCE_DIR}/../docs/functions.md
        --out-dir ${SBX_CALL_TABLE_DIR}
        --stamp ${SBX_CALL_TABLE_DIR}/call_table.stamp
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/derex/call_table.py
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/derex/reach.py
        ${SBX_CALL_TABLE_INPUTS}
        ${CMAKE_CURRENT_SOURCE_DIR}/generated/default/sbx_init.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../docs/functions.md
    COMMENT "Generating SBX's call table"
    VERBATIM)
add_custom_target(sbx_call_table DEPENDS ${SBX_CALL_TABLE_DIR}/call_table.stamp)
add_dependencies(sbx_pc sbx_call_table)
target_sources(sbx_pc PRIVATE
    ${SBX_CALL_TABLE_DIR}/call_table_entries.cpp
    ${SBX_CALL_TABLE_DIR}/call_table_originals.cpp)

# Our settings come off the command line before the SDK's parser sees it
# (src/main.cpp): on Linux the C runtime calls our __wrap_main, which calls
# the SDK's main with the rest. (Windows filters from a C runtime
# initializer instead.)
if(NOT WIN32 AND NOT SBX_OWN_MAIN)
    target_link_options(sbx_pc PRIVATE "LINKER:--wrap=main")
endif()

# On Linux sbx_pc looks for librexruntime and libTracyClient next to itself
# ($ORIGIN), but the SDK only copies them there on Windows and macOS.
if(UNIX AND NOT APPLE)
    foreach(lib rexruntime TracyClient)
        if(TARGET ${lib})
            add_custom_command(TARGET sbx_pc POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:${lib}> $<TARGET_FILE_DIR:sbx_pc>
                VERBATIM)
        endif()
    endforeach()
endif()

target_include_directories(sbx_pc PRIVATE src)

# Online play (src/online/, docs/online.md). The LAN back-end uses this PC's
# sockets (Winsock on Windows).
if(WIN32)
    target_link_libraries(sbx_pc PRIVATE ws2_32)
endif()

# The EOS back-end (online_backend = "eos") needs the EOS SDK for C, which
# isn't in Git: its Include, Lib and Bin folders go in thirdparty/eos_sdk
# (or set SBX_EOS_SDK_DIR). Without it SBX builds without EOS.
set(SBX_EOS_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/eos_sdk"
    CACHE PATH "The EOS SDK (its Include, Lib and Bin folders)")
if(WIN32)
    set(SBX_EOS_LIB "${SBX_EOS_SDK_DIR}/Lib/EOSSDK-Win64-Shipping.lib")
    set(SBX_EOS_RUNTIME "${SBX_EOS_SDK_DIR}/Bin/EOSSDK-Win64-Shipping.dll")
else()
    set(SBX_EOS_LIB "${SBX_EOS_SDK_DIR}/Bin/libEOSSDK-Linux-Shipping.so")
    set(SBX_EOS_RUNTIME "${SBX_EOS_LIB}")
endif()
if(EXISTS "${SBX_EOS_SDK_DIR}/Include/eos_sdk.h" AND EXISTS "${SBX_EOS_LIB}")
    message(STATUS "SBX: EOS SDK found, the EOS back-end is built")
    target_include_directories(sbx_pc PRIVATE "${SBX_EOS_SDK_DIR}/Include")
    target_link_libraries(sbx_pc PRIVATE "${SBX_EOS_LIB}")
    target_compile_definitions(sbx_pc PRIVATE SBX_HAS_EOS=1)
    # Next to the exe (the release script packages the folder's .dll/.so).
    add_custom_command(TARGET sbx_pc POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${SBX_EOS_RUNTIME}" $<TARGET_FILE_DIR:sbx_pc>
        VERBATIM)
    if(UNIX AND NOT APPLE)
        set_property(TARGET sbx_pc APPEND PROPERTY BUILD_RPATH "$ORIGIN")
    endif()
else()
    message(STATUS "SBX: no EOS SDK in ${SBX_EOS_SDK_DIR}, building without EOS")
endif()

# The EOS credentials (eos/config.ini, git-ignored) go next to the exe too.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/eos/config.ini")
    add_custom_command(TARGET sbx_pc POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:sbx_pc>/eos
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/eos/config.ini" $<TARGET_FILE_DIR:sbx_pc>/eos/config.ini
        VERBATIM)
endif()

# Upstream FFmpeg from sbx_pc/thirdparty, built with ITC-Recomp's configs
# plus what custom music needs (cmake/ffmpeg.cmake), in both builds: our XMA
# decoding (src/audio/xma_*, src/hooks/xma.cpp; ITC's B2) uses its xma2
# decoder, in a library of its own so only our FFmpeg's headers reach it (the
# SDK has its own FFmpeg).
include(cmake/ffmpeg.cmake)
add_library(sbx_xma STATIC src/audio/xma_packets.cpp src/audio/xma_stream.cpp)
target_include_directories(sbx_xma PUBLIC src)
target_link_libraries(sbx_xma PRIVATE sbx_avcodec)
target_link_libraries(sbx_pc PRIVATE sbx_xma)
# Custom music (src/audio/music/, src/hooks/custom_music.cpp,
# docs/custom_music.md): music files read and resampled with our FFmpeg, in a
# library of its own for the same reason.
add_library(sbx_music STATIC
    src/audio/music/library.cpp
    src/audio/music/metadata.cpp
    src/audio/music/track.cpp)
target_include_directories(sbx_music PUBLIC src)
target_link_libraries(sbx_music PRIVATE sbx_avformat sbx_swresample)
target_link_libraries(sbx_pc PRIVATE sbx_music)

# The SDK's Xenos shader translator (to SPIR-V), built into our binary for
# the native renderer, as in ITC-Recomp.
set(SBX_SDK_GRAPHICS ${REXSDK_DIR}/src/graphics)
add_library(sbx_xenos_shaders STATIC
    ${SBX_SDK_GRAPHICS}/pipeline/shader/shader.cpp
    ${SBX_SDK_GRAPHICS}/pipeline/shader/translator.cpp
    ${SBX_SDK_GRAPHICS}/pipeline/shader/translator_disasm.cpp
    ${SBX_SDK_GRAPHICS}/pipeline/shader/spirv_builder.cpp
    ${SBX_SDK_GRAPHICS}/pipeline/shader/spirv.cpp
    ${SBX_SDK_GRAPHICS}/pipeline/shader/spirv_translator.cpp
    ${SBX_SDK_GRAPHICS}/pipeline/shader/spirv_translator_alu.cpp
    ${SBX_SDK_GRAPHICS}/pipeline/shader/spirv_translator_fetch.cpp
    ${SBX_SDK_GRAPHICS}/pipeline/shader/spirv_translator_memexport.cpp
    ${SBX_SDK_GRAPHICS}/pipeline/shader/spirv_translator_rb.cpp
    ${SBX_SDK_GRAPHICS}/format/ucode.cpp
    ${SBX_SDK_GRAPHICS}/util/draw.cpp
    ${SBX_SDK_GRAPHICS}/registers.cpp
    ${SBX_SDK_GRAPHICS}/register_file.cpp
)
target_include_directories(sbx_xenos_shaders PUBLIC ${REXSDK_DIR}/thirdparty/renderdoc)
set_target_properties(sbx_xenos_shaders PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
target_compile_options(sbx_xenos_shaders PRIVATE -Wno-unused-variable)
target_link_libraries(sbx_xenos_shaders PUBLIC
    rex::runtime xxHash::xxhash Vulkan::Headers glslang::SPIRV glslang
    MachineIndependent GenericCodeGen OSDependent OGLCompiler)

target_link_libraries(sbx_pc PRIVATE sbx_xenos_shaders)

# The movies played through our own FFmpeg (src/movies/; docs/menus.md,
# "The movie player"): the game's WMV files and loose MP4 movies such
# as the intro (src/hooks/intro_movie.cpp). The player is its own library, as
# ITC's itc_movies, so only it sees FFmpeg's headers. libswresample turns any
# movie's sound into our output's 48 kHz stereo.
add_library(sbx_movies STATIC src/movies/player.cpp)
target_include_directories(sbx_movies PUBLIC src)
target_link_libraries(sbx_movies PRIVATE sbx_avformat sbx_swresample)
target_link_libraries(sbx_pc PRIVATE sbx_movies)

# BC7 and DXT5 encoding for the vinyl sheet (bc7enc_rdo: MIT or public domain).
add_library(sbx_bc7enc STATIC thirdparty/bc7enc/bc7enc.cpp thirdparty/bc7enc/rgbcx.cpp)
target_include_directories(sbx_bc7enc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/bc7enc)
target_compile_options(sbx_bc7enc PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/w,-w>)
target_link_libraries(sbx_pc PRIVATE sbx_bc7enc)
target_compile_definitions(sbx_pc PRIVATE SBX_RENDERER=1)
# Vulkan (loaded at runtime): headers only, the SDK's third-party copy;
# xxHash header-only for src/base/hash.h.
target_include_directories(sbx_pc PRIVATE
    ${REXSDK_DIR}/thirdparty/vulkan-headers/include
    ${REXSDK_DIR}/thirdparty/xxHash)

# The overlay's ImGui back-ends (src/renderer/overlay.cpp and
# src/renderer/vulkan/overlay_vulkan.cpp): SDL3 and
# Vulkan, from the SDK's ImGui checkout. ImGui itself is the SDK's, in
# rexruntime (all its symbols exported); Vulkan is loaded at runtime, so
# the Vulkan back-end takes its functions from us (no prototypes).
set(SBX_IMGUI_BACKENDS
    ${REXSDK_DIR}/thirdparty/imgui/backends/imgui_impl_sdl3.cpp
    ${REXSDK_DIR}/thirdparty/imgui/backends/imgui_impl_vulkan.cpp)
target_sources(sbx_pc PRIVATE ${SBX_IMGUI_BACKENDS})
set_source_files_properties(${SBX_IMGUI_BACKENDS} PROPERTIES
    COMPILE_DEFINITIONS IMGUI_IMPL_VULKAN_NO_PROTOTYPES
    COMPILE_OPTIONS -w)
target_include_directories(sbx_pc PRIVATE ${REXSDK_DIR}/thirdparty/imgui/backends)

# The D3D12 back end (src/renderer/d3d12/, docs/renderer.md), on
# Windows: our SPIR-V as HLSL through SPIRV-Cross (its source in
# thirdparty/SPIRV-Cross), compiled at run time by DXC (thirdparty/dxc, the
# release from github.com/microsoft/DirectXShaderCompiler: dxcompiler.dll and
# dxil.dll go next to the exe). Without them the build is Vulkan only.
set(SBX_SPIRV_CROSS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/SPIRV-Cross"
    CACHE PATH "SPIRV-Cross's source (spirv_hlsl.cpp and the rest)")
set(SBX_DXC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/dxc"
    CACHE PATH "The DXC release (bin/x64/dxcompiler.dll and dxil.dll)")
if(WIN32 AND EXISTS "${SBX_SPIRV_CROSS_DIR}/spirv_hlsl.cpp"
        AND EXISTS "${SBX_DXC_DIR}/bin/x64/dxcompiler.dll")
    message(STATUS "SBX: SPIRV-Cross and DXC found, the D3D12 back end is built")
    add_library(sbx_spirv_cross STATIC
        ${SBX_SPIRV_CROSS_DIR}/spirv_cross.cpp
        ${SBX_SPIRV_CROSS_DIR}/spirv_parser.cpp
        ${SBX_SPIRV_CROSS_DIR}/spirv_cross_parsed_ir.cpp
        ${SBX_SPIRV_CROSS_DIR}/spirv_cfg.cpp
        ${SBX_SPIRV_CROSS_DIR}/spirv_glsl.cpp
        ${SBX_SPIRV_CROSS_DIR}/spirv_hlsl.cpp)
    target_include_directories(sbx_spirv_cross PUBLIC ${SBX_SPIRV_CROSS_DIR})
    target_compile_options(sbx_spirv_cross PRIVATE -w)
    set(SBX_IMGUI_DX12 ${REXSDK_DIR}/thirdparty/imgui/backends/imgui_impl_dx12.cpp)
    target_sources(sbx_pc PRIVATE
        src/renderer/d3d/shader_cross.cpp
        src/renderer/d3d12/dxc.cpp
        src/renderer/d3d12/gpu_d3d12.cpp
        src/renderer/d3d12/gpu_d3d12_commands.cpp
        src/renderer/d3d12/overlay_d3d12.cpp
        src/renderer/d3d12/presenter_d3d12.cpp
        ${SBX_IMGUI_DX12})
    set_source_files_properties(${SBX_IMGUI_DX12} PROPERTIES COMPILE_OPTIONS -w)
    target_link_libraries(sbx_pc PRIVATE sbx_spirv_cross d3d12 dxgi dxguid d3dcompiler)
    target_compile_definitions(sbx_pc PRIVATE SBX_HAS_D3D12=1)
    add_custom_command(TARGET sbx_pc POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${SBX_DXC_DIR}/bin/x64/dxcompiler.dll" "${SBX_DXC_DIR}/bin/x64/dxil.dll"
            $<TARGET_FILE_DIR:sbx_pc>
        VERBATIM)
else()
    message(STATUS "SBX: no SPIRV-Cross or DXC in thirdparty/, building without D3D12")
endif()

# DLSS and DLAA (src/renderer/upscaler_dlss.cpp) need NVIDIA's DLSS SDK
# (github.com/NVIDIA/DLSS), which isn't in Git: its include and lib folders go
# in thirdparty/dlss (or set SBX_DLSS_DIR). nvngx_dlss.dll
# (libnvidia-ngx-dlss.so.*) goes next to the exe; SBX_DLSS_DEV takes the SDK's
# development one (on-screen information, debug keys) instead. Without the SDK
# SBX builds without DLSS.
set(SBX_DLSS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/dlss"
    CACHE PATH "The DLSS SDK (its include and lib folders)")
option(SBX_DLSS_DEV "Use the DLSS SDK's development runtime" OFF)
if(SBX_DLSS_DEV)
    set(SBX_DLSS_FLAVOR dev)
else()
    set(SBX_DLSS_FLAVOR rel)
endif()
if(WIN32)
    set(SBX_DLSS_LIB_DIR "${SBX_DLSS_DIR}/lib/Windows_x86_64/x64")
    set(SBX_DLSS_LIB "${SBX_DLSS_LIB_DIR}/nvsdk_ngx_d.lib")
    set(SBX_DLSS_RUNTIME "${SBX_DLSS_DIR}/lib/Windows_x86_64/${SBX_DLSS_FLAVOR}/nvngx_dlss.dll")
else()
    set(SBX_DLSS_LIB "${SBX_DLSS_DIR}/lib/Linux_x86_64/libnvsdk_ngx.a")
    file(GLOB SBX_DLSS_RUNTIME
        "${SBX_DLSS_DIR}/lib/Linux_x86_64/${SBX_DLSS_FLAVOR}/libnvidia-ngx-dlss.so.*")
endif()
if(EXISTS "${SBX_DLSS_DIR}/include/nvsdk_ngx.h" AND EXISTS "${SBX_DLSS_LIB}"
        AND SBX_DLSS_RUNTIME AND EXISTS "${SBX_DLSS_RUNTIME}")
    message(STATUS "SBX: DLSS SDK found, DLSS is built (${SBX_DLSS_FLAVOR} runtime)")
    target_sources(sbx_pc PRIVATE src/renderer/upscaler_dlss.cpp)
    target_include_directories(sbx_pc PRIVATE "${SBX_DLSS_DIR}/include")
    if(WIN32)
        # The dynamic-CRT library; its debug one for Debug builds.
        target_link_libraries(sbx_pc PRIVATE
            "${SBX_DLSS_LIB_DIR}/nvsdk_ngx_d$<$<CONFIG:Debug>:_dbg>.lib")
    else()
        target_link_libraries(sbx_pc PRIVATE "${SBX_DLSS_LIB}" ${CMAKE_DL_LIBS})
    endif()
    target_compile_definitions(sbx_pc PRIVATE SBX_HAS_DLSS=1)
    add_custom_command(TARGET sbx_pc POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${SBX_DLSS_RUNTIME}" $<TARGET_FILE_DIR:sbx_pc>
        VERBATIM)
else()
    message(STATUS "SBX: no DLSS SDK in ${SBX_DLSS_DIR}, building without DLSS")
endif()

# FSR (src/renderer/upscaler_fsr.cpp) and XeSS
# (src/renderer/upscaler_xess.cpp), Windows only: their headers and DLLs go in
# thirdparty/fsr and thirdparty/xess (see the READMEs there; not in Git). The
# DLLs are loaded when first asked for, so nothing is linked; they're copied
# next to the exe.
set(SBX_FSR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/fsr"
    CACHE PATH "The FSR SDK's headers and signed DLLs")
set(SBX_XESS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/xess"
    CACHE PATH "The XeSS SDK's headers and libxess.dll")
if(WIN32 AND EXISTS "${SBX_FSR_DIR}/api/include/ffx_api.h"
        AND EXISTS "${SBX_FSR_DIR}/upscalers/include/ffx_upscale.h"
        AND EXISTS "${SBX_FSR_DIR}/bin/amd_fidelityfx_loader_vk.dll")
    message(STATUS "SBX: FSR SDK found, FSR is built")
    target_sources(sbx_pc PRIVATE src/renderer/upscaler_fsr.cpp src/renderer/upscaler_fsr_dx12.cpp)
    target_include_directories(sbx_pc PRIVATE
        "${SBX_FSR_DIR}/api/include" "${SBX_FSR_DIR}/upscalers/include")
    target_compile_definitions(sbx_pc PRIVATE SBX_HAS_FSR=1)
    file(GLOB SBX_FSR_RUNTIME "${SBX_FSR_DIR}/bin/*.dll")
    add_custom_command(TARGET sbx_pc POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SBX_FSR_RUNTIME} $<TARGET_FILE_DIR:sbx_pc>
        VERBATIM)
else()
    message(STATUS "SBX: no FSR SDK in ${SBX_FSR_DIR} (or not Windows), building without FSR")
endif()
if(WIN32 AND EXISTS "${SBX_XESS_DIR}/include/xess/xess.h"
        AND EXISTS "${SBX_XESS_DIR}/bin/libxess.dll")
    message(STATUS "SBX: XeSS SDK found, XeSS is built")
    target_sources(sbx_pc PRIVATE src/renderer/upscaler_xess.cpp)
    target_include_directories(sbx_pc PRIVATE "${SBX_XESS_DIR}/include")
    target_compile_definitions(sbx_pc PRIVATE SBX_HAS_XESS=1)
    add_custom_command(TARGET sbx_pc POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${SBX_XESS_DIR}/bin/libxess.dll" $<TARGET_FILE_DIR:sbx_pc>
        VERBATIM)
else()
    message(STATUS "SBX: no XeSS SDK in ${SBX_XESS_DIR} (or not Windows), building without XeSS")
endif()

# SDL (SDL3.dll, shared with rexruntime): the SDK's headers, for our audio
# output (src/audio/) and the native renderer.
target_include_directories(sbx_pc PRIVATE ${REXSDK_DIR}/thirdparty/sdl3/include)

# rex::runtime doesn't propagate imgui's include path, which rex_app.cpp and
# the app header need. Headers only: the symbols already live in rexruntime.
target_include_directories(sbx_pc PRIVATE
    $<TARGET_PROPERTY:imgui::imgui,INTERFACE_INCLUDE_DIRECTORIES>)

# A precompiled header of the standard headers nearly every source includes
# (src/precompiled.h): their parse is about a third of each source's
# compile. Standard headers only, so a source sees nothing it didn't include
# (check.py builds without it). Not for the ImGui back ends (their own
# definitions and options).
option(SBX_PCH "Precompile the standard headers most sources include (src/precompiled.h)" ON)
if(SBX_PCH)
    target_precompile_headers(sbx_pc PRIVATE
        "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/src/precompiled.h>")
    set_source_files_properties(${SBX_IMGUI_BACKENDS} ${SBX_IMGUI_DX12} PROPERTIES
        SKIP_PRECOMPILE_HEADERS ON)
endif()

include(cmake/launcher.cmake)

# The image map's file format (launcher/image_map.cpp and its hash), which the
# engine reads for --sbx_image_map (src/system/image_map.cpp).
target_link_libraries(sbx_pc PRIVATE sbx_install)

# The table schema (data/TABLES.xml: addresses and layouts, no game data) goes
# beside the engine, as in the game folder (src/system/tables.cpp).
add_custom_command(TARGET sbx_pc POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/data/TABLES.xml" $<TARGET_FILE_DIR:sbx_pc>)
