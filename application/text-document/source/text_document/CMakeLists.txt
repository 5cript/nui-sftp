add_library(
    text-document
    STATIC
        byte_order_mark.cpp
        byte_search.cpp
        detect.cpp
        escape_codec.cpp
        hex_rows.cpp
        hex_view.cpp
        language_match.cpp
        line_endings.cpp
        open_documents.cpp
        raw_text_lines.cpp
        raw_text_markers.cpp
        terminator_table.cpp
        unsaved_sequence.cpp
)

target_include_directories(text-document PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../../include")
target_link_libraries(text-document PRIVATE core-target)
target_link_libraries(text-document PUBLIC ids nlohmann_json::nlohmann_json)
if (EMSCRIPTEN)
    # The ids convert to Nui values in the frontend.
    target_link_libraries(text-document PUBLIC nui-frontend)
endif()
