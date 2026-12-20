add_library(hb_ir STATIC
    split_clocked.cpp
    to_verilog.cpp
    upgrade.cpp
    verilog_casts.cpp
    verilog_expr.cpp
    verilog_jumps.cpp
    verilog_ports.cpp
    verilog_records.cpp
    verilog_strings.cpp
)
target_include_directories(hb_ir PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(hb_ir PUBLIC hb_common hb_warnings hb_sanitizers)
