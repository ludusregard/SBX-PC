# The third-party libraries SBX PC builds with, from sbx_pc/thirdparty/ (git
# submodules at the versions the ReXGlue SDK used; tools/derex/cut.py's
# THIRDPARTY list):
# - SDL3 (thirdparty/SDL): window, events, the audio device, message boxes.
#   Static, so there is no SDL3.dll to ship.
# - Dear ImGui (thirdparty/imgui): the F4 overlay and the launcher, with its
#   SDL3, Vulkan and DX12 back ends (the engine's CMakeLists.txt adds those).
# - Vulkan-Headers (thirdparty/Vulkan-Headers): headers only, Vulkan is
#   loaded at run time.
# - xxHash (thirdparty/xxHash) and simde (thirdparty/simde): headers only.

set(SBX_THIRDPARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty")

foreach(dir SDL imgui Vulkan-Headers xxHash simde)
    if(NOT EXISTS "${SBX_THIRDPARTY_DIR}/${dir}")
        message(FATAL_ERROR "thirdparty/${dir} is missing: git submodule update --init --recursive")
    endif()
endforeach()

# SDL3, static.
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory("${SBX_THIRDPARTY_DIR}/SDL" sdl3 EXCLUDE_FROM_ALL)

# Dear ImGui's core (the back ends are added by the targets that use them).
set(SBX_IMGUI_DIR "${SBX_THIRDPARTY_DIR}/imgui")
add_library(sbx_imgui STATIC
    ${SBX_IMGUI_DIR}/imgui.cpp
    ${SBX_IMGUI_DIR}/imgui_draw.cpp
    ${SBX_IMGUI_DIR}/imgui_tables.cpp
    ${SBX_IMGUI_DIR}/imgui_widgets.cpp
    ${SBX_IMGUI_DIR}/imgui_demo.cpp)
target_include_directories(sbx_imgui PUBLIC ${SBX_IMGUI_DIR})
target_compile_options(sbx_imgui PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/w,-w>)
target_link_libraries(sbx_imgui PUBLIC SDL3::SDL3-static)
if(NOT TARGET SDL3::SDL3)
    add_library(SDL3::SDL3 ALIAS SDL3-static)
endif()

add_library(sbx_vulkan_headers INTERFACE)
target_include_directories(sbx_vulkan_headers INTERFACE "${SBX_THIRDPARTY_DIR}/Vulkan-Headers/include")
target_compile_definitions(sbx_vulkan_headers INTERFACE VK_NO_PROTOTYPES VK_ENABLE_BETA_EXTENSIONS)

add_library(sbx_xxhash INTERFACE)
target_include_directories(sbx_xxhash INTERFACE "${SBX_THIRDPARTY_DIR}/xxHash")
target_compile_definitions(sbx_xxhash INTERFACE XXH_INLINE_ALL)

add_library(sbx_simde INTERFACE)
target_include_directories(sbx_simde INTERFACE "${SBX_THIRDPARTY_DIR}/simde")
