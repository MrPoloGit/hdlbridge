add_executable(test_common
    main.cpp
    test_arena.cpp
    test_intern.cpp
    test_diagnostics.cpp
    test_source_manager.cpp
    test_write_atomic.cpp
    test_portability.cpp
)
target_include_directories(test_common PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(test_common PRIVATE hb_common hb_testing hb_warnings hb_sanitizers)
add_test(NAME common COMMAND test_common)
