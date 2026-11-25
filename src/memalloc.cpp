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
        params->arena_max.store(
            max(n_arenas_from_cores, DEFAULT_MAX_ARENAS),
            std::memory_order_release);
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

    void memalloc_set_alloc_param(int param_id, size_t val) noexcept {
        switch (param_id) {
            case M_ARENA_MAX: {
                params->arena_max.store(static_cast<UINT>(val), std::memory_order_release);
                params->us_arena_max.store(1, std::memory_order_release);
                break;
            }
            case M_MMAP_THRESHOLD: {
                params->mmap_threshold.store(val, std::memory_order_release);
                params->no_dynamic_mmap_threshold.store(1, std::memory_order_release);
                break;
            }
            case M_TRIM_THRESHOLD: {
                SIZET aligned_size = memalloc_alignup(val, ALLOC_ALIGNMENT);
                params->top_trim_threshold.store(aligned_size, std::memory_order_release);
                break;
            }
            default:
                break;
        }
    }

    [[nodiscard]] std::size_t memalloc_usable_size(void* ptr) noexcept {
        if (!ptr) return 0;
        auto chunk = mem2chunk(ptr);
        check_alignment(chunk);
        auto size = get_chunk_size(chunk);
        if (is_mmaped(chunk))
            return size - CHUNK_MEM_OFFSET;
        return size - sizeof(std::size_t);
    }

    [[nodiscard]] void* memalloc_mmap_allocate(const SIZET size,
                                    SIZET align = DEFAULT_PAGE_SIZE,
                                    alloc_params* p = params) noexcept {
        if (p->n_mmaps.load(std::memory_order_acquire) == p->n_mmaps_max)
            return nullptr;
        auto ptr = acquire_mem(size, align);
        if (!ptr) return nullptr;
        auto chunk = static_cast<chunkptr>(ptr);
        set_chunk_size(chunk, size);
        set_is_mmaped(chunk);
        p->n_mmaps.fetch_sub(1, std::memory_order_acq_rel);
        // TODO: Update statistics
        return (reinterpret_cast<char*>(chunk) + CHUNK_MEM_OFFSET);
    }

    [[nodiscard]] void* memalloc_allocate(SIZET size) noexcept {
        auto aligned_size = request2size(size);
        if (aligned_size <= TCACHE_MAX_SMALL_SIZE)
            if (!tcache.empty_bin(aligned_size))
                return tcache.pop(aligned_size);

        if (aligned_size > params->mmap_threshold.load(std::memory_order_acquire))
            return memalloc_mmap_allocate(aligned_size);

        auto chunk = allocate_from_arena(aligned_size, &tcache, params);
        if (!chunk) return nullptr;
        return chunk2mem(chunk);
    }

    void memalloc_free(void* ptr) noexcept {
        if (ptr == nullptr) return;
        auto chunk = mem2chunk(ptr);
        check_alignment(chunk);
        auto size = get_chunk_size(chunk);
        if (size <= TCACHE_MAX_SMALL_SIZE) {
            if (!tcache.is_full(size))
                tcache.push(chunk);   // push will abort the program if it detects a double-free
        } else {
            if (is_mmaped(chunk)) {

            }
        }
    }

    const char* version_string() noexcept {
        return "0.1.0";
    }

    int version() noexcept {
        return (0 * 10000) + (1 * 100) + 0;
    }

    void* allocate(std::size_t size) noexcept {
        std::size_t alloc_size = memalloc_alignup(size, 16);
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