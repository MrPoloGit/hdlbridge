add_library(hb_testing STATIC support/testing.cpp)
target_include_directories(hb_testing PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/support)
target_link_libraries(hb_testing PUBLIC hb_warnings hb_sanitizers)
target_compile_definitions(hb_testing PRIVATE
    HB_VHDL_SNIPPETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/snippets/vhdl")

add_subdirectory(common)
add_subdirectory(vhdl)
add_subdirectory(verilog)
add_subdirectory(emit)
add_subdirectory(driver)
add_subdirectory(golden)
