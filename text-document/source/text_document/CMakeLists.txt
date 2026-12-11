add_library(
    text-document
    STATIC
        detect.cpp
        escape_codec.cpp
        line_endings.cpp
        terminator_table.cpp
)

target_include_directories(text-document PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../../include")
target_link_libraries(text-document PRIVATE core-target)
