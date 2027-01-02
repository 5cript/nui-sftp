include(GoogleTest)
find_package(GTest CONFIG REQUIRED)
foreach (PACKAGE fmt nlohmann_json)
    if (NOT TARGET ${PACKAGE}::${PACKAGE})
        find_package(${PACKAGE} REQUIRED)
    endif()
endforeach()

set(WEBPAGE_APP_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../..")
include("${WEBPAGE_APP_ROOT}/webpage/frontend/source/frontend/app_demo/simulation.cmake")

add_executable(nui-sftp-webpage-simulation-test main.cpp ${WEBPAGE_SIMULATION_SOURCES})
set_common_options(nui-sftp-webpage-simulation-test)
target_compile_features(nui-sftp-webpage-simulation-test PRIVATE cxx_std_23)
target_include_directories(nui-sftp-webpage-simulation-test
    PRIVATE
        "${WEBPAGE_APP_ROOT}/webpage/frontend/include"
        ${WEBPAGE_SIMULATION_INCLUDES}
)
target_link_libraries(nui-sftp-webpage-simulation-test
    PRIVATE
        nui-base64
        boost_describe
        boost_mp11
        boost_preprocessor
        nlohmann_json::nlohmann_json
        fmt::fmt
        GTest::gmock
        GTest::gtest
)
set_target_properties(nui-sftp-webpage-simulation-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test")
gtest_discover_tests(nui-sftp-webpage-simulation-test)
