//
// Created by prince-debian on 9/19/26.
//
#include <thread>
#include <atomic>
#include <cstring>
#include <cerrno>
#include <cassert>

#include "memalloc/memalloc.hpp"

#include "memalloc_fwd.hpp"
#include "os_module.hpp"
#include "arena.hpp"
#include "tcache.hpp"

namespace memalloc {

namespace {
    enum : int {
        NOT_INITIALIZED = 0,
        INITIALIZING = 1,
        INITIALIZED = 2,
    };

    std::atomic<int> g_init_state{NOT_INITIALIZED};
    bool thread_local t_in_init_mode = false;
    constinit alloc_params memalloc_params;
    constinit alloc_params* params = &memalloc_params;
    thread_local tcache_perthread tcache;

    void memalloc_global_init() noexcept {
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

    // Serves mmap allocation requests for plain malloc and aligned_alloc (alignment < MAX_ALIGN)
    [[nodiscard]] void* memalloc_mmap_allocate(const SIZET size,
                                    SIZET alloc_alignment = ALLOC_ALIGNMENT) noexcept {
        assert(alloc_alignment && (alloc_alignment & (alloc_alignment - 1)) == 0);
        if (params->n_mmaps.load(std::memory_order_acquire) == params->n_mmaps_max)
            return nullptr;

        auto page = sys_hw_info()->page_size;
        auto sz = (alloc_alignment + size + page - 1) & ~(page - 1);
        if (sz > MAX_REQUEST) {
            errno = ENOMEM;
            return nullptr;
        }

        auto offset = alloc_alignment - CHUNK_HDR_SIZE;
        auto ptr = acquire_mem(sz);
        if (!ptr) {
            errno = ENOMEM;
            return nullptr;
        }

        auto chunk = reinterpret_cast<chunkptr>(static_cast<char*>(ptr) + offset);
        chunk->mchunk_prev_size = offset;
        chunk->mchunk_size = sz - offset;
        set_is_mmaped(chunk);
        params->n_mmaps.fetch_add(1, std::memory_order_acq_rel);
        // TODO: Update statistics
        return (reinterpret_cast<char*>(chunk) + CHUNK_HDR_SIZE);
    }

    void memalloc_mmap_free(void* ptr) noexcept {
        auto chunk = mem2chunk(ptr);
        if (!is_mmaped(chunk)) return;

        auto size = get_chunk_size(chunk);
        auto base = reinterpret_cast<char*>(chunk) - chunk->mchunk_prev_size;
        auto total_size = size + chunk->mchunk_prev_size;
        release_mem(base, total_size);

        params->n_mmaps.fetch_sub(1, std::memory_order_acq_rel);
        if (params->no_dynamic_mmap_threshold.load(std::memory_order_acquire)) return;

        if (auto threshold = params->mmap_threshold.load(std::memory_order_acquire);
            size > threshold && size < MMAP_THRESHOLD_MAX
        ) {
            params->mmap_threshold.store(size, std::memory_order_release);
            auto trim_threshold = params->top_trim_threshold.load(std::memory_order_acquire);
            auto new_val = trim_threshold * 2;

            while (trim_threshold < new_val && !params->top_trim_threshold.compare_exchange_weak(
                trim_threshold, new_val,
                std::memory_order_release, std::memory_order_relaxed)) {}
        }
    }

    // Preserves original aligned allocations
    [[nodiscard]] void* memalloc_mmap_reallocate(void* ptr, SIZET new_size) noexcept {
        auto chunk = mem2chunk(ptr);
        if (!is_mmaped(chunk)) return nullptr;
        auto csize = get_chunk_size(chunk);
        auto alignment = chunk->mchunk_prev_size + CHUNK_HDR_SIZE;
        auto sys_page_size = sys_hw_info()->page_size;

        if (csize >= new_size + CHUNK_HDR_SIZE) {
            auto release = (csize - new_size - CHUNK_HDR_SIZE) & ~(sys_page_size - 1);
            if (release < sys_page_size << 1) return ptr;
            auto nb = csize - release;
            release_mem(reinterpret_cast<char*>(chunk) + nb, release);
            set_chunk_size(chunk, nb);
            return ptr;
        }

        auto new_ptr = memalloc_mmap_allocate(new_size, alignment);
        if (new_ptr == nullptr) return nullptr;
        std::memcpy(new_ptr, ptr, csize - CHUNK_HDR_SIZE);
        memalloc_mmap_free(ptr);
        return new_ptr;
    }

    void memalloc_set_param(int param_id, size_t val) noexcept {
        switch (param_id) {
            case M_ARENA_MAX: {
                params->arena_max.store(static_cast<UINT>(val), std::memory_order_release);
                params->us_arena_max.store(true, std::memory_order_release);
                break;
            }
            case M_MMAP_THRESHOLD: {
                params->mmap_threshold.store(val, std::memory_order_release);
                params->no_dynamic_mmap_threshold.store(true, std::memory_order_release);
                break;
            }
            case M_TRIM_THRESHOLD: {
                SIZET aligned_size = memalloc_alignup(val, ALLOC_ALIGNMENT);
                params->top_trim_threshold.store(aligned_size, std::memory_order_release);
                break;
            }
            case M_PERTURB: {
                params->perturb_byte = static_cast<UINT8>(val);
                break;
            }
            default:
                break;
        }
    }

    [[nodiscard]] std::size_t memalloc_usable_size(void* ptr) noexcept {
        if (ptr == nullptr) return 0;
        mem_chunk_validate(ptr);
        auto chunk = mem2chunk(ptr);
        auto size = get_chunk_size(chunk);
        if (is_mmaped(chunk))
            return size - CHUNK_MEM_OFFSET;
        return size - sizeof(std::size_t);
    }

    [[nodiscard]] void* memalloc_allocate(SIZET size) noexcept {
        SIZET aligned_size;
        if (!checked_request2size(size, &aligned_size)) {
            errno = ENOMEM;
            return nullptr;
        }
        void* ptr = nullptr;

        if (aligned_size <= TCACHE_MAX_SMALL_SIZE && !tcache.empty_bin(aligned_size)) {
            ptr = tcache.pop(aligned_size);
        } else if (aligned_size > params->mmap_threshold.load(std::memory_order_acquire)) {
            ptr = memalloc_mmap_allocate(size);
        } else {
            auto chunk = arena_allocate_chunk(aligned_size, &tcache, params);
            if (!chunk) {
                errno = ENOMEM;
                return nullptr;
            }
            ptr = chunk2mem(chunk);
        }

        if (ptr == nullptr) return nullptr;
        if (params->perturb_byte != 0) [[unlikely]] {
            std::memset(ptr, params->perturb_byte ^ 0xFF, memalloc_usable_size(ptr));
        }
        return ptr;
    }

    void memalloc_free(void* ptr) noexcept {
        if (ptr == nullptr) return;
        mem_chunk_validate(ptr);
        auto chunk = mem2chunk(ptr);

        if (auto size = get_chunk_size(chunk); size <= TCACHE_MAX_SMALL_SIZE) {
            tcache.double_free_abort(ptr);
            if (!tcache.is_full(size)) {
                if (params->perturb_byte != 0) [[unlikely]] {
                    std::memset(ptr, params->perturb_byte, memalloc_usable_size(ptr));
                }
                tcache.push(chunk);
                return;
            }
        }

        if (is_mmaped(chunk)) return memalloc_mmap_free(ptr);
        arena_deallocate_chunk(chunk, params);
    }

    // No alignment preservation guarantees
    [[nodiscard]] void* memalloc_reallocate(void * ptr, SIZET new_size) noexcept {
        if (ptr == nullptr) return memalloc_allocate(new_size);
        if (new_size == 0) {
            memalloc_free(ptr);
            return nullptr;
        }
        SIZET nb;
        if (!checked_request2size(new_size, &nb)) {
            errno = ENOMEM;
            return nullptr;
        }

        mem_chunk_validate(ptr);
        auto chunk = mem2chunk(ptr);

        if (is_mmaped(chunk))
            return memalloc_mmap_reallocate(ptr, new_size);
        if (nb <= get_chunk_size(chunk)) {
            if (auto remainder = split_chunk(chunk, nb); remainder != nullptr) {
                set_prev_inuse(remainder);
                memalloc_free(chunk2mem(remainder));
            }
            return ptr;
        }
        if (grow_chunk_in_place(chunk, nb)) return chunk2mem(chunk);

        auto new_ptr = memalloc_allocate(new_size);
        if (new_ptr == nullptr) return nullptr;
        std::memcpy(new_ptr, ptr, min(memalloc_usable_size(ptr), new_size));
        memalloc_free(ptr);
        return new_ptr;
    }

    int memalloc_trim(const SIZET pad) noexcept {
        return per_arena_heap_trim(pad);
    }

    [[nodiscard]] void* memalloc_aligned_allocate(SIZET alignment, SIZET size) noexcept {
        if (!valid_alignment(alignment) || (size & (alignment - 1)) != 0) {
            errno = EINVAL;
            return nullptr;
        }
        if (alignment == ALLOC_ALIGNMENT) return memalloc_allocate(size);

        SIZET aligned_size;
        if (!checked_request2size(size, &aligned_size)) {
            errno = ENOMEM;
            return nullptr;
        }

        auto offset = max(alignment - CHUNK_HDR_SIZE, 48ul);
        auto total_size = aligned_size + offset;
        assert((offset & ALLOC_ALIGNMENT_MASK) == 0 && (total_size & ALLOC_ALIGNMENT_MASK) == 0);

        if (total_size > params->mmap_threshold.load(std::memory_order_acquire)) {
            auto ptr = memalloc_mmap_allocate(size, alignment);
            if (ptr == nullptr) return nullptr;
            if (params->perturb_byte != 0) [[unlikely]] {
                std::memset(ptr, params->perturb_byte ^ 0xFF, memalloc_usable_size(ptr));
            }
            return ptr;
        }

        chunkptr big_chunk = nullptr;
        if (total_size <= TCACHE_MAX_SMALL_SIZE && !tcache.empty_bin(total_size))
            big_chunk = mem2chunk(tcache.pop(total_size));
        else big_chunk = arena_allocate_chunk(total_size, &tcache, params);
        if (big_chunk == nullptr) {
            errno = ENOMEM;
            return nullptr;
        }

        auto chunk = split_chunk(big_chunk, offset);
        assert(get_chunk_size(chunk) == aligned_size);
        if (non_main_arena(big_chunk)) set_non_main_arena(chunk);
        memalloc_free(big_chunk);

        auto ptr = chunk2mem(chunk);
        if (params->perturb_byte != 0) [[unlikely]] {
            std::memset(ptr, params->perturb_byte ^ 0xFF, memalloc_usable_size(ptr));
        }
        return ptr;
    }

    [[nodiscard]] void* memalloc_aligned_reallocate(void * ptr, SIZET alignment, SIZET new_size) noexcept {
        if (!valid_alignment(alignment) || (new_size & (alignment - 1)) != 0) {
            errno = EINVAL;
            return nullptr;
        }
        if (ptr == nullptr) return memalloc_aligned_allocate(alignment, new_size);
        if (new_size == 0) {
            memalloc_free(ptr);
            return nullptr;
        }

        SIZET nb;
        if (!checked_request2size(new_size, &nb)) {
            errno = ENOMEM;
            return nullptr;
        }

        mem_chunk_validate(ptr);
        auto chunk = mem2chunk(ptr);
        if (reinterpret_cast<std::uintptr_t>(ptr) % alignment == 0) {
            if (is_mmaped(chunk))
                return memalloc_mmap_reallocate(ptr, new_size);
            if (nb <= get_chunk_size(chunk)) {
                if (auto remainder = split_chunk(chunk, nb); remainder != nullptr) {
                    set_prev_inuse(remainder);
                    memalloc_free(chunk2mem(remainder));
                }
                return ptr;
            }
            if (grow_chunk_in_place(chunk, nb)) return chunk2mem(chunk);
        }

        auto new_ptr = memalloc_aligned_allocate(alignment, new_size);
        if (new_ptr == nullptr) return nullptr;
        std::memcpy(new_ptr, ptr, min(memalloc_usable_size(ptr), new_size));
        memalloc_free(ptr);
        return new_ptr;
    }

}

    [[nodiscard]] void* malloc(std::size_t size) noexcept {
        memalloc_ensure_init();
        return memalloc_allocate(size);
    }

    [[nodiscard]] void* calloc(std::size_t nmemb, std::size_t size) noexcept {
        memalloc_ensure_init();
        std::size_t total;
        if (mul_overflow(nmemb, size, &total)) {
            errno = ENOMEM;
            return nullptr;
        }
        auto ptr = memalloc_allocate(total);
        if (ptr == nullptr) return nullptr;
        if (!is_mmaped(mem2chunk(ptr)))
            std::memset(ptr, 0, memalloc_usable_size(ptr));
        return ptr;
    }

    [[nodiscard]] void* realloc(void* ptr, std::size_t new_size) noexcept {
        memalloc_ensure_init();
        return memalloc_reallocate(ptr, new_size);
    }

    [[nodiscard]] void* aligned_alloc(std::size_t alignment, std::size_t size) noexcept {
        memalloc_ensure_init();
        return memalloc_aligned_allocate(alignment, size);
    }

    [[nodiscard]] void* aligned_realloc(void* ptr, std::size_t alignment, std::size_t size) noexcept {
        memalloc_ensure_init();
        return memalloc_aligned_reallocate(ptr, alignment, size);
    }

    void free(void* ptr) noexcept {
        memalloc_ensure_init();
        memalloc_free(ptr);
    }

    [[nodiscard]] std::size_t usable_size(const void* ptr) noexcept {
        memalloc_ensure_init();
        return memalloc_usable_size(const_cast<void*>(ptr));
    }

    void set_param(int param, std::size_t value) noexcept {
        memalloc_ensure_init();
        memalloc_set_param(param, value);
    }

    int trim(std::size_t pad) noexcept {
        memalloc_ensure_init();
        return memalloc_trim(pad);
    }

    const char* version_string() noexcept {
        return "0.1.0";
    }

    int version() noexcept {
        return (0 * 10000) + (1 * 100) + 0;
    }

}