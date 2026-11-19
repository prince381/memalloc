add_library(project_features INTERFACE)
add_library(project_warnings INTERFACE)

target_compile_features(project_features INTERFACE
    cxx_std_23
)

target_compile_options(project_warnings INTERFACE
        -Wall
        -Werror
        -Wpedantic
        -Wextra
        -Wno-interference-size
)