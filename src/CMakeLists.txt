find_package(Threads REQUIRED)

add_library(memalloc
        memalloc.cpp
        os_module.cpp
        arena.cpp
        memalloc_c_bridge.cpp
)

add_library(memalloc::memalloc ALIAS memalloc)

target_include_directories(memalloc
        PUBLIC
            $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_definitions(memalloc PRIVATE MEMALLOC_BUILD)

set_target_properties(memalloc PROPERTIES
        CXX_VISIBILITY_PRESET      hidden
        C_VISIBILITY_PRESET        hidden
        VISIBILITY_INLINES_HIDDEN  ON
)

target_link_libraries(memalloc
        PUBLIC
            project_features
            Threads::Threads
        PRIVATE
            project_warnings
)

if (WIN32)
    target_link_libraries(memalloc PRIVATE bcrypt onecore)
endif()

add_executable(memalloc_demo main.cpp)
target_link_libraries(memalloc_demo
        PRIVATE
            memalloc::memalloc
            project_warnings
)