# RetroBridge Chile — ESP-IDF project root.
cmake_minimum_required(VERSION 3.22)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# D-12: the toolchain is pinned to an exact ESP-IDF release (see docs/toolchain.md).
set(RB_IDF_VERSION "6.1.0")
set(rb_found_idf "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}")
if(NOT rb_found_idf VERSION_EQUAL RB_IDF_VERSION)
    message(FATAL_ERROR "RetroBridge requires ESP-IDF v${RB_IDF_VERSION}, found v${rb_found_idf}")
endif()

# Build only main and the components it requires, not every ESP-IDF component.
idf_build_set_property(MINIMAL_BUILD ON)

# Review of PR #136 (H2): the version is the commit, as the package check requires ("versión = commit
# fijado"), not ESP-IDF's `git describe --tags`, which since the release tag gives v1.0.0-N-g<hash>.
# Tags are ignored; "-dirty" stays, so a build from a changed tree is still refused.
find_package(Git QUIET)
if(GIT_FOUND AND NOT DEFINED PROJECT_VER)
    execute_process(COMMAND ${GIT_EXECUTABLE} describe --always --dirty --exclude=*
                    WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR} OUTPUT_VARIABLE rb_git_version
                    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE rb_git_rc)
    if(rb_git_rc EQUAL 0 AND rb_git_version)
        set(PROJECT_VER "${rb_git_version}")
    endif()
endif()

project(retrobridge)
