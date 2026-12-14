add_library(hb_ir STATIC
    split_clocked.cpp
)
target_include_directories(hb_ir PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(hb_ir PUBLIC hb_common hb_warnings hb_sanitizers)
