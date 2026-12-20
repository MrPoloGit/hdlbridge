add_library(hb_emit STATIC
    sv_emitter.cpp
    sv_expr.cpp
    sv_stmt.cpp
    vhdl_93.cpp
    vhdl_emitter.cpp
    vhdl_expr.cpp
    vhdl_layout.cpp
    vhdl_names.cpp
    vhdl_region.cpp
    vhdl_stmt.cpp
)
target_include_directories(hb_emit PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(hb_emit PUBLIC hb_ir hb_common hb_warnings hb_sanitizers)
