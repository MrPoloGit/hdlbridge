add_library(hb_driver STATIC
    args.cpp
    control_file.cpp
    options_catalog.cpp
)
target_include_directories(hb_driver PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(hb_driver PUBLIC hb_common hb_warnings hb_sanitizers)

add_executable(hdlbridge main.cpp convert_verilog.cpp reports.cpp)
if(MSVC)
    target_sources(hdlbridge PRIVATE hdlbridge.manifest)
endif()
target_link_libraries(hdlbridge PRIVATE hb_driver hb_vhdl hb_verilog hb_ir hb_emit hb_common
                                         hb_warnings hb_sanitizers)
