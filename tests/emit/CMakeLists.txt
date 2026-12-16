add_executable(test_emit
    main.cpp
    test_sv_emitter.cpp
    test_verilog_emitter.cpp
)
target_include_directories(test_emit PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(test_emit PRIVATE hb_emit hb_vhdl hb_ir hb_common hb_testing hb_warnings
                                         hb_sanitizers)
add_test(NAME emit COMMAND test_emit)
