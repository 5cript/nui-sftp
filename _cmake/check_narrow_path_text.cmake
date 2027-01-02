# Fails when native first-party sources call string() or generic_string(), which convert a path through the ANSI code
# page on Windows and throw outside it. Paths::nativeToUtf8 and Paths::nativeFromUtf8 convert explicitly. Frontend
# sources are not checked, a path there is UTF-8 already. Run with -DSOURCE_DIR=<repository root>.

set(roots
    application/backend
    application/command-store/include
    application/command-store/source
    application/ftp/include
    application/ftp/source
    application/log
    application/nui-file-explorer/source/nui-file-explorer/support
    application/paths/include
    application/persistence/include
    application/persistence/source
    application/remote_io/include
    application/remote_io/source
    application/shared_data/include
    application/shared_data/source
    application/ssh/include
    application/ssh/source
    application/tar-archive/include
    application/tar-archive/source
    application/utility/include
    application/utility/source
)

set(found "")
foreach(root IN LISTS roots)
    file(GLOB_RECURSE sources "${SOURCE_DIR}/${root}/*.cpp" "${SOURCE_DIR}/${root}/*.hpp" "${SOURCE_DIR}/${root}/*.mm")
    foreach(source IN LISTS sources)
        file(RELATIVE_PATH relative "${SOURCE_DIR}" "${source}")
        if (relative MATCHES "(^|/)test/")
            continue()
        endif()
        file(STRINGS "${source}" lines REGEX "\\.(generic_)?string\\(\\)")
        foreach(line IN LISTS lines)
            if (NOT line MATCHES "^[ \t]*//")
                string(STRIP "${line}" stripped)
                string(APPEND found "\n  ${relative}: ${stripped}")
            endif()
        endforeach()
    endforeach()
endforeach()

if (found)
    message(FATAL_ERROR "Narrow path conversions, use Paths::nativeToUtf8 or Paths::nativeFromUtf8:${found}")
endif()
message(STATUS "No narrow path conversions in native sources.")
