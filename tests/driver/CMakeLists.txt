add_executable(test_driver
    main.cpp
    test_args.cpp
    test_control_file.cpp
    test_convert_verilog.cpp
    test_options_catalog.cpp
    ${PROJECT_SOURCE_DIR}/src/driver/convert_verilog.cpp
)
target_include_directories(test_driver PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(test_driver PRIVATE hb_driver hb_verilog hb_emit hb_ir hb_common hb_testing
                                          hb_warnings hb_sanitizers)
add_test(NAME driver COMMAND test_driver)
