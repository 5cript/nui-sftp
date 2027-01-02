add_library(
    utility
    STATIC
        command_template.cpp
        echo_suppressor.cpp
        fuzzy_search.cpp
        output_acknowledger.cpp
        output_credit.cpp
        shell_integration.cpp
        typed_line_buffer.cpp
        temporary_directory.cpp
        utf8.cpp
        user_directories.cpp
)

target_include_directories(utility PUBLIC ${CMAKE_SOURCE_DIR}/application/utility/include)

if(EMSCRIPTEN)
    # This allows for better exception handling in frontend parts.
    target_link_libraries(utility PUBLIC nui-frontend)
else()
    target_sources(
        utility
        PRIVATE
        node/node.cpp
        checked_symlink_status.cpp
        error_message.cpp
        extended_length_path.cpp
        flush_to_disk.cpp
        hard_link.cpp
        permissions.cpp
        rename.cpp
        shared_input_file_stream.cpp
        link_safe_remove.cpp
        link_copy.cpp
        no_follow_tree_walk.cpp
        download_mark.cpp
        resources.cpp
    )

    find_package(Boost CONFIG 1.89.0 REQUIRED COMPONENTS process)
    find_package(fmt CONFIG REQUIRED)

    find_program(NODE node)
    find_program(NPM npm)
    find_program(CMD cmd)

    target_link_libraries(utility PUBLIC nui-backend Boost::process)
endif()

target_compile_definitions(utility PRIVATE -DNODE_EXECUTABLE="${NODE}" -DNPM_EXECUTABLE="${NPM}")
target_compile_definitions(utility PRIVATE -DCMD_EXECUTABLE="${CMD}" -DMSYS2_BASH="${MSYS2_BASH}")

target_link_libraries(utility PUBLIC
    core-target
    paths
    nlohmann_json::nlohmann_json
    gimo::gimo
    fmt::fmt
    rapidfuzz::rapidfuzz
    events
    constants
)