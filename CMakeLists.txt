cmake_minimum_required(VERSION 4.1)
project(app
        VERSION 0.1.0
        DESCRIPTION "A glibc-style memory allocator, built from scratch."
        LANGUAGES CXX
)

include(cmake/options.cmake)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(
            FATAL_ERROR
            "This project targets 64-bit operating systems only! 32-bit compilation is disabled."
    )
endif()

option(MEMALLOC_BUILD_TESTS      "Build unit + integration tests"        ON)
option(MEMALLOC_BUILD_BENCHMARKS "Build benchmarks"                      ON)
option(MEMALLOC_BUILD_EXAMPLES   "Build examples"                        OFF)

add_subdirectory(src)

if (MEMALLOC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif ()

if (MEMALLOC_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif ()

if (MEMALLOC_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif ()
