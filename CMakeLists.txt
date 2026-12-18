cmake_minimum_required(VERSION 3.19)
# Apple's library has std::format from 13.3 on. Has to be set ahead of project().
set(CMAKE_OSX_DEPLOYMENT_TARGET 13.3 CACHE STRING "Oldest macOS the binary runs on")
project(hdlbridge VERSION 0.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()

option(HB_ENABLE_WARNINGS "Enable the project warning set" ON)
option(HB_WARNINGS_AS_ERRORS "Treat warnings as errors (CI only)" OFF)
option(HB_ENABLE_ASAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(HB_STATIC_RUNTIME "Link the runtime statically, for binaries that are handed out" OFF)

if(HB_STATIC_RUNTIME)
    if(MSVC)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    elseif(NOT APPLE) # macOS has no static system libraries, and its C++ one is always there
        add_link_options(-static)
    endif()
endif()
if(MSVC)
    add_compile_options(/utf-8 /bigobj /Zc:preprocessor)
endif()
# Windows gives a thread 1 MiB, Linux 8: the parsers recurse, so deep sources need the same.
if(WIN32)
    if(MSVC)
        add_link_options(/STACK:8388608)
    else()
        add_link_options(-Wl,--stack,8388608)
    endif()
endif()

add_library(hb_warnings INTERFACE)
if(HB_ENABLE_WARNINGS)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(hb_warnings INTERFACE
            -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
            -Wold-style-cast -Wnon-virtual-dtor -Woverloaded-virtual
            -Wnull-dereference -Wformat=2 -Wundef -Wcast-qual -Wimplicit-fallthrough
        )
        if(HB_WARNINGS_AS_ERRORS)
            target_compile_options(hb_warnings INTERFACE -Werror)
        endif()
    elseif(MSVC)
        target_compile_options(hb_warnings INTERFACE /W4 /permissive-)
        if(HB_WARNINGS_AS_ERRORS)
            target_compile_options(hb_warnings INTERFACE /WX)
        endif()
    endif()
endif()

add_library(hb_sanitizers INTERFACE)
if(HB_ENABLE_ASAN)
    if(MSVC)
        target_compile_options(hb_sanitizers INTERFACE /fsanitize=address)
    else()
        target_compile_options(hb_sanitizers INTERFACE -fsanitize=address,undefined
                               -fno-omit-frame-pointer)
        target_link_options(hb_sanitizers INTERFACE -fsanitize=address,undefined)
    endif()
endif()

enable_testing()

add_subdirectory(src)
add_subdirectory(tests)

# `cmake --install` and `cpack`: the binary with the license, as a .zip on Windows.
include(GNUInstallDirs)
install(TARGETS hdlbridge RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES LICENSE README.md DESTINATION ${CMAKE_INSTALL_DOCDIR})

string(TOLOWER "${CMAKE_SYSTEM_NAME}" hb_system)
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" hb_processor)
if(APPLE)
    set(hb_system macos)
endif()
if(hb_processor STREQUAL "amd64")
    set(hb_processor x86_64)
endif()
if(WIN32)
    set(CPACK_GENERATOR ZIP)
else()
    set(CPACK_GENERATOR TGZ)
endif()
set(CPACK_PACKAGE_FILE_NAME "hdlbridge-v${PROJECT_VERSION}-${hb_system}-${hb_processor}")
include(CPack)
