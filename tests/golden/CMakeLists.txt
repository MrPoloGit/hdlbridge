find_package(Python3 COMPONENTS Interpreter REQUIRED)

add_test(
    NAME golden
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/run_golden.py $<TARGET_FILE:hdlbridge>
)
add_test(
    NAME windows_text
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/run_windows_text.py
            $<TARGET_FILE:hdlbridge>
)
# 'golden' writes its outputs beside the sources, which 'windows_text' copies: one at a time.
set_tests_properties(golden windows_text PROPERTIES RESOURCE_LOCK golden_cases)
