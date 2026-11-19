find_package(benchmark CONFIG REQUIRED)

add_executable(baseline_benchmarks baseline.cpp)

target_link_libraries(baseline_benchmarks PRIVATE
        benchmark::benchmark
        benchmark::benchmark_main
        memalloc::memalloc
        project_warnings
        project_features
)