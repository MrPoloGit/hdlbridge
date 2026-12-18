add_executable(test_verilog
    main.cpp
    test_preprocessor.cpp
    test_lower.cpp
    test_vhdl_emitter.cpp
    test_systemverilog.cpp
)
target_include_directories(test_verilog PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(test_verilog PRIVATE hb_verilog hb_emit hb_ir hb_common hb_testing
                                           hb_warnings hb_sanitizers)
add_test(NAME verilog COMMAND test_verilog)
set_tests_properties(verilog PROPERTIES TIMEOUT 120)

# libFuzzer ships in Clang's compiler-rt, not GCC's; this target is opt-in.
if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_executable(fuzz_verilog_converter fuzz_converter.cpp)
    target_include_directories(fuzz_verilog_converter PRIVATE ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(fuzz_verilog_converter PRIVATE hb_verilog hb_emit hb_ir hb_common)
    target_compile_options(fuzz_verilog_converter PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_options(fuzz_verilog_converter PRIVATE -fsanitize=fuzzer,address,undefined)
    set_target_properties(fuzz_verilog_converter PROPERTIES EXCLUDE_FROM_ALL TRUE)
    add_executable(fuzz_systemverilog fuzz_systemverilog.cpp)
    target_include_directories(fuzz_systemverilog PRIVATE ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(fuzz_systemverilog PRIVATE hb_verilog hb_emit hb_ir hb_common)
    target_compile_options(fuzz_systemverilog PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_options(fuzz_systemverilog PRIVATE -fsanitize=fuzzer,address,undefined)
    set_target_properties(fuzz_systemverilog PROPERTIES EXCLUDE_FROM_ALL TRUE)
endif()
