//
// Created by prince-debian on 9/19/26.
//
#include <benchmark/benchmark.h>
#include <vector>
#include <cstdlib>

#include "memalloc/memalloc.hpp"

// Pattern 1: allocate then immediately free a fixed-size block (malloc/free).
static void BM_MallocFree_Fixed(benchmark::State& state) {
    const auto size = static_cast<std::size_t>(state.range(0));
    for (auto _ : state) {
        void* p = std::malloc(size);
        benchmark::DoNotOptimize(p);
        benchmark::ClobberMemory();
        std::free(p);
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_MallocFree_Fixed)->Arg(16)->Arg(64)->Arg(256)->Arg(4096);

// Pattern 2: same, but through C++ new/delete (adds operator-new overhead).
static void BM_NewDelete_Fixed(benchmark::State& state) {
    const auto size = static_cast<std::size_t>(state.range(0));
    for (auto _ : state) {
        auto* p = new char[size];
        benchmark::DoNotOptimize(p);
        benchmark::ClobberMemory();
        delete[] p;
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_NewDelete_Fixed)->Arg(16)->Arg(64)->Arg(256)->Arg(4096);

// Pattern 3: allocate MANY blocks, then free them all. A different cost shape
// from the tight pair above — closer to a real workload.
static void BM_BatchAllocThenFree(benchmark::State& state) {
    const auto count = static_cast<std::size_t>(state.range(0));
    for (auto _ : state) {
        std::vector<void*> blocks;
        blocks.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            void* p = std::malloc(64);
            benchmark::DoNotOptimize(p);
            blocks.push_back(p);
        }
        for (void* p : blocks) {
            std::free(p);
        }
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(count));
}
BENCHMARK(BM_BatchAllocThenFree)->Arg(1000)->Arg(10000);