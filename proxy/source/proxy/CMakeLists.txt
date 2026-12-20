find_package(Boost CONFIG REQUIRED)
find_package(fmt CONFIG REQUIRED)

add_library(
    proxy
    STATIC
        bypass.cpp
        decide.cpp
        environment_url.cpp
        route.cpp
)

target_include_directories(proxy PUBLIC ${CMAKE_SOURCE_DIR}/proxy/include)

target_link_libraries(
    proxy
    PUBLIC
        Boost::headers
        fmt::fmt
)
