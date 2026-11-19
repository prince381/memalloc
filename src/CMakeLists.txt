add_library(memalloc memalloc.cpp os_module.cpp)

add_library(memalloc::memalloc ALIAS memalloc)

target_include_directories(memalloc
        PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(memalloc
        PUBLIC
        project_features
        PRIVATE
        project_warnings
)

add_executable(memalloc_demo main.cpp)
target_link_libraries(memalloc_demo
        PRIVATE
        memalloc::memalloc
        project_features
        project_warnings
)