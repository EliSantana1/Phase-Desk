set(SUNSHINE_WEB_SOURCE_DIR "${SUNSHINE_SOURCE_ASSETS_DIR}/common/assets/web")
set(SUNSHINE_WEB_ROOT_OUTPUT_DIR "${CMAKE_BINARY_DIR}/assets/web")
set(SUNSHINE_WEB_OUTPUT_DIR "${SUNSHINE_WEB_ROOT_OUTPUT_DIR}/v2")
set(SUNSHINE_WEB_STAMP "${SUNSHINE_WEB_ROOT_OUTPUT_DIR}/.build-stamp")

set(SUNSHINE_WEB_SOURCES)
# npm ci creates and replaces node_modules while this target runs.  Do not use
# CONFIGURE_DEPENDS for these globs: CMake would record the generated directory
# as part of the source tree, re-run configuration on the next build, and make
# the MSI step rebuild the native targets a second time.  The committed web
# files are still explicit dependencies of the web build command below, and a
# normal configure picks up newly added files.
foreach(SUNSHINE_WEB_APPLICATION_SOURCE_DIR IN ITEMS
        "${SUNSHINE_WEB_SOURCE_DIR}")
    file(GLOB SUNSHINE_WEB_APPLICATION_ROOT_SOURCES
        LIST_DIRECTORIES TRUE
        "${SUNSHINE_WEB_APPLICATION_SOURCE_DIR}/*")
    list(FILTER SUNSHINE_WEB_APPLICATION_ROOT_SOURCES EXCLUDE REGEX "/(node_modules|dist|\\.vite|\\.cache|coverage)/?$")
    foreach(SUNSHINE_WEB_APPLICATION_ROOT_SOURCE IN LISTS SUNSHINE_WEB_APPLICATION_ROOT_SOURCES)
        if(IS_DIRECTORY "${SUNSHINE_WEB_APPLICATION_ROOT_SOURCE}")
            file(GLOB_RECURSE SUNSHINE_WEB_APPLICATION_SUBDIR_SOURCES
                LIST_DIRECTORIES FALSE
                "${SUNSHINE_WEB_APPLICATION_ROOT_SOURCE}/*")
            list(FILTER SUNSHINE_WEB_APPLICATION_SUBDIR_SOURCES EXCLUDE REGEX "/(node_modules|dist|\\.vite|\\.cache|coverage)/")
            list(APPEND SUNSHINE_WEB_SOURCES ${SUNSHINE_WEB_APPLICATION_SUBDIR_SOURCES})
        else()
            list(APPEND SUNSHINE_WEB_SOURCES "${SUNSHINE_WEB_APPLICATION_ROOT_SOURCE}")
        endif()
    endforeach()
endforeach()
list(REMOVE_DUPLICATES SUNSHINE_WEB_SOURCES)

find_program(SUNSHINE_NPM_EXECUTABLE NAMES npm.cmd npm)

# web_ui depends on both entrypoints so deleting either rebuilds the bundle.
# Makefile generators need a build rule for each dependency, not BYPRODUCTS.
if(SUNSHINE_NPM_EXECUTABLE)
    # The pages are outputs rather than byproducts: the Makefile generators write no rules for
    # byproducts, so a parallel make fails on web_ui's dependency on pages that don't exist yet.
    # Update checks in the browser interface use the same repository as the host (off when unset).
    set(SUNSHINE_WEB_UPDATE_REPOSITORY "")
    if(SUNSHINE_REPO_OWNER AND SUNSHINE_REPO_NAME)
        set(SUNSHINE_WEB_UPDATE_REPOSITORY "${SUNSHINE_REPO_OWNER}/${SUNSHINE_REPO_NAME}")
    endif()
    add_custom_command(
        OUTPUT
            "${SUNSHINE_WEB_STAMP}"
            "${SUNSHINE_WEB_OUTPUT_DIR}/index.html"
        # A failed build must not leave the previous success stamp behind.
        COMMAND "${CMAKE_COMMAND}" -E rm -f "${SUNSHINE_WEB_STAMP}"
        COMMAND "${SUNSHINE_NPM_EXECUTABLE}" ci --ignore-scripts --no-audit --no-fund --prefer-offline
        COMMAND "${CMAKE_COMMAND}" -E env
                "SUNSHINE_WEB_OUTPUT_DIR=${SUNSHINE_WEB_OUTPUT_DIR}"
                "VITE_UPDATE_REPOSITORY=${SUNSHINE_WEB_UPDATE_REPOSITORY}"
                "${SUNSHINE_NPM_EXECUTABLE}" run build
        COMMAND "${CMAKE_COMMAND}" -E touch "${SUNSHINE_WEB_STAMP}"
        WORKING_DIRECTORY "${SUNSHINE_WEB_SOURCE_DIR}"
        DEPENDS ${SUNSHINE_WEB_SOURCES}
        COMMENT "Building the Phase Desk Host browser interface"
        USES_TERMINAL
    )
    add_custom_target(web_ui DEPENDS
        "${SUNSHINE_WEB_STAMP}"
        "${SUNSHINE_WEB_OUTPUT_DIR}/index.html")
else()
    add_custom_target(web_ui
        COMMAND "${CMAKE_COMMAND}" -E echo "npm is required to build the Phase Desk Host browser interface"
        COMMAND "${CMAKE_COMMAND}" -E false
        COMMENT "Unable to build the Phase Desk Host browser interface"
    )
endif()
