//
// Created by prince-debian on 9/19/26.
//
#include <thread>
#include <atomic>

#include "memalloc/memalloc.h"
#include "memalloc_fwd.hpp"
#include "os_module.hpp"
#include "arena.hpp"
#include "tcache.hpp"

namespace memalloc {

    enum : int {
        NOT_INITIALIZED = 0,
        INITIALIZING = 1,
        INITIALIZED = 2,
    };

    static std::atomic<int> g_init_state{NOT_INITIALIZED};
    static bool thread_local t_in_init_mode = false;
    constinit static alloc_params memalloc_params;
    constinit static alloc_params* params = &memalloc_params;
    static thread_local tcache_perthread tcache;

    static void memalloc_global_init() noexcept {
        tcache.init();
        init_sys_config();

        const auto ncores = sys_hw_info()->nprocs;
        auto n_arenas_from_cores = ncores * max(static_cast<SIZET>(8), PTR_SIZE);
        params->arena_max = max(n_arenas_from_cores, DEFAULT_MAX_ARENAS);
        params->arena_soft = n_arenas_from_cores;

        init_main_arena();
        init_thread_exit_arena_detacher_hook();
        bind_tcache(&tcache);
    }

    void memalloc_ensure_init() noexcept {
        if (g_init_state.load(std::memory_order_acquire) == INITIALIZED) return;
        if (t_in_init_mode) return;

        if (
            int expected_mode = NOT_INITIALIZED;
            g_init_state.compare_exchange_strong(
                expected_mode, INITIALIZING,
                std::memory_order_acq_rel,
                std::memory_order_acquire)
        ) {
            t_in_init_mode = true;
            memalloc_global_init();
            t_in_init_mode = false;
            g_init_state.store(INITIALIZED, std::memory_order_release);
        } else {
            while (g_init_state.load(std::memory_order_acquire) != INITIALIZED)
                std::this_thread::yield();
        }
    }

    [[nodiscard]] void* mmap_allocate(const SIZET size, alloc_params* p = params) noexcept {
        if (p->n_mmaps.load(std::memory_order_acquire) == p->n_mmaps_max)
            return nullptr;
        auto ptr = acquire_mem(size, DEFAULT_PAGE_SIZE);
        if (!ptr) return nullptr;
        auto chunk = static_cast<chunkptr>(ptr);
        set_chunk_size(chunk, size);
        set_is_mmaped(chunk);
        p->n_mmaps.fetch_sub(1, std::memory_order_relaxed);
        // TODO: Update statistics
        return (reinterpret_cast<char*>(chunk) + CHUNK_MEM_OFFSET);
    }

    [[nodiscard]] void* mem_alloc(SIZET size) {
        auto aligned_size = request2size(size);
        if (aligned_size <= TCACHE_MAX_SMALL_SIZE)
            if (!tcache.empty_bin(aligned_size))
                return tcache.pop(aligned_size);

        if (aligned_size > params->mmap_threshold.load(std::memory_order_acquire))
            return mmap_allocate(aligned_size, params);

        auto chunk = allocate_from_arena(aligned_size, &tcache, params);
        if (!chunk) return nullptr;
        auto ptr = reinterpret_cast<char*>(chunk) + CHUNK_MEM_OFFSET;
        return ptr;
    }

    void mem_free(void* ptr) noexcept {
        if (ptr == nullptr) return;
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

}