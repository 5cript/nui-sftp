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
        proxy-test-support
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

gtest_discover_tests(nui-sftp-backend-test TEST_FILTER "-Shells/*:Bash/*")

# The shell suites start a container per test. The tests of one container shell run one at a time, which limits the
# containers of a parallel run to one per entry here. An entry is what the parameter names of its tests start with. The
# label lets CI run these suites on their own.
if (NOT WIN32)
    set(containerShells Bash32 Bash44 Bash50 Bash51 Bash52 Bash53 AlpineZsh AlpineFish)
    foreach(shell IN LISTS containerShells)
        gtest_discover_tests(
            nui-sftp-backend-test
            TEST_FILTER "Shells/*/${shell}*:Bash/*/${shell}*"
            PROPERTIES
                LABELS shells
                ENVIRONMENT NUI_SFTP_SHELL_IMAGES_PREPARED=1
                FIXTURES_REQUIRED ShellImages
                RESOURCE_LOCK "shell-${shell}"
        )
    endforeach()

    # The shells of the host, and any container shell without an entry above, which prepares the images itself.
    list(TRANSFORM containerShells PREPEND "*/" OUTPUT_VARIABLE listedShells)
    list(TRANSFORM listedShells APPEND "*")
    list(JOIN listedShells ":" listedShells)
    gtest_discover_tests(
        nui-sftp-backend-test
        TEST_FILTER "Shells/*:Bash/*:-${listedShells}"
        PROPERTIES LABELS shells RESOURCE_LOCK shell-other
    )

    add_executable(nui-sftp-shell-images shell_images_tool.cpp)
    target_link_libraries(nui-sftp-shell-images PRIVATE docker-control)
    target_compile_definitions(nui-sftp-shell-images PRIVATE NUI_SFTP_TEST_DOCKER_DIRECTORY="${CMAKE_CURRENT_SOURCE_DIR}/docker")
    set_target_properties(nui-sftp-shell-images PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test")
    add_test(NAME ShellImagesPrepare COMMAND nui-sftp-shell-images)
    set_tests_properties(ShellImagesPrepare PROPERTIES FIXTURES_SETUP ShellImages LABELS shells TIMEOUT 900)
endif()

# If msys2, copy dynamic libraries to executable directory, visual studio does this automatically.
# And there is no need on linux.
if (DEFINED ENV{MSYSTEM})
    add_custom_command(TARGET nui-sftp-backend-test POST_BUILD
        COMMAND bash -c "ldd $<TARGET_FILE:nui-sftp-backend-test>" | "grep" "clang" | awk "NF == 4 { system(\"${CMAKE_COMMAND} -E copy \" \$3 \" $<TARGET_FILE_DIR:nui-sftp-backend-test>\") }"
        VERBATIM
    )
endif()