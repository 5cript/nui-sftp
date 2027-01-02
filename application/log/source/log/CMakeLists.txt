add_library(
    log
    STATIC
        log.cpp
)

target_include_directories(log PUBLIC "${CMAKE_SOURCE_DIR}/application/log/include")

if (EMSCRIPTEN)
    target_link_libraries(
        log
        PUBLIC
            core-target
            utility
            fmt::fmt
            nui-frontend
    )
else()
    target_link_libraries(
        log
        PUBLIC
            core-target
            utility
            fmt::fmt
            spdlog::spdlog
            nui-backend
        PRIVATE
            roar::no-net
            constants
    )
    target_sources(
        log
        PRIVATE
            logger_backend.cpp
            log_files.cpp
    )
    # For version.hpp.
    target_include_directories(log PRIVATE "${CMAKE_BINARY_DIR}/include")
endif()