#include <shared_mutex>
#include <condition_variable>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
#else
  #include <pthread.h>
#endif

#include <cmath>

#include "os_module.hpp"
#include "bin.hpp"
#include "arena.hpp"

namespace memalloc {

namespace {

    constinit arena main_arena = {};

    constinit arena* g_arena_list = &main_arena;
    constinit UINT g_arena_count = 1;
    constinit std::uintptr_t g_arena_key = 0;
    std::shared_mutex g_arena_list_mtx;

    constinit arena* free_arena_list = nullptr;
    constinit UINT free_arena_count = 0;
    std::mutex free_arena_list_mtx;

    constinit thread_local arena* thread_arena = nullptr;
    constinit thread_local tcache_perthread* bounded_tcache = nullptr;

#if defined(_WIN32)
    constinit DWORD t_exit_key = FLS_OUT_OF_INDEXES;
#else
    constinit pthread_key_t t_exit_key{};
    constinit bool t_exit_key_ready = false;
#endif

#if defined(_WIN32)
    void WINAPI on_thread_exit_detach_arena(void* arg) noexcept {
#else
    void on_thread_exit_detach_arena(void* arg) noexcept {
#endif
        auto ar = static_cast<arena*>(arg);
        if (!ar || ar == &main_arena) return;

        if (bounded_tcache != nullptr) {
            for (SIZET size = MIN_SIZE; size <= TCACHE_MAX_SMALL_SIZE; size += SMALL_BIN_WIDTH) {
                while (!bounded_tcache->empty_bin(size)) {
                    auto entry = bounded_tcache->pop(size);
                    auto chunk = reinterpret_cast<chunkptr>(
                        static_cast<char*>(entry) - CHUNK_MEM_OFFSET);
                    chunk_to_smallbin(ar, chunk);
                }
            }
        }

        thread_arena = nullptr;
        std::scoped_lock lock{ar->arena_lock, free_arena_list_mtx};
        if (--ar->attached_threads == 0) {
            ar->next_free = free_arena_list;
            free_arena_list = ar;
            ++free_arena_count;
        }
    }

    void bind_thread_arena(arena* ar) noexcept {
        thread_arena = ar;
#if defined(_WIN32)
        if (t_exit_key != FLS_OUT_OF_INDEXES)
            FlsSetValue(t_exit_key, ar);
#else
        if (t_exit_key_ready)
            pthread_setspecific(t_exit_key, ar);
#endif
    }

    [[nodiscard]] arena* adopt_free_arena() noexcept {
        arena* ar;
        {
            std::lock_guard<std::mutex> lock{free_arena_list_mtx};
            ar = free_arena_list;
            if (!ar) return nullptr;
            free_arena_list = ar->next_free;
            --free_arena_count;
        }
        std::lock_guard<std::mutex> ar_lock{ar->arena_lock};
        ar->next_free = nullptr;
        ++ar->attached_threads;
        return ar;
    }

    [[nodiscard]] arena* create_arena() noexcept {
        constexpr auto heap_size = MAX_ARENA_HEAP_SIZE;
        auto commit_size = sizeof(arena) + ARENA_TOP_SIZE;
        commit_size = (commit_size + (MIN_PAGE_SIZE - 1)) & ~(MIN_PAGE_SIZE - 1);
        auto ptr = reserve_and_commit(heap_size, commit_size, HEAP_ALIGNMENT);
        if (ptr == nullptr) return nullptr;

        auto t_arena = static_cast<arena*>(ptr);
        t_arena->_key = g_arena_key;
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
        {
            std::unique_lock<std::shared_mutex> lock{g_arena_list_mtx};
            t_arena->next = g_arena_list;
            g_arena_list = t_arena;
            ++g_arena_count;
        }
        return t_arena;
    }

    [[nodiscard]] arena* get_arena(const alloc_params* params) noexcept {
        // ==== Used in the allocation path ====
        auto ar = thread_arena;
        if (ar != nullptr) {
            ar->arena_lock.lock();
            return ar;
        }

        ar = adopt_free_arena();
        if (ar == nullptr) {
            auto max_arenas = params->us_arena_max.load(std::memory_order_acquire) ?
                params->arena_max.load(std::memory_order_relaxed) : params->arena_soft;
            if (g_arena_count < max_arenas)
                ar = create_arena();
        }

        if (ar != nullptr) {
            bind_thread_arena(ar);
            ar->arena_lock.lock();
            return ar;
        }

        std::shared_lock<std::shared_mutex> lock{g_arena_list_mtx};
        auto head = g_arena_list;
        arena* shared_ar = head;
        while (!shared_ar->arena_lock.try_lock()) {
            shared_ar = shared_ar->next;
            if (shared_ar == nullptr) {
                head->arena_lock.lock();
                return head;
            }
        }
        return shared_ar;
    }

    void validate_chunk_in_arena(chunkptr chunk, arena* ar) noexcept {
        static constexpr char abort_msg[] = "program memory corrupted: aborting program...";
        if (ar == nullptr || ar->_key != g_arena_key)
            memalloc_fatal(abort_msg, sizeof(abort_msg) - 1);

        std::scoped_lock<std::mutex> lk(ar->arena_lock);
        auto csize = get_chunk_size(chunk);
        auto heap_start = reinterpret_cast<char*>(ar->heap_start);
        auto heap_end = reinterpret_cast<char*>(ar->top) + get_chunk_size(ar->top);
        if (
            auto raw_ptr = reinterpret_cast<char*>(chunk);
            !(raw_ptr >= heap_start && raw_ptr + csize < heap_end)
        ) {
            memalloc_fatal(abort_msg, sizeof(abort_msg) - 1);
        }
    }

    [[nodiscard]] arena* get_chunk_arena(chunkptr ptr) noexcept {
        if (non_main_arena(ptr)) {
            const auto raw_addr = reinterpret_cast<std::uintptr_t>(ptr);
            std::uintptr_t base_addr = raw_addr & ~(MAX_ARENA_HEAP_SIZE - 1);
            auto ar = reinterpret_cast<arena*>(base_addr);
            validate_chunk_in_arena(ptr, ar);
            ar->arena_lock.lock();
            return ar;
        }

        validate_chunk_in_arena(ptr, &main_arena);
        main_arena.arena_lock.lock();
        return &main_arena;
    }

    [[nodiscard]] bool grow_arena_heap(arena* ar, const SIZET requested) noexcept {
        auto current_heap_size = get_chunk_size(ar->top);
        auto heap_end = reinterpret_cast<char*>(ar->top) + current_heap_size;
        auto sys_page_size = sys_hw_info()->page_size;
        SIZET grow_size = requested - current_heap_size;
        grow_size = (grow_size + (sys_page_size - 1)) & ~(sys_page_size - 1);
        grow_size = max(grow_size, DEFAULT_TOP_PAD);

        if (
             ar->system_mem + grow_size > MAX_ARENA_HEAP_SIZE ||
            !commit_mem(heap_end, grow_size)
        ) return false;

        ar->top->mchunk_size = grow_size + current_heap_size;
        set_prev_inuse(ar->top);
        ar->system_mem += grow_size;
        ar->max_system_mem = max(ar->system_mem, ar->max_system_mem);
        return true;
    }

    FORCE_INLINE void trim_arena_heap(arena* ar, const alloc_params* params) noexcept {
        if (ar == nullptr) [[unlikely]] { return; }
        auto heap_size = get_chunk_size(ar->top);
        if (
            auto trim_threshold = params->top_trim_threshold.load(std::memory_order_acquire);
            heap_size > trim_threshold + MIN_SIZE
        ) {
            auto min_release = params->top_pad;
            auto releasable = static_cast<SIZET>(
                std::floor((heap_size - trim_threshold - MIN_SIZE) / min_release)) * min_release;
            releasable &= ~(sys_hw_info()->page_size - 1);
            if (releasable >= min_release) {
                auto new_top_size = heap_size - releasable;
                decommit_mem(reinterpret_cast<char*>(ar->top) + new_top_size, releasable);
                set_chunk_size(ar->top, new_top_size);
                ar->system_mem -= releasable;
            }
        }
    }
}

    void init_thread_exit_arena_detacher_hook() noexcept {
#if defined(_WIN32)
        t_exit_key = FlsAlloc(&on_thread_exit_detach_arena);
#else
        if (pthread_key_create(&t_exit_key, &on_thread_exit_detach_arena) == 0)
            t_exit_key_ready = true;
#endif
    }

    void init_main_arena() {
        g_arena_key = generate_key();
        main_arena._key = g_arena_key;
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
        main_arena.next = nullptr;
        main_arena.next_free = nullptr;
        main_arena.attached_threads = 1;
        thread_arena = &main_arena;
    }

    [[nodiscard]] arena* get_main_arena() noexcept { return &main_arena; }

    [[nodiscard]] arena* get_thread_arena() noexcept { return thread_arena; }

    [[nodiscard]] bool is_main_arena(const arena* ar) noexcept { return ar == &main_arena; }

    void bind_tcache(tcache_perthread* tcache) noexcept { bounded_tcache = tcache; }

    [[nodiscard]] chunkptr arena_allocate_chunk(SIZET sz, tcache_perthread* tcache,
                                                const alloc_params* params) noexcept {
        auto ar = get_arena(params);
        chunkptr chunk = sz < MIN_LARGE_SIZE ? exact_size_chunk(ar, sz, tcache) : large_size_chunk(ar, sz);
        if (chunk == nullptr) {
            auto top_size = get_chunk_size(ar->top);
            if (top_size - sz < MIN_SIZE)
                if (!grow_arena_heap(ar, sz)) {
                    ar->arena_lock.unlock();
                    return nullptr;
                }

            top_size = get_chunk_size(ar->top);
            chunk = ar->top;
            set_chunk_size(chunk, sz);
            SIZET new_top_size = top_size - sz;
            ar->top = reinterpret_cast<chunkptr>(reinterpret_cast<char*>(ar->top) + sz);
            ar->top->mchunk_size = new_top_size;
            set_prev_inuse(ar->top);
        }
        if (ar != &main_arena) set_non_main_arena(chunk);
        if (bounded_tcache == nullptr) bounded_tcache = tcache;
        ar->arena_lock.unlock();
        return chunk;
    }

    [[nodiscard]] bool grow_chunk_in_place(chunkptr chunk, SIZET sz) noexcept {
        auto ar = get_chunk_arena(chunk);
        auto top_chunk = ar->top;
        auto csize = get_chunk_size(chunk);

        if (auto next = reinterpret_cast<chunkptr>(reinterpret_cast<char*>(chunk) + csize);
            next == top_chunk) {
            if (csize + get_chunk_size(top_chunk) < sz + MIN_SIZE) {
                ar->arena_lock.unlock();
                return false;
            }
            auto grow_size = sz - csize;
            auto new_top_size = get_chunk_size(top_chunk) - grow_size;
            ar->top = reinterpret_cast<chunkptr>(reinterpret_cast<char*>(ar->top) + grow_size);
            ar->top->mchunk_size = new_top_size;
            set_prev_inuse(ar->top);
            set_chunk_size(chunk, sz);
            ar->arena_lock.unlock();
            return true;
        }

        auto next_free = next_free_chunk(chunk);
        if (next_free == nullptr || get_chunk_size(next_free) + csize < sz) {
            ar->arena_lock.unlock();
            return false;
        }

        unlink_chunk_from_freelist(next_free);
        csize += get_chunk_size(next_free);
        set_chunk_size(chunk, csize);

        if (csize - sz >= MIN_SIZE) {
            auto remainder = split_chunk(chunk, sz);
            set_prev_inuse(remainder);
            binptr unsorted_bin = bin_at(ar, 1);
            remainder->fd = unsorted_bin->fd;
            unsorted_bin->fd->bk = remainder;
            remainder->bk = unsorted_bin;
            unsorted_bin->fd = remainder;
        }

        ar->arena_lock.unlock();
        return true;
    }

    void arena_deallocate_chunk(chunkptr chunk, const alloc_params* params) noexcept {
        static constexpr char abort_msg[] = "double-free attempted: aborting program...";
        auto ar = get_chunk_arena(chunk);
        auto top_chunk = ar->top;
        if (chunk == top_chunk) memalloc_fatal(abort_msg, sizeof(abort_msg) - 1);

        auto csize = get_chunk_size(chunk);
        auto raw_ptr = reinterpret_cast<char*>(chunk);
        auto next_chunk = reinterpret_cast<chunkptr>(raw_ptr + csize);

        if (next_chunk == top_chunk) {
            if (raw_ptr > reinterpret_cast<char*>(ar->heap_start)) chunk = merge_prev_free_chunk(chunk);
            auto top_size = get_chunk_size(top_chunk) + get_chunk_size(chunk);
            ar->top = chunk;
            ar->top->mchunk_size = top_size;
            set_prev_inuse(ar->top);
            trim_arena_heap(ar, params);
            ar->arena_lock.unlock();
            return;
        }

        if (!prev_inuse(next_chunk)) memalloc_fatal(abort_msg, sizeof(abort_msg) - 1);
        if (raw_ptr > reinterpret_cast<char*>(ar->heap_start))
            chunk = merge_prev_free_chunk(chunk);
        chunk = merge_next_free_chunk(chunk);
        csize = get_chunk_size(chunk);

        if (params->perturb_byte != 0) [[unlikely]] {
            std::memset(chunk2mem(chunk), params->perturb_byte, csize - sizeof(SIZET));
        }
        clear_next_chunk_prev_inuse(chunk);
        set_next_chunk_prev_size(chunk);
        if (csize < MIN_LARGE_SIZE) {
            chunk_to_smallbin(ar, chunk);
            ar->arena_lock.unlock();
            return;
        }
        binptr unsorted_bin = bin_at(ar, 1);
        chunk->fd = unsorted_bin->fd;
        unsorted_bin->fd->bk = chunk;
        chunk->bk = unsorted_bin;
        unsorted_bin->fd = chunk;
        ar->arena_lock.unlock();
    }

    int per_arena_heap_trim(const SIZET pad) noexcept {
        int result = 0;
        std::shared_lock<std::shared_mutex> g_arena_list_lock(g_arena_list_mtx);
        auto keep_size = pad + MIN_SIZE;
        auto current_ar = g_arena_list;
        std::unique_lock<std::mutex> ar_lock(current_ar->arena_lock);
        auto sys_page_size = sys_hw_info()->page_size;

        while (current_ar != nullptr) {
            auto next_ar = current_ar->next;
            auto top_size = get_chunk_size(current_ar->top);
            auto release = (top_size - keep_size) & ~(sys_page_size - 1);

            if (top_size <= keep_size || release < sys_page_size) {
                if (next_ar != nullptr) {
                    std::unique_lock<std::mutex> next_ar_lock(next_ar->arena_lock);
                    ar_lock = std::move(next_ar_lock);
                } else { ar_lock.unlock(); }
                current_ar = next_ar;
                continue;
            }

            auto new_top_size = top_size - release;
            if (decommit_mem(reinterpret_cast<char*>(current_ar->top) + new_top_size, release))
                result = 1;
            set_chunk_size(current_ar->top, new_top_size);
            current_ar->system_mem -= release;

            if (next_ar != nullptr) {
                std::unique_lock<std::mutex> next_ar_lock(next_ar->arena_lock);
                ar_lock = std::move(next_ar_lock);
            } else { ar_lock.unlock(); }

            current_ar = next_ar;
        }
        return result;
    }

}
