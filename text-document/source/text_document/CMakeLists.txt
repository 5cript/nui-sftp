add_library(
    text-document
    STATIC
        escape_codec.cpp
        line_endings.cpp
)

target_include_directories(text-document PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../../include")
target_link_libraries(text-document PRIVATE core-target)
