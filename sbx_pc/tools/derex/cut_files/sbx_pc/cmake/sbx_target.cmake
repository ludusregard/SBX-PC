# The engine's compile settings, which rexglue_setup_target gave it before the
# cut: its include folders, the x86-64 instruction sets the native code's
# vector and float code is written for, and the platform defines.
macro(sbx_setup_target target_name)
    target_include_directories(${target_name} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${target_name} PRIVATE -mssse3 -msse4.1 -fno-strict-aliasing)
    endif()
    if(WIN32)
        target_compile_definitions(${target_name} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
endmacro()
