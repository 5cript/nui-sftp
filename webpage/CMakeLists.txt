cmake_minimum_required(VERSION 3.21)

# Pull in the shared git-tag-driven version pipeline. Produces
# ${CMAKE_BINARY_DIR}/include/version.hpp inside this subbuild's binary dir,
# defining VERSION / VERSION_NON_DIRTY / GIT_TAG / GIT_BRANCH macros.
include("${CMAKE_CURRENT_LIST_DIR}/../_cmake/version.cmake")

# When invoked as a standalone subprocess by nui_add_emscripten_target the
# webpage acts as its own top-level project. When pulled in via
# add_subdirectory() from the outer build it just adds the emscripten module.
project(nui-sftp-webpage VERSION "${PROJECT_VERSION}" LANGUAGES CXX)

# Pull in Nui only when not already provided by an outer build (e.g. when
# this CMakeLists.txt is the entry point of the emscripten subbuild).
# `nui-events` exists in both EMSCRIPTEN and host builds, so it's a reliable
# probe for "Nui already added".
if (NOT TARGET nui-events)
    add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../dependencies/Nui" "${CMAKE_BINARY_DIR}/_nui")
endif()

# Reuse the outer common-options helper if it is already in scope. When this
# file is the standalone entry point, fall back to a minimal shim.
if (NOT COMMAND set_common_options)
    function(set_common_options TARGET)
        set(COMMON_OPTIONS -fexceptions -Wall -pedantic-errors -pedantic -fconstexpr-steps=1271242)
        target_compile_options(${TARGET} PUBLIC "$<$<CONFIG:DEBUG>:-g;${COMMON_OPTIONS}>")
        target_compile_options(${TARGET} PUBLIC "$<$<CONFIG:RELEASE>:-O3;${COMMON_OPTIONS}>")
    endfunction()
endif()

set(WEBPAGE_SCREENSHOT_BASE
    "https://s3.g.s4.mega.io/jgemkib4a5fte35rktt5wxrwkw4ejk4ybemkf/nui-sftp-releases/images/Website"
    CACHE STRING "Where the page loads its app pictures from, without a trailing slash"
)
option(WEBPAGE_TESTS "Build the tests of the backend that is simulated for the app on the page" OFF)

set(WEBPAGE_APP_BUNDLE "" CACHE PATH
    "The frontend of the app for the walkthrough: the bin directory of a release build. Without it the section is left out"
)
set(WEBPAGE_APP_LANGUAGES "en_US" CACHE STRING "Languages the app on the page comes with, comma separated")

set(WEBPAGE_PREJS_FILE "${CMAKE_CURRENT_LIST_DIR}/frontend/source/frontend/js/module.js")

if (EMSCRIPTEN)
    add_executable(nui-sftp-webpage)
    include("${CMAKE_CURRENT_LIST_DIR}/../_cmake/dependencies/fmt.cmake")
    if (NOT TARGET script-nui-components)
        add_subdirectory(
            "${CMAKE_CURRENT_LIST_DIR}/../dependencies/5cript-nui-components"
            "${CMAKE_BINARY_DIR}/_5cript_nui_components"
        )
    endif()
    add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/frontend/source/frontend")
else()
    add_library(nui-sftp-webpage INTERFACE)

    nui_add_emscripten_target(nui-sftp-webpage
        TARGET
            nui-sftp-webpage
        PREJS
            ${WEBPAGE_PREJS_FILE}
        SOURCE_DIR
            "${CMAKE_CURRENT_LIST_DIR}"
        CMAKE_OPTIONS
            "-DWEBPAGE_SCREENSHOT_BASE=${WEBPAGE_SCREENSHOT_BASE}"
            "-DWEBPAGE_APP_BUNDLE=${WEBPAGE_APP_BUNDLE}"
    )

    # Stage committed static assets (excerpts, licenses) into the parcel dist
    # after the webpage builds, so the page can reference them as
    # `assets/<name>` URLs at runtime. Screenshots are loaded from
    # WEBPAGE_SCREENSHOT_BASE.
    set(WEBPAGE_DIST_DIR "${CMAKE_BINARY_DIR}/module_nui-sftp-webpage/bin")
    add_custom_command(
        TARGET nui-sftp-webpage-emscripten POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${WEBPAGE_DIST_DIR}/assets"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_LIST_DIR}/static/assets" "${WEBPAGE_DIST_DIR}/assets"
        COMMENT "Staging committed page assets into webpage dist"
        VERBATIM
    )

    if (WEBPAGE_APP_BUNDLE)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        find_program(WEBPAGE_WASM_OPT wasm-opt
            HINTS "${CMAKE_BINARY_DIR}/_deps/emscripten-src/upstream/bin"
        )
        set(WEBPAGE_PACKAGED_APP "${CMAKE_BINARY_DIR}/packaged_app")
        add_custom_command(
            OUTPUT "${WEBPAGE_PACKAGED_APP}/manifest.json"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/scripts/package_app.py"
                --bundle "${WEBPAGE_APP_BUNDLE}"
                --output "${WEBPAGE_PACKAGED_APP}"
                --languages "${WEBPAGE_APP_LANGUAGES}"
                "$<$<BOOL:${WEBPAGE_WASM_OPT}>:--wasm-opt;${WEBPAGE_WASM_OPT}>"
            COMMAND_EXPAND_LISTS
            DEPENDS
                "${CMAKE_CURRENT_LIST_DIR}/scripts/package_app.py"
                "${WEBPAGE_APP_BUNDLE}/index.wasm"
            COMMENT "Packing the frontend of the app for the webpage"
            VERBATIM
        )
        add_custom_target(nui-sftp-webpage-app DEPENDS "${WEBPAGE_PACKAGED_APP}/manifest.json")
        add_dependencies(nui-sftp-webpage-emscripten nui-sftp-webpage-app)
        add_custom_command(
            TARGET nui-sftp-webpage-emscripten POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${WEBPAGE_PACKAGED_APP}" "${WEBPAGE_DIST_DIR}/app"
            COMMENT "Staging the frontend of the app into webpage dist"
            VERBATIM
        )
    endif()

    if (WEBPAGE_TESTS)
        enable_testing()
        add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/test/app_demo")
    endif()
endif()
