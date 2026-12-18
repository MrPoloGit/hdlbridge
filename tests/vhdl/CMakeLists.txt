add_executable(test_vhdl
    main.cpp
    test_lexer.cpp
    test_parser.cpp
    test_lower.cpp
)
target_include_directories(test_vhdl PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(test_vhdl PRIVATE hb_vhdl hb_ir hb_common hb_testing hb_warnings hb_sanitizers)
add_test(NAME vhdl COMMAND test_vhdl)
# A parser infinite-loop regression should fail loudly, not hang CI.
set_tests_properties(vhdl PROPERTIES TIMEOUT 120)

# libFuzzer ships in Clang's compiler-rt, not GCC's; this target is opt-in
# (not added to ctest) and built only when it can be.
if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_executable(fuzz_vhdl_parser fuzz_parser.cpp)
    target_include_directories(fuzz_vhdl_parser PRIVATE ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(fuzz_vhdl_parser PRIVATE hb_vhdl hb_emit hb_ir hb_common)
    target_compile_options(fuzz_vhdl_parser PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_options(fuzz_vhdl_parser PRIVATE -fsanitize=fuzzer,address,undefined)
    set_target_properties(fuzz_vhdl_parser PROPERTIES EXCLUDE_FROM_ALL TRUE)
endif()
