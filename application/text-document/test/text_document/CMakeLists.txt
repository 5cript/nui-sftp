include(GoogleTest)

add_executable(
    nui-sftp-text-document-test
    main.cpp
)

target_link_libraries(
    nui-sftp-text-document-test
    PUBLIC
        text-document
        core-target
        GTest::gtest
        GTest::gtest_main
)

set_target_properties(nui-sftp-text-document-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test")

gtest_discover_tests(nui-sftp-text-document-test)

# If msys2, copy dynamic libraries to executable directory, visual studio does this automatically.
# And there is no need on linux.
if (DEFINED ENV{MSYSTEM})
    add_custom_command(TARGET nui-sftp-text-document-test POST_BUILD
        COMMAND bash -c "ldd $<TARGET_FILE:nui-sftp-text-document-test>" | "grep" "clang" | awk "NF == 4 { system(\"${CMAKE_COMMAND} -E copy \" \$3 \" $<TARGET_FILE_DIR:nui-sftp-text-document-test>\") }"
        VERBATIM
    )
endif()
