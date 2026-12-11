cmake_minimum_required(VERSION 3.19)
project(hdlbridge LANGUAGES CXX)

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
    target_compile_options(hb_sanitizers INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(hb_sanitizers INTERFACE -fsanitize=address,undefined)
endif()

enable_testing()

add_subdirectory(src)
add_subdirectory(tests)
