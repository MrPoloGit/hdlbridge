add_library(hb_vhdl STATIC
    token.cpp
    lexer.cpp
    parser.cpp
    const_eval.cpp
    lower.cpp
)
target_include_directories(hb_vhdl PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(hb_vhdl PUBLIC hb_common hb_ir hb_warnings hb_sanitizers)
