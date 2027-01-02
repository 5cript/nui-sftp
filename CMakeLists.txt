cmake_minimum_required(VERSION 4.1)

include("${CMAKE_CURRENT_LIST_DIR}/_cmake/version.cmake")

project(nui-sftp VERSION "${PROJECT_VERSION}" LANGUAGES CXX)

set(SPDLOG_FMT_EXTERNAL ON CACHE BOOL "Use an external fmt library (provide it manually)" FORCE)
set(SPDLOG_BUILD_SHARED OFF CACHE BOOL "Dont build shared spdlog" FORCE)
if (WIN32)
    set(SPDLOG_WCHAR_FILENAMES ON CACHE BOOL "Open log files by their wide name" FORCE)
endif()
set(NUI_FILE_EXPLORER_MEMORY64 ON CACHE BOOL "Enable MEMORY64 for nui-file-explorer" FORCE)
set(JSON_Diagnostics ON CACHE BOOL "Enable json diagnostics" FORCE)
set(NUI_JSON_DIAGNOSTICS ON CACHE BOOL "Enable json diagnostics for nlohmann_json through nui" FORCE)
set(WEBKIT_PATH "" CACHE PATH "Path to custom built WebKit, if empty, will use system WebKit")
set(WEBKIT_PACKAGE_NAME "webkitgtk-6.0" CACHE STRING "Pkg-config package name for WebKit, used if WEBKIT_PATH is set")

option(FETCH_YAML_CPP "Fetch yaml-cpp" ON)
option(BUILD_SHARED_LIBS "Do not build shared libraries" OFF)
option(BUILD_STATIC_LIBS "Build static libraries" ON)
option(NUI_SFTP_ENABLE_TESTING "Enable testing for nui-sftp" OFF)
option(NUI_SFTP_SANITIZED_TESTS "Build the remote_io, ssh and ftp tests a second and third time with the sanitizers, and the fuzz targets" ON)
option(NUI_SFTP_ENABLE_BENCHMARKS "Build the transfer benchmarks (Linux, needs docker to run), never run by ctest" OFF)
option(OFFLINE_BUILD "Inform CMake that we are building for offline environments (flatpak, yocto), this will set some additional flags and dependencies" OFF)
option(OMIT_FRONTEND_BUILD "Dont build the frontend, used primarily for flatpak, because using emscripten there is hell" OFF)
option(NUI_SFTP_FLATPAK "Install for Flatpak (CEF): the executable next to CEF in lib/nui-sftp, bin/nui-sftp starts it through zypak" OFF)
option(FETCH_RAPIDFUZZ "Fetch rapidfuzz" ON)
option(FETCH_SPDLOG "Fetch spdlog" ON)
option(FETCH_EFSW "Fetch efsw" ON)
option(NUI_SFT_ENABLE_LANGUAGE_TOOLING "Enable building language tooling, which includes a command line tool for checking language files" OFF)
option(TAR_ARCHIVE_HAS_XZ "Enable xz (liblzma) compression in the tar-archive library" ON)
option(NUI_SFTP_TEST_INJECTIONS "Build what the system tests need into the application, like the data-test attributes of the frontend. Never for a release" OFF)

# Chromium (CEF) on Linux and macOS, WebView2 on Windows. native selects WebKitGTK or WKWebView instead.
if (NOT EMSCRIPTEN)
    if (WIN32)
        set(NUI_SFTP_DEFAULT_BROWSER_ENGINE native)
    else()
        set(NUI_SFTP_DEFAULT_BROWSER_ENGINE cef)
    endif()
    set(NUI_BROWSER_ENGINE "${NUI_SFTP_DEFAULT_BROWSER_ENGINE}" CACHE STRING "Browser engine: cef or native")
endif()

# Webkit from custom build
if (NOT EMSCRIPTEN AND NOT NUI_BROWSER_ENGINE STREQUAL "cef")
    if (WEBKIT_PATH)
        message(STATUS "Using custom WebKit build from ${WEBKIT_PATH}")
        set(ENV{PKG_CONFIG_PATH} "${WEBKIT_PATH}/lib/pkgconfig")
        message(STATUS "PKG_CONFIG_PATH set to: $ENV{PKG_CONFIG_PATH}")

        find_package(PkgConfig REQUIRED)
        pkg_search_module(
            webkit2 REQUIRED ${WEBKIT_PACKAGE_NAME}
            IMPORTED_TARGET GLOBAL
            NO_CMAKE_ENVIRONMENT_PATH
            PATHS "${WEBKIT_PATH}/lib/pkgconfig"
        )
        # get include directories from pkgconfig target
        get_target_property(WEBKIT_INCLUDE_DIRS PkgConfig::webkit2 INTERFACE_INCLUDE_DIRECTORIES)
        message(STATUS "WebKit include directories: ${WEBKIT_INCLUDE_DIRS}")
    endif()
endif()

# Nui and webview both look up WebKitGTK, with different preferences they linked GTK 3 and GTK 4 at once.
# One API for both: webkitgtk-6.0 (GTK 4) where it is installed, otherwise webkit2gtk-4.1 (GTK 3).
if (NOT EMSCRIPTEN AND UNIX AND NOT APPLE AND NOT NUI_BROWSER_ENGINE STREQUAL "cef")
    find_package(PkgConfig REQUIRED)
    if (WEBKIT_PATH)
        pkg_search_module(webkit REQUIRED IMPORTED_TARGET ${WEBKIT_PACKAGE_NAME})
    else()
        pkg_search_module(webkit REQUIRED IMPORTED_TARGET webkitgtk-6.0 webkit2gtk-4.1 webkit2gtk-4.0)
    endif()
    set(WEBVIEW_WEBKITGTK_MODULE_NAME "${webkit_MODULE_NAME}")
    message(STATUS "WebKitGTK API: ${webkit_MODULE_NAME}")
endif()

if (OFFLINE_BUILD)
    include("${CMAKE_CURRENT_LIST_DIR}/_cmake/offline_build.cmake")
endif()

if (OMIT_FRONTEND_BUILD)
    set(NUI_OMIT_FRONTEND ON CACHE BOOL "Do not build the frontend, sometimes useful for environments where emscripten is hard to use" FORCE)
endif()

if (NOT EMSCRIPTEN)
    set(BACKEND_BUILD_TYPE "${CMAKE_BUILD_TYPE}")
endif()
configure_file(
    "${CMAKE_CURRENT_LIST_DIR}/_cmake/configured_files/build_environment.hpp.in"
    "${CMAKE_BINARY_DIR}/include/build_environment.hpp"
)

include (${CMAKE_CURRENT_LIST_DIR}/_cmake/common_options.cmake)

# Nui Dependency
add_subdirectory("${CMAKE_SOURCE_DIR}/dependencies/Nui" EXCLUDE_FROM_ALL)

# The CEF distribution of this build. The release publishes it for the packages that fetch CEF themselves.
if (NOT EMSCRIPTEN AND NUI_BROWSER_ENGINE STREQUAL "cef")
    configure_file(
        "${CMAKE_CURRENT_LIST_DIR}/_cmake/configured_files/cef_distribution.json.in"
        "${CMAKE_BINARY_DIR}/text/cef_distribution.json"
        @ONLY
    )
endif()

# Add executable (sources are added later, depending on frontend/backend)
add_executable(${PROJECT_NAME})
target_link_libraries(${PROJECT_NAME} PUBLIC core-target)

if (WIN32)
    # A GUI program, not tied to a console window. --console, the help and parse errors use the console it was
    # started from.
    set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE TRUE)
    include("${CMAKE_CURRENT_LIST_DIR}/_cmake/windows/icon.cmake")
    file(TO_CMAKE_PATH "${NUI_SFTP_ICO}" NUI_SFTP_ICO_FORWARD)
    # activeCodePage UTF-8: narrow Windows APIs in third-party code (libssh, yaml-cpp, spdlog) read UTF-8.
    set(NUI_SFTP_MANIFEST "${CMAKE_CURRENT_LIST_DIR}/_cmake/windows/nui-sftp.manifest")
    file(TO_CMAKE_PATH "${NUI_SFTP_MANIFEST}" NUI_SFTP_MANIFEST_FORWARD)
    configure_file(
        "${CMAKE_CURRENT_LIST_DIR}/_cmake/windows/nui-sftp.rc.in"
        "${CMAKE_BINARY_DIR}/generated/nui-sftp.rc"
        @ONLY
    )
    target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_BINARY_DIR}/generated/nui-sftp.rc")
    set_source_files_properties(
        "${CMAKE_BINARY_DIR}/generated/nui-sftp.rc"
        PROPERTIES OBJECT_DEPENDS "${NUI_SFTP_ICO};${NUI_SFTP_MANIFEST}"
    )
    add_dependencies(${PROJECT_NAME} nui-sftp-icon)
elseif (APPLE AND NOT EMSCRIPTEN)
    # With CEF the build tree has nui-sftp.app (nui_configure_application), with WKWebView the plain bin/ layout, from
    # which scripts/deploy_macos.sh assembles the bundle.
    # Uint8Array.fromBase64 in application/static/source/index.js needs the WebKit of macOS 15.2.
    if (NOT CMAKE_OSX_DEPLOYMENT_TARGET OR CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS "15.2")
        message(FATAL_ERROR "nui-sftp needs CMAKE_OSX_DEPLOYMENT_TARGET 15.2 or later, use _cmake/macos/toolchain.cmake.")
    endif()
    set(NUI_SFTP_MINIMUM_MACOS "${CMAKE_OSX_DEPLOYMENT_TARGET}")
    include("${CMAKE_CURRENT_LIST_DIR}/_cmake/macos/icon.cmake")
    configure_file(
        "${CMAKE_CURRENT_LIST_DIR}/_cmake/macos/Info.plist.in"
        "${CMAKE_BINARY_DIR}/generated/Info.plist"
        @ONLY
    )
    add_dependencies(${PROJECT_NAME} nui-sftp-icon)
    # The licenses of CEF and of the Chromium components in it go into the bundle, the Linux packages install them.
    set(NUI_SFTP_CEF_LICENSES "")
    if (NUI_BROWSER_ENGINE STREQUAL "cef")
        get_filename_component(NUI_SFTP_CEF_ROOT "${NUI_CEF_LIBRARY_DIR}" DIRECTORY)
        configure_file("${NUI_SFTP_CEF_ROOT}/LICENSE.txt" "${CMAKE_BINARY_DIR}/generated/cef/CEF-LICENSE.txt" COPYONLY)
        configure_file("${NUI_SFTP_CEF_ROOT}/CREDITS.html" "${CMAKE_BINARY_DIR}/generated/cef/CEF-CREDITS.html" COPYONLY)
        set(NUI_SFTP_CEF_LICENSES
            "${CMAKE_BINARY_DIR}/generated/cef/CEF-LICENSE.txt"
            "${CMAKE_BINARY_DIR}/generated/cef/CEF-CREDITS.html"
        )
    endif()
    nui_configure_application(
        TARGET ${PROJECT_NAME}
        NAME nui-sftp
        IDENTIFIER org.nuicpp.nui_sftp
        INFO_PLIST "${CMAKE_BINARY_DIR}/generated/Info.plist"
        ICON "${NUI_SFTP_ICNS}"
        RESOURCES application/static/assets application/themes ${NUI_SFTP_CEF_LICENSES}
    )
endif()

# Third-party license drift check: fails the build if a CMake-declared dep
# is missing from licenses/third_party.spdx.json (or vice versa) or any
# referenced license text file is empty / still a PLACEHOLDER.
find_package(Python3 COMPONENTS Interpreter QUIET)
if (Python3_Interpreter_FOUND)
    add_custom_target(check_licenses
        ALL
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/scripts/check_licenses.py"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        COMMENT "Checking third-party license manifest"
        VERBATIM
    )
    add_dependencies(${PROJECT_NAME} check_licenses)
else()
    message(WARNING "Python3 interpreter not found; skipping license drift check.")
endif()

# Subdirectories & Dependencies
add_library(roar-include-only INTERFACE)
target_include_directories(roar-include-only INTERFACE "${CMAKE_CURRENT_LIST_DIR}/dependencies/roar/include")

include("${CMAKE_CURRENT_LIST_DIR}/dependencies/Nui/cmake/dependencies/nlohmann_json.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/dependencies/Nui/cmake/dependencies/fmt.cmake")
add_subdirectory("${CMAKE_SOURCE_DIR}/dependencies/gimo" EXCLUDE_FROM_ALL)
add_subdirectory("${CMAKE_SOURCE_DIR}/dependencies/traits" EXCLUDE_FROM_ALL)
add_subdirectory("${CMAKE_SOURCE_DIR}/application/constants/source/constants")
add_subdirectory("${CMAKE_SOURCE_DIR}/application/ids/source/ids")
add_subdirectory("${CMAKE_SOURCE_DIR}/application/paths/source/paths")
add_subdirectory("${CMAKE_SOURCE_DIR}/application/text-document/source/text_document")
add_subdirectory("${CMAKE_SOURCE_DIR}/application/shared_data/source/shared_data")
add_subdirectory("${CMAKE_SOURCE_DIR}/application/utility/source/utility")
add_subdirectory("${CMAKE_SOURCE_DIR}/application/log/source/log")
if (NOT EMSCRIPTEN)
    include("${CMAKE_CURRENT_LIST_DIR}/_cmake/dependencies/yaml-cpp.cmake" EXCLUDE_FROM_ALL)
endif()
add_subdirectory("${CMAKE_SOURCE_DIR}/application/persistence/source/persistence")
add_subdirectory("${CMAKE_SOURCE_DIR}/application/events/source/events")
include("${CMAKE_CURRENT_LIST_DIR}/_cmake/dependencies.cmake")

set(PREJS_FILE "${CMAKE_SOURCE_DIR}/application/frontend/source/frontend/js/module.js")

add_subdirectory("${CMAKE_SOURCE_DIR}/application/nui-file-explorer/source/nui-file-explorer")
if (EMSCRIPTEN)
    add_subdirectory("${CMAKE_SOURCE_DIR}/dependencies/5cript-nui-components")
    add_subdirectory("${CMAKE_SOURCE_DIR}/application/frontend/source/frontend")
else()
    include("${CMAKE_CURRENT_LIST_DIR}/_cmake/copy_styles_to_build_dir.cmake")

    if (NOT ${NUI_FETCH_ROAR})
        add_subdirectory("${CMAKE_SOURCE_DIR}/dependencies/roar")
    endif()

    add_subdirectory("${CMAKE_SOURCE_DIR}/application/remote_io/source/remote_io")
    add_subdirectory("${CMAKE_SOURCE_DIR}/application/proxy/source/proxy")
    add_subdirectory("${CMAKE_SOURCE_DIR}/application/ssh/source/ssh")
    add_subdirectory("${CMAKE_SOURCE_DIR}/application/character-set/source/character_set")
    add_subdirectory("${CMAKE_SOURCE_DIR}/application/ftp/source/ftp")
    add_subdirectory("${CMAKE_SOURCE_DIR}/application/tar-archive/source/tar_archive")
    add_subdirectory("${CMAKE_SOURCE_DIR}/application/command-store/source/command-store")
	add_subdirectory("${CMAKE_SOURCE_DIR}/application/backend/source/backend")

    # If msys2, copy dynamic libraries to executable directory, visual studio does this automatically.
    # And there is no need on linux.
    if (DEFINED ENV{MSYSTEM})
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND bash -c "ldd $<TARGET_FILE:${PROJECT_NAME}>" | "grep" "clang" | awk "NF == 4 { system(\"${CMAKE_COMMAND} -E copy \" \$3 \" $<TARGET_FILE_DIR:${PROJECT_NAME}>\") }"
            VERBATIM
        )
    endif()

    # Copy module bin to frontend, next to bin/ or into the resources of the app bundle.
    if (APPLE AND NUI_BROWSER_ENGINE STREQUAL "cef")
        set(NUI_SFTP_FRONTEND_DIRECTORY "$<TARGET_BUNDLE_CONTENT_DIR:${PROJECT_NAME}>/Resources/frontend")
    else()
        set(NUI_SFTP_FRONTEND_DIRECTORY "$<TARGET_FILE_DIR:${PROJECT_NAME}>/../frontend")
    endif()
    if (NOT OMIT_FRONTEND_BUILD)
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_BINARY_DIR}/module_${PROJECT_NAME}/bin" "${NUI_SFTP_FRONTEND_DIRECTORY}"
            VERBATIM
        )
    endif()

    # On macOS with CEF nui-sftp.app carries everything. Elsewhere bin/nui-sftp with frontend, assets and themes next to
    # bin/ and the CEF runtime in lib/nui-sftp. Windows packages and WKWebView bundles are assembled by
    # scripts/deploy.sh.
    if (APPLE AND NUI_BROWSER_ENGINE STREQUAL "cef")
        nui_install(TARGETS ${PROJECT_NAME})
    elseif (NOT WIN32)
        set(NUI_SFTP_INSTALL_FLATPAK "")
        if (NUI_SFTP_FLATPAK)
            set(NUI_SFTP_INSTALL_FLATPAK FLATPAK_ZYPAK)
        endif()
        nui_install(TARGETS ${PROJECT_NAME} DESTINATION bin ENGINE_DESTINATION lib/${PROJECT_NAME} ${NUI_SFTP_INSTALL_FLATPAK})
        install(DIRECTORY "${CMAKE_SOURCE_DIR}/application/static/assets/" DESTINATION assets)
        install(DIRECTORY "${CMAKE_SOURCE_DIR}/application/themes/" DESTINATION themes)
        if (NOT OMIT_FRONTEND_BUILD)
            install(DIRECTORY "${CMAKE_BINARY_DIR}/module_${PROJECT_NAME}/bin/" DESTINATION frontend)
        endif()
    endif()

    # A release build finds assets and themes next to bin/ only once it is installed. The build for the system tests
    # is started from its build tree, so that links to them.
    if (NUI_SFTP_TEST_INJECTIONS AND UNIX AND NOT (APPLE AND NUI_BROWSER_ENGINE STREQUAL "cef"))
        file(CREATE_LINK "${CMAKE_SOURCE_DIR}/application/static/assets" "${CMAKE_BINARY_DIR}/assets" SYMBOLIC)
        file(CREATE_LINK "${CMAKE_SOURCE_DIR}/application/themes" "${CMAKE_BINARY_DIR}/themes" SYMBOLIC)
    endif()

    if ((NUI_SFTP_ENABLE_TESTING OR NUI_SFTP_ENABLE_BENCHMARKS) AND NOT WIN32)
        add_subdirectory(application/docker/source/docker)
    endif()

    if (NUI_SFTP_ENABLE_TESTING)
        include(./_cmake/dependencies/gtest.cmake)
        enable_testing()
        include(./_cmake/code-coverage.cmake)
        set(NUI_SFTP_COVERAGE_EXCLUDES ".*/test/.*" ".*/dependencies/.*" "/usr/.*" ".*/build/.*")
        # The merged reports show the FTP code and remote_io only, not the headers of other libraries they include.
        # Quoted for the shell like the excludes of the module, which runs its commands unquoted.
        set(NUI_SFTP_COVERAGE_SOURCES "-include-filename-regex='${CMAKE_SOURCE_DIR}/application/(ftp|remote_io)/'")
        add_code_coverage_all_targets(
            LLVM_EXCLUDE ${NUI_SFTP_COVERAGE_EXCLUDES}
            LLVM_COV_REPORT_OPTIONS ${NUI_SFTP_COVERAGE_SOURCES}
            LLVM_COV_EXPORT_OPTIONS ${NUI_SFTP_COVERAGE_SOURCES}
            LLVM_COV_HTML_OPTIONS ${NUI_SFTP_COVERAGE_SOURCES}
        )
        add_subdirectory(application/remote_io/test/remote_io)
        add_subdirectory(application/ssh/test/ssh)
        add_subdirectory(application/ftp/test/ftp)
        add_subdirectory(application/proxy/test/proxy)
        add_subdirectory(application/backend/test/backend)
        add_subdirectory(application/utility/test/utility)
        add_subdirectory(application/paths/test/paths)
        add_subdirectory(application/character-set/test/character_set)
        add_subdirectory(application/text-document/test/text_document)
        add_subdirectory(application/shared_data/test/shared_data)
        add_subdirectory(application/shared_data/benchmark/shared_data)
        add_subdirectory(application/tar-archive/test/tar_archive)
        add_subdirectory(application/command-store/test/command-store)
        # Not into frontend/ of the build tree, which the release workflow packs as the built frontend.
        add_subdirectory(application/frontend/test/frontend frontend-test)
        add_test(
            NAME NarrowPathConversions
            COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}" -P "${CMAKE_SOURCE_DIR}/_cmake/check_narrow_path_text.cmake"
        )
    endif()

    if (NUI_SFTP_ENABLE_BENCHMARKS)
        if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_subdirectory(application/backend/benchmark/backend)
        else()
            message(WARNING "NUI_SFTP_ENABLE_BENCHMARKS: the transfer benchmarks only build on Linux")
        endif()
    endif()

    if (NUI_SFT_ENABLE_LANGUAGE_TOOLING)
        add_subdirectory(application/tools/language_check/source/language_check)
    endif()
endif()

# -----------------------------------------------------------------------------
# Marketing webpage (separate, isolated emscripten module)
# Off by default. The webpage produces its own bin/ output independent from the
# main application frontend.
# -----------------------------------------------------------------------------
option(BUILD_WEBPAGE "Build the standalone nui-sftp marketing webpage" OFF)
if (BUILD_WEBPAGE AND NOT EMSCRIPTEN)
    add_subdirectory("${CMAKE_SOURCE_DIR}/webpage")
endif()