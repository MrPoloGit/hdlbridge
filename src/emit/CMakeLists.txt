add_library(hb_emit STATIC
    sv_emitter.cpp
)
target_include_directories(hb_emit PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(hb_emit PUBLIC hb_ir hb_common hb_warnings hb_sanitizers)
