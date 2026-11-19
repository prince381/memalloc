//
// Created by prince-debian on 9/19/26.
//
#include "memalloc/memalloc.h"
#include "memalloc_fwd.hpp"
#include "os_module.hpp"
#include "arena.hpp"
#include "tcache.hpp"

namespace memalloc {
    // static std::uintptr_t tcache_key = generate_key();
    // const UINT narenas = min(max(static_cast<UINT>(8), n_arenas_from_cores()), DEFAULT_MAX_ARENAS);

    constinit static alloc_params memalloc_params;
    constinit static alloc_params* params = &memalloc_params;
    static thread_local tcache_perthread tcache;

    void memalloc_global_init() noexcept {
        tcache.init();
        init_sys_config();

        const auto ncores = sys_hw_info()->nprocs;
        auto n_arenas_from_cores = ncores * max(static_cast<SIZET>(8), PTR_SIZE);
        params->arena_max = max(n_arenas_from_cores, DEFAULT_MAX_ARENAS);
        params->arena_soft = n_arenas_from_cores;

        // init_main_arena();
    }

    init_state test_memalloc_global_init() noexcept {
        memalloc_global_init();
        const auto ncores = sys_hw_info()->nprocs;
        init_state state = {
            .key = tcache._tcache_key,
            .processors = ncores,
            .arenas_by_cores = ncores * max(static_cast<SIZET>(8), PTR_SIZE),
            .page_size = sys_hw_info()->page_size,
        };
        return state;
    }

    // struct memalloc_thread_exit_cleanup {
    //     ~memalloc_thread_exit_cleanup() {}
    // };

    [[nodiscard]] chunkptr mmap_allocate(const SIZET size, alloc_params* p = params) noexcept {
        if (p->n_mmaps.load(std::memory_order_relaxed) == p->n_mmaps_max)
            return nullptr;
        auto ptr = acquire_mem(size, DEFAULT_PAGE_SIZE);
        if (!ptr) return nullptr;
        auto chunk = static_cast<chunkptr>(ptr);
        set_chunk_size(chunk, size);
        set_is_mmaped(chunk);
        p->n_mmaps.fetch_sub(1, std::memory_order_relaxed);
        // TODO: Update statistics
        return chunk;
    }



    const char* version_string() noexcept {
        return "0.1.0";
    }

    int version() noexcept {
        return (0 * 10000) + (1 * 100) + 0;
    }

    void* allocate(std::size_t size) noexcept {
        std::size_t alloc_size = alignup(size, 16);
        void* buf = reserve_mem(alloc_size, alloc_size);
        return buf;
    }

    void free(const void* ptr) noexcept {
        if (ptr != nullptr) return;
    }

}