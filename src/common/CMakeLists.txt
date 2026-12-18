add_library(hb_common STATIC
    arena.cpp
    intern.cpp
    diagnostics.cpp
    source_manager.cpp
    platform/write_atomic.cpp
)
configure_file(version.hpp.in ${PROJECT_BINARY_DIR}/generated/common/version.hpp @ONLY)
target_include_directories(hb_common PUBLIC ${PROJECT_SOURCE_DIR}/src
                                            ${PROJECT_BINARY_DIR}/generated)
target_link_libraries(hb_common PUBLIC hb_warnings hb_sanitizers)
