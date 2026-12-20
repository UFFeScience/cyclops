cmake_minimum_required(VERSION 3.13)    # CMake version check
project(wf_security)                    # Create project
set(CMAKE_CXX_STANDARD 17)              # Enable c++17 standard

# Auxiliary cmake files should be placed in /cmake/Modules/
set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_SOURCE_DIR}/cmake/Modules/")

set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(COMMON "-fdiagnostics-color -g")
set(WARNINGS "-Wall -Wextra -Wshadow -Wsign-conversion -Wsign-promo -Wpedantic")

set(CMAKE_CXX_FLAGS                "${CMAKE_CXX_FLAGS} ${COMMON} ${WARNINGS}")
set(CMAKE_CXX_FLAGS_DEBUG          "${CMAKE_CXX_FLAGS_DEBUG} -Og -ggdb -Wno-unknown-pragmas")
set(CMAKE_CXX_FLAGS_RELEASE        "${CMAKE_CXX_FLAGS_RELEASE} -DNDEBUG -O3 -flto -Wno-unknown-pragmas")
set(CMAKE_INCLUDE_SYSTEM_FLAG_CXX  "-isystem ")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/bin")

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Type of build" FORCE)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL Darwin)
    set(CMAKE_CXX_FLAGS_DEBUG      "${CMAKE_CXX_FLAGS_DEBUG} -save-temps=obj")
endif()

# glog and gflags ship CMake packages; fall back to a plain search for the systems where they do not
find_package(gflags QUIET CONFIG)
find_package(glog QUIET CONFIG)
find_package(Boost REQUIRED)

if(TARGET glog::glog)
    set(GLOG_TARGET glog::glog)
else()
    find_library(GLOG_LIBRARY glog REQUIRED)
    set(GLOG_TARGET ${GLOG_LIBRARY})
endif()
if(TARGET gflags)
    set(GFLAGS_TARGET gflags)
else()
    find_library(GFLAGS_LIBRARY gflags REQUIRED)
    set(GFLAGS_TARGET ${GFLAGS_LIBRARY})
endif()

# additional cmake options
include(CMakeToolsHelpers OPTIONAL)
set(CMAKE_VERBOSE_MAKEFILE ON)
set(CMAKE_COLOR_MAKEFILE ON)

# additional include directories (-I in g++).
include_directories(./)

##### CPLEX (optional, only needed by --algorithm=cplex)

set(CPLEX_ROOT /opt/ibm/ILOG/CPLEX_Studio221 CACHE PATH "Directory where CPLEX Studio is installed")
if(EXISTS ${CPLEX_ROOT}/cplex/include/ilcplex/ilocplex.h)
    set(CPLEX_FOUND_HERE ON)
else()
    set(CPLEX_FOUND_HERE OFF)
endif()
option(WITH_CPLEX "Build the exact solution, which needs CPLEX" ${CPLEX_FOUND_HERE})
message(STATUS "Exact solution (CPLEX): ${WITH_CPLEX}")

##### sources

file(GLOB_RECURSE HEADERS "src/*/*.h")
file(GLOB_RECURSE SOURCES "src/*/*.cc")
if(NOT WITH_CPLEX)
    list(FILTER HEADERS EXCLUDE REGEX "/cplex\\.h$")
    list(FILTER SOURCES EXCLUDE REGEX "/cplex\\.cc$")
endif()

##### executables
add_library(wf_security STATIC ${HEADERS} ${SOURCES})
target_link_libraries(wf_security PUBLIC ${GLOG_TARGET} ${GFLAGS_TARGET} Boost::boost)

if(WITH_CPLEX)
    file(GLOB CPLEX_LIBRARY_DIRS ${CPLEX_ROOT}/cplex/lib/*/static_pic ${CPLEX_ROOT}/concert/lib/*/static_pic)
    find_package(Threads REQUIRED)
    target_compile_definitions(wf_security PUBLIC WITH_CPLEX IL_STD)
    target_include_directories(wf_security SYSTEM PUBLIC ${CPLEX_ROOT}/cplex/include ${CPLEX_ROOT}/concert/include)
    target_link_directories(wf_security PUBLIC ${CPLEX_LIBRARY_DIRS})
    target_link_libraries(wf_security PUBLIC ilocplex concert cplex Threads::Threads ${CMAKE_DL_LIBS})
endif()

add_executable(wf_security_greedy.x src/main.cc)
target_link_libraries(wf_security_greedy.x wf_security)

##### tests
enable_testing()
add_executable(solver_test test/solver_test.cc)
target_link_libraries(solver_test wf_security)
add_test(NAME solver_test COMMAND solver_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(solver_test PROPERTIES TIMEOUT 300)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    add_test(NAME schedules_test
            COMMAND ${Python3_EXECUTABLE} test/schedules_test.py $<TARGET_FILE:wf_security_greedy.x>
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(schedules_test PROPERTIES TIMEOUT 1200)
endif()

##### auxiliary make directives
add_custom_target(cpplint
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMAND cpplint --recursive --quiet --linelength=100 --extensions=h,cc --filter=-runtime/references,-whitespace/empty_loop_body src/ test/
        USES_TERMINAL
        )

add_custom_target(flake8
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMAND flake8 --max-line-length=100 util/ api/
        USES_TERMINAL
        )

# docs
add_custom_target(docs
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMAND doxygen
        COMMAND gitstats . docs/stats
        USES_TERMINAL
        )

# clean-docs
add_custom_target(clean-docs
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/clean-docs.cmake
        )

# clean-results
add_custom_target(clean-results
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/clean-results.cmake
        )

# clean-debug
add_custom_target(clean-debug
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/clean-debug.cmake
        )

# clean-cmake
add_custom_target(clean-cmake
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/clean-cmake.cmake
        )

# clean-all
add_custom_target(clean-all
        COMMAND ${CMAKE_BUILD_TOOL} clean
        COMMAND ${CMAKE_BUILD_TOOL} clean-docs
        COMMAND ${CMAKE_BUILD_TOOL} clean-results
        COMMAND ${CMAKE_BUILD_TOOL} clean-debug
        COMMAND ${CMAKE_BUILD_TOOL} clean-cmake
        )
