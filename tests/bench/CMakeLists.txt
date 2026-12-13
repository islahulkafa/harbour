add_executable(harbour_bench
    bench_harbour.cpp
)

target_include_directories(harbour_bench PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(harbour_bench
    PRIVATE
        harbour_core
        harbour_warnings
        benchmark::benchmark
        benchmark::benchmark_main
)
target_compile_features(harbour_bench PRIVATE cxx_std_23)
