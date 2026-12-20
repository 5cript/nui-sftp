include(GoogleTest)

find_package(Boost CONFIG REQUIRED)

add_executable(
    nui-sftp-proxy-test
    main.cpp
    support/fake_proxy.cpp
)

target_include_directories(nui-sftp-proxy-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

target_link_libraries(
    nui-sftp-proxy-test
    PUBLIC
        proxy
        Boost::headers
        GTest::gtest
        GTest::gtest_main
)

set_target_properties(nui-sftp-proxy-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test")

gtest_discover_tests(nui-sftp-proxy-test)

# If msys2, copy dynamic libraries to executable directory, visual studio does this automatically.
# And there is no need on linux.
if (DEFINED ENV{MSYSTEM})
    add_custom_command(TARGET nui-sftp-proxy-test POST_BUILD
        COMMAND bash -c "ldd $<TARGET_FILE:nui-sftp-proxy-test>" | "grep" "clang" | awk "NF == 4 { system(\"${CMAKE_COMMAND} -E copy \" \$3 \" $<TARGET_FILE_DIR:nui-sftp-proxy-test>\") }"
        VERBATIM
    )
endif()
