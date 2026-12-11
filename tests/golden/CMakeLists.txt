find_package(Python3 COMPONENTS Interpreter REQUIRED)

add_test(
    NAME golden
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/run_golden.py $<TARGET_FILE:hdlbridge>
)
