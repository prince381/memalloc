#include <atomic>
#include <shared_mutex>
#include <cstdlib>
#include <cstring>

#include "os_module.hpp"
#include "bin.hpp"
#include "arena.hpp"

namespace memalloc {

namespace {

    constinit arena main_arena = {};
    constinit thread_local arena* thread_arena = nullptr;
    constinit std::atomic arena_list = &main_arena;
    constinit std::atomic<arena*> free_arena_list = nullptr;
    constinit std::atomic<UINT> active_arena_count{1};
    constinit std::atomic<UINT> free_arena_count{0};

    [[nodiscard]] arena* adopt_free_arena() noexcept {
        auto ar = free_arena_list.load(std::memory_order_acquire);
        while (ar && !free_arena_list.compare_exchange_weak(
            ar,
            ar->next_free,
            std::memory_order_acquire,
            std::memory_order_acquire)) {}
        if (!ar) return nullptr;
        ++ar->attached_threads;
        free_arena_count.fetch_sub(1, std::memory_order_relaxed);
        return ar;
    }

    [[nodiscard]] arena* create_arena() noexcept {
        constexpr auto heap_size = MAX_ARENA_HEAP_SIZE;
        auto ptr = reserve_mem(heap_size, HEAP_ALIGNMENT);
        if (!ptr) return nullptr;

        auto commit_size = sizeof(arena) + ARENA_TOP_SIZE;
        commit_size = (commit_size + (DEFAULT_PAGE_SIZE - 1)) & ~(DEFAULT_PAGE_SIZE - 1);
        if (!commit_mem(ptr, commit_size)) {
            release_mem(ptr, heap_size);
            return nullptr;
        }

        auto t_arena = static_cast<arena*>(ptr);
        init_bins(t_arena);
        std::memset(t_arena->binmap, 0, sizeof(t_arena->binmap));

        auto top_offset = (sizeof(arena) + ALLOC_ALIGNMENT_MASK) & ~ALLOC_ALIGNMENT_MASK;
        auto arena_heap = static_cast<char*>(ptr) + top_offset;
        t_arena->top = reinterpret_cast<chunkptr>(arena_heap);
        t_arena->top->mchunk_size = commit_size - top_offset;
        set_prev_inuse(t_arena->top);
        t_arena->last_split_remainder = nullptr;
        t_arena->heap_start = t_arena->top;
        t_arena->system_mem = commit_size;
        t_arena->max_system_mem = commit_size;
        t_arena->attached_threads = 1;
        t_arena->next_free = nullptr;

        t_arena->next = arena_list.load(std::memory_order_relaxed);
        while (!arena_list.compare_exchange_weak(
            t_arena->next, t_arena,
            std::memory_order_release,
            std::memory_order_relaxed)) {}
        main_arena.next = t_arena;
        active_arena_count.fetch_add(1, std::memory_order_acq_rel);
        return t_arena;
    }

    struct thread_arena_detacher {
        ~thread_arena_detacher() {
            arena* ar = thread_arena;
            if (!ar || ar == &main_arena) return;
            thread_arena = nullptr;
            std::lock_guard<std::mutex> lock{ar->arena_lock};

            if (--ar->attached_threads == 0) {
                ar->next_free = free_arena_list.load(std::memory_order_relaxed);
                while (!free_arena_list.compare_exchange_weak(
                    ar->next_free, ar,
                    std::memory_order_release,
                    std::memory_order_relaxed)) {}
                free_arena_count.fetch_add(1, std::memory_order_relaxed);
            }
        }
    };

    thread_local thread_arena_detacher detach_arena_on_exit;

    [[nodiscard]] arena* get_arena(const alloc_params* params) noexcept {
        // ==== Used in the allocation path ====

        auto ar = thread_arena;
        if (ar) {
            (void)&detach_arena_on_exit;
            ar->arena_lock.lock();
            return ar;
        }
        if ((ar = adopt_free_arena())) {
            thread_arena = ar;
            (void)&detach_arena_on_exit;
            ar->arena_lock.lock();
            return ar;
        }
        if (active_arena_count.load(std::memory_order_acquire) < params->arena_soft) {
            if ((ar = create_arena())) {
                thread_arena = ar;
                (void)&detach_arena_on_exit;
                ar->arena_lock.lock();
                return ar;
            }
        }

        auto shared_arena = arena_list.load(std::memory_order_acquire);
        while (!shared_arena->arena_lock.try_lock()) {
            shared_arena = shared_arena->next;
        }
        return shared_arena;
    }

    // ReSharper disable once CppDeclaratorNeverUsed
    [[nodiscard]] arena* get_arena(chunkptr ptr) noexcept {
        // ==== Used in the free path ====
        if (!ptr) return nullptr;
        check_alignment(ptr);
        if (non_main_arena(ptr)) {
            const auto raw_addr = reinterpret_cast<std::uintptr_t>(ptr);
            std::uintptr_t base_addr = raw_addr & ~(MAX_ARENA_HEAP_SIZE - 1);
            auto ar = reinterpret_cast<arena*>(base_addr);
            ar->arena_lock.lock();
            return ar;
        }
        main_arena.arena_lock.lock();
        return &main_arena;
    }

    [[nodiscard]] bool grow_arena_heap(arena* ar, const SIZET requested) noexcept {
        auto current_heap_size = get_chunk_size(ar->top);
        auto heap_end = reinterpret_cast<char*>(ar->top) + current_heap_size;
        auto sys_page_size = sys_hw_info()->page_size;
        SIZET grow_size = (requested - current_heap_size) + (sys_page_size - 1);
        grow_size = grow_size & ~(sys_page_size - 1);
        grow_size = max(grow_size, DEFAULT_TOP_PAD);

        if (
            ar->system_mem + grow_size > MAX_ARENA_HEAP_SIZE ||
            !commit_mem(static_cast<void*>(heap_end), grow_size)
        ) return false;

        ar->top->mchunk_size = grow_size + current_heap_size;
        set_prev_inuse(ar->top);
        ar->system_mem += grow_size;
        ar->max_system_mem = max(ar->system_mem, ar->max_system_mem);
        return true;
    }
}

    void init_main_arena() {
        init_bins(&main_arena);
        std::memset(main_arena.binmap, 0, sizeof(main_arena.binmap));

        auto arena_heap = reserve_and_commit(MAX_ARENA_HEAP_SIZE,
            ARENA_TOP_SIZE, HEAP_ALIGNMENT);
        if (arena_heap == nullptr) {
            static constexpr char msg[] = "failed to initialize main arena";
            memalloc_fatal(msg, sizeof(msg) - 1);
        }
        main_arena.top = static_cast<chunkptr>(arena_heap);
        main_arena.top->mchunk_size = ARENA_TOP_SIZE;
        set_prev_inuse(main_arena.top);
        main_arena.last_split_remainder = nullptr;
        main_arena.heap_start = main_arena.top;
        main_arena.system_mem = ARENA_TOP_SIZE;
        main_arena.max_system_mem = ARENA_TOP_SIZE;
        main_arena.next = &main_arena;
        main_arena.next_free = nullptr;
        main_arena.attached_threads = 1;
        thread_arena = &main_arena;
    }

    [[nodiscard]] arena* get_main_arena() noexcept { return &main_arena; }

    [[nodiscard]] arena* get_thread_arena() noexcept { return thread_arena; }

    [[nodiscard]] bool is_main_arena(const arena* ar) noexcept { return ar == &main_arena; }

    [[nodiscard]] chunkptr allocate_from_arena(SIZET sz, tcache_perthread* tcache, const alloc_params* params) noexcept {
        auto ar = get_arena(params);
        chunkptr chunk = sz < MIN_LARGE_SIZE ? exact_size_chunk(ar, sz, tcache) : large_size_chunk(ar, sz);
        if (chunk == nullptr) {
            auto top_size = get_chunk_size(ar->top);
            if (top_size - sz < MIN_SIZE)
                if (!grow_arena_heap(ar, sz)) return nullptr;

            chunk = ar->top;
            chunk->mchunk_size = sz;
            SIZET new_top_size = top_size - sz;
            ar->top = reinterpret_cast<chunkptr>(reinterpret_cast<char*>(ar->top) + sz);
            ar->top->mchunk_size = new_top_size;
            set_prev_inuse(ar->top);
        }
        return chunk;
    }

    // void flush_to_arena(tcache_perthread* tcache) noexcept {
    //
    // }

}
