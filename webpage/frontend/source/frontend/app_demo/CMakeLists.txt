# The frontend of the app on the page and the backend that is simulated for it. Uses the types the app exchanges with its
# backend, so a change of them shows up here.
target_sources(${PROJECT_NAME}
    PRIVATE
        app_bridge.cpp
        tour.cpp
        tour_player.cpp
        ../sections/walkthrough.cpp
)

set(WEBPAGE_APP_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../../..")
include("${CMAKE_CURRENT_LIST_DIR}/simulation.cmake")

if (NOT TARGET nlohmann_json::nlohmann_json)
    include("${WEBPAGE_APP_ROOT}/dependencies/Nui/cmake/dependencies/nlohmann_json.cmake")
endif()
# The step that looks for inlined JavaScript only knows the include directories of the target itself.
get_target_property(WEBPAGE_JSON_INCLUDES nlohmann_json::nlohmann_json INTERFACE_INCLUDE_DIRECTORIES)

add_library(webpage-simulation STATIC ${WEBPAGE_SIMULATION_SOURCES})
set_common_options(webpage-simulation)
target_compile_features(webpage-simulation PUBLIC cxx_std_23)
target_link_libraries(webpage-simulation PUBLIC nui-frontend fmt::fmt nlohmann_json::nlohmann_json)
target_include_directories(webpage-simulation
    PUBLIC
        "${CMAKE_CURRENT_LIST_DIR}/../../../include"
        ${WEBPAGE_SIMULATION_INCLUDES}
)

target_link_libraries(${PROJECT_NAME} PRIVATE webpage-simulation)
# A call the simulation does not understand is answered with an error, without this it would end the page.
target_link_options(${PROJECT_NAME} PRIVATE -fexceptions)
target_include_directories(${PROJECT_NAME} PRIVATE ${WEBPAGE_SIMULATION_INCLUDES} ${WEBPAGE_JSON_INCLUDES})
set_target_properties(${PROJECT_NAME} PROPERTIES CXX_STANDARD 23)
target_compile_definitions(${PROJECT_NAME} PRIVATE NUI_SFTP_WEBPAGE_APP)
