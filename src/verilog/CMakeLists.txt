add_library(hb_verilog STATIC
    amount.cpp
    infer.cpp
    lexer.cpp
    lower_const.cpp
    lower_drivers.cpp
    lower_expr.cpp
    lower_generate.cpp
    lower_initial.cpp
    lower_instance.cpp
    lower_loop.cpp
    lower_module.cpp
    lower_process.cpp
    lower_routine.cpp
    lower_select.cpp
    lower_stmt.cpp
    parse_expr.cpp
    parse_sv.cpp
    parse_generate.cpp
    parse_stmt.cpp
    parser.cpp
    preprocessor.cpp
    desugar.cpp
    desugar_types.cpp
    desugar_expr.cpp
    process_analysis.cpp
)
target_include_directories(hb_verilog PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(hb_verilog PUBLIC hb_common hb_ir hb_warnings hb_sanitizers)
