# Only the frontend build may download fmt, packages like the flatpak build the rest without network access.
if (NOT TARGET fmt::fmt)
    if (EMSCRIPTEN)
        include(FetchContent)
        FetchContent_Declare(
            fmt
            GIT_REPOSITORY https://github.com/fmtlib/fmt.git
            GIT_TAG        12.0.0
        )
        FetchContent_MakeAvailable(fmt)
    else()
        find_package(fmt CONFIG REQUIRED)
    endif()
endif()
