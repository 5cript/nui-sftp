find_package(Boost CONFIG REQUIRED)
find_package(fmt CONFIG REQUIRED)
find_package(Threads REQUIRED)

add_library(
    proxy
    STATIC
        blocking_tunnel.cpp
        bypass.cpp
        decide.cpp
        environment_report.cpp
        environment_url.cpp
        http_connect_codec.cpp
        name_lookup.cpp
        route.cpp
        socks5_codec.cpp
        targets.cpp
        tunnel.cpp
)

target_include_directories(proxy PUBLIC ${CMAKE_SOURCE_DIR}/application/proxy/include)

target_link_libraries(
    proxy
    PUBLIC
        Boost::headers
        fmt::fmt
        persistence
        shared-data
        Threads::Threads
        utility
)

if (WIN32)
    target_link_libraries(proxy PUBLIC ws2_32 mswsock)
endif()
