cmake_minimum_required(VERSION 3.16)

# The release workflow passes the version of the tag it builds, the value below
# is the one used for local builds.
if(NOT DEFINED PROJECT_VER)
    set(PROJECT_VER 1.2.1)
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(EvLamp)
