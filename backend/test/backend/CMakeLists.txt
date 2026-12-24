include(GoogleTest)

add_executable(
    nui-sftp-backend-test
    main.cpp
)

if (NOT TARGET GTest::gtest)
    find_package(GTest CONFIG REQUIRED)
endif()

target_link_libraries(
    nui-sftp-backend-test
    PUBLIC
        secure-shell
        utility
        backend
        remote-io-test-doubles
        nui-sftp-ftp-test-support
        GTest::gtest
        GTest::gmock_main
        GTest::gtest_main
)

if (WIN32)
    target_link_libraries(nui-sftp-backend-test PUBLIC ws2_32)
else()
    target_link_libraries(nui-sftp-backend-test PUBLIC docker-control)
endif()

# For sftp_server.mjs bundled
add_dependencies(nui-sftp-backend-test nui-sftp-ssh-test)

# For version.hpp.
target_include_directories(nui-sftp-backend-test PRIVATE "${CMAKE_BINARY_DIR}/include")

# The shell integration tests build their zsh/fish image from here.
target_compile_definitions(nui-sftp-backend-test PRIVATE NUI_SFTP_TEST_DOCKER_DIRECTORY="${CMAKE_CURRENT_SOURCE_DIR}/docker")

set_target_properties(nui-sftp-backend-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test")

# The docker shell suites prepare their images per process and start a container per test, so they run one at a
# time; everything else runs in parallel (ctest -j).
gtest_discover_tests(nui-sftp-backend-test TEST_FILTER "-Shells/*:Bash/*")
gtest_discover_tests(nui-sftp-backend-test TEST_FILTER "Shells/*:Bash/*" PROPERTIES RESOURCE_LOCK docker)

# If msys2, copy dynamic libraries to executable directory, visual studio does this automatically.
# And there is no need on linux.
if (DEFINED ENV{MSYSTEM})
    add_custom_command(TARGET nui-sftp-backend-test POST_BUILD
        COMMAND bash -c "ldd $<TARGET_FILE:nui-sftp-backend-test>" | "grep" "clang" | awk "NF == 4 { system(\"${CMAKE_COMMAND} -E copy \" \$3 \" $<TARGET_FILE_DIR:nui-sftp-backend-test>\") }"
        VERBATIM
    )
endif()