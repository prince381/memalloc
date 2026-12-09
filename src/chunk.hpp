#ifndef MEMALLOC_CHUNK_HPP
#define MEMALLOC_CHUNK_HPP

#include <cstdio>

#include "memalloc_fwd.hpp"

namespace memalloc {

    struct mem_chunk {
        SIZET mchunk_prev_size;    // masked size of the previous chunk (flag bits cleared)
        SIZET mchunk_size;         // unmasked size of this chunk (low bits hold flags)

        struct mem_chunk* fd;
        struct mem_chunk* bk;

        struct mem_chunk* fd_nextsize;
        struct mem_chunk* bk_nextsize;
    };

    /* Last three bits of the size of a chunk are used as flags [A|M|P]
        A: 100 -> If set, the chunk belongs to the main arena
        M: 010 -> If set, means the chunk was requested directly from the OS using mmap
        P: 001 -> If set, means the previous chunk is in use (not in a freelist)
    */
    inline constexpr SIZET PREV_INUSE = 0x1;
    inline constexpr SIZET IS_MMAPED = 0x2;
    inline constexpr SIZET NON_MAIN_ARENA = 0x4;
    inline constexpr SIZET SIZE_FLAGS = NON_MAIN_ARENA | IS_MMAPED | PREV_INUSE;

    inline void set_prev_inuse(chunkptr ptr) { ptr->mchunk_size |= PREV_INUSE; }
    inline void clear_prev_inuse(chunkptr ptr) { ptr->mchunk_size &= ~PREV_INUSE; }

    inline void set_is_mmaped(chunkptr ptr) { ptr->mchunk_size |= IS_MMAPED; }
    inline void clear_is_mmaped(chunkptr ptr) { ptr->mchunk_size &= ~IS_MMAPED; }

    inline void set_non_main_arena(chunkptr ptr) { ptr->mchunk_size |= NON_MAIN_ARENA; }
    inline void clear_non_main_arena(chunkptr ptr) { ptr->mchunk_size &= ~NON_MAIN_ARENA; }

    inline void clear_size_flags(chunkptr ptr) { ptr->mchunk_size &= ~SIZE_FLAGS; }

    // Get size, masking size bits (flag bits cleared)
    inline SIZET get_chunk_size(chunkptr ptr) { return (ptr->mchunk_size & ~SIZE_FLAGS); }
    // Set size with low bit flags
    inline void set_chunk_size(chunkptr ptr, SIZET size) {
        ptr->mchunk_size = size | (ptr->mchunk_size & SIZE_FLAGS);
    }

    [[nodiscard]] inline bool prev_inuse(chunkptr ptr) {
        return (ptr->mchunk_size & PREV_INUSE) != 0;
    }

    [[nodiscard]] inline bool is_mmaped(chunkptr ptr) {
        return (ptr->mchunk_size & IS_MMAPED) != 0;
    }

    [[nodiscard]] inline bool non_main_arena(chunkptr ptr) {
        return (ptr->mchunk_size & NON_MAIN_ARENA) != 0;
    }

    inline void set_next_chunk_prev_inuse(chunkptr ptr) {       // Allocation path
        auto sz = get_chunk_size(ptr);
        auto np_chunk = reinterpret_cast<chunkptr>(
            reinterpret_cast<char*>(ptr) + sz);
        set_prev_inuse(np_chunk);
    }

    inline void clear_next_chunk_prev_inuse(chunkptr ptr) {     // Deallocation path
        auto sz = get_chunk_size(ptr);
        auto np_chunk = reinterpret_cast<chunkptr>(
            reinterpret_cast<char*>(ptr) + sz);
        clear_prev_inuse(np_chunk);
    }

    inline void set_next_chunk_prev_size(chunkptr ptr) {        // Deallocation path
        auto sz = get_chunk_size(ptr);
        auto np_chunk = reinterpret_cast<chunkptr>(
            reinterpret_cast<char*>(ptr) + sz);
        np_chunk->mchunk_prev_size = sz;
    }

    [[nodiscard]] inline SIZET request2size(const SIZET size) {
        SIZET total = size + sizeof(SIZET);
        total = (total + ALLOC_ALIGNMENT_MASK) & ~ALLOC_ALIGNMENT_MASK;
        return max(total, MIN_SIZE);
    }

    [[nodiscard]] inline bool checked_request2size(const SIZET req, SIZET* nb) {
        if (req > MAX_REQUEST) return false;
        *nb = request2size(req);
        return true;
    }

    [[nodiscard]] inline void* chunk2mem(chunkptr ptr) {
        return reinterpret_cast<char*>(ptr) + CHUNK_MEM_OFFSET;
    }

    [[nodiscard]] inline chunkptr mem2chunk(void* ptr) {
        return reinterpret_cast<chunkptr>(
            static_cast<char*>(ptr) - CHUNK_MEM_OFFSET);
    }

    /*
        next_free_chunk and prev_free_chunk return a chunk regardless of freelist membership.
        They answer the question "is the neighbor physically free?", which is what coalescing
        needs. Here, "free" means physically free, not "definitely sitting in a freelist".
    */

    [[nodiscard]] inline chunkptr next_free_chunk(chunkptr ptr) {
        auto chunk_size = get_chunk_size(ptr);
        auto next = reinterpret_cast<chunkptr>(
            reinterpret_cast<char*>(ptr) + chunk_size);
        auto next_size = get_chunk_size(next);
        auto next_next = reinterpret_cast<chunkptr>(
            reinterpret_cast<char*>(next) + next_size);
        if (prev_inuse(next_next)) return nullptr;
        return next;
    }

    [[nodiscard]] inline chunkptr prev_free_chunk(chunkptr ptr) {
        if (prev_inuse(ptr)) return nullptr;
        return reinterpret_cast<chunkptr>(
            reinterpret_cast<char*>(ptr) - ptr->mchunk_prev_size);
    }

    // Returns the masked size of the previous physical chunk if free
    // else, returns -1
    [[nodiscard]] inline SIZET prev_chunk_size(chunkptr ptr) {
        return !prev_inuse(ptr) ? ptr->mchunk_prev_size : -1;
    }

    [[nodiscard]] inline SIZET next_chunk_size(chunkptr ptr) {
        auto sz = get_chunk_size(ptr);
        auto np_chunk = reinterpret_cast<chunkptr>(
            reinterpret_cast<char*>(ptr) + sz);
        return get_chunk_size(np_chunk);
    }

    inline void mem_chunk_validate(chunkptr ptr) noexcept {
        static_assert((ALLOC_ALIGNMENT & ALLOC_ALIGNMENT_MASK) == 0, "Alignment must be a power of two");
        if (
            ptr == nullptr ||
            (reinterpret_cast<std::uintptr_t>(ptr) & ALLOC_ALIGNMENT_MASK) != 0 ||
            (get_chunk_size(ptr) & ALLOC_ALIGNMENT_MASK) != 0 ||
            get_chunk_size(ptr) < MIN_SIZE
        ) [[unlikely]] {
            static constexpr char msg[] = "unaligned chunk: memory corrupted";
            memalloc_fatal(msg, sizeof(msg) - 1);
        }
    }

    /* Validates a free chunk. Aborts the program if memory is deemed corrupted. */
    inline void validate_free_chunk(chunkptr ptr) {
        mem_chunk_validate(ptr);
        auto ptr_size = get_chunk_size(ptr);
        auto next = reinterpret_cast<chunkptr>(
            reinterpret_cast<char*>(ptr) + ptr_size);
        if (
            auto prev_size = prev_chunk_size(next);
            ptr_size != prev_size || ptr != ptr->fd->bk || ptr != ptr->bk->fd
        ) {
            static constexpr char msg[] = "chunk validation failed: memory corrupted";
            memalloc_fatal(msg, sizeof(msg) - 1);
        }
    }

    [[nodiscard]] inline chunkptr split_chunk(chunkptr ptr, SIZET requested) {
        auto sz = get_chunk_size(ptr);
        if (sz - requested < MIN_SIZE) return nullptr;
        auto remainder = reinterpret_cast<chunkptr>(
            reinterpret_cast<char*>(ptr) + requested);
        remainder->mchunk_size = sz - requested;
        set_chunk_size(ptr, requested);
        return remainder;
    }

}
#endif