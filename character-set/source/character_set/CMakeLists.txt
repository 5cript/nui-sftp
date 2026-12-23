find_package(Python3 3.9 COMPONENTS Interpreter REQUIRED)

set(NUI_SFTP_LEGACY_TABLES "${CMAKE_BINARY_DIR}/generated/character_set/legacy_tables.cpp")

add_custom_command(
    OUTPUT "${NUI_SFTP_LEGACY_TABLES}"
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/scripts/generate_character_set_tables.py"
        --out "${NUI_SFTP_LEGACY_TABLES}"
    DEPENDS "${CMAKE_SOURCE_DIR}/scripts/generate_character_set_tables.py"
    COMMENT "Generating the tables of the legacy character sets"
    VERBATIM
)

add_library(
    character-set
    STATIC
        converter.cpp
        "${NUI_SFTP_LEGACY_TABLES}"
)

target_include_directories(
    character-set
    PUBLIC
        "${CMAKE_CURRENT_LIST_DIR}/../../include"
    PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}"
)
target_link_libraries(character-set PUBLIC shared-data PRIVATE core-target paths)
