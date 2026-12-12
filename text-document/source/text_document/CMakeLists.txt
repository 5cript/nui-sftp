add_library(
    text-document
    STATIC
        byte_search.cpp
        detect.cpp
        escape_codec.cpp
        hex_rows.cpp
        line_endings.cpp
        open_documents.cpp
        terminator_table.cpp
)

target_include_directories(text-document PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../../include")
target_link_libraries(text-document PRIVATE core-target)
target_link_libraries(text-document PUBLIC ids)
