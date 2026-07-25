# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.22)

set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/src/bsp"
    "${CMAKE_CURRENT_LIST_DIR}/src/init"
    "${CMAKE_CURRENT_LIST_DIR}/src/bsp_driver"
    "${CMAKE_CURRENT_LIST_DIR}/src/task"
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(pen)
