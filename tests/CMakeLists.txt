find_package(GTest REQUIRED)

include(GoogleTest)

function(memalloc_add_test target)
    add_executable(${target} ${ARGN})
    target_link_libraries(${target}
            PRIVATE
                memalloc::memalloc
                project_features
                project_warnings
                GTest::gtest_main
    )
    gtest_discover_tests(${target})
endfunction()

memalloc_add_test(memalloc_unit_tests unit/test_demo.cpp)
memalloc_add_test(memalloc_integration_tests integration/test_demo.cpp)