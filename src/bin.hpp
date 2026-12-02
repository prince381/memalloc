#ifndef MEMALLOC_BIN_HPP
#define MEMALLOC_BIN_HPP

#include "memalloc_fwd.hpp"
#include "chunk.hpp"
#include "tcache.hpp"

namespace memalloc {

    [[nodiscard]] constexpr bool in_smallbin_range(const SIZET sz) { return sz < MIN_LARGE_SIZE; }

    [[nodiscard]] constexpr UINT smallbin_index(const SIZET sz) { return sz >> SMALL_BIN_WIDTH; }

    [[nodiscard]] constexpr UINT largebin_index(const SIZET sz) {
        return (
            sz < TIER_START_512 ? 48 + (sz >> 6) :
            sz < TIER_START_4KB ? 90 + (sz >> 9) :
            sz < TIER_START_32KB ? 110 + (sz >> 12) :
            sz < TIER_START_256KB ? 119 + (sz >> 15) :
            sz < TIER_END_256KB ? 124 + (sz >> 18) : 126
        );
    }

    [[nodiscard]] constexpr UINT bin_index(const SIZET sz) {
        return in_smallbin_range(sz) ? smallbin_index(sz) : largebin_index(sz);
    }

    /*  arena->bins => chunkptr bins[(NBINS * 2) - 4] as defined in arena.hpp
        returns bin at index idx. bin_at(0) does not exist
    */
    [[nodiscard]] inline binptr bin_at(arena* ar, const UINT bin_idx) {
        auto bin = reinterpret_cast<char*>(&(ar->bins[(bin_idx - 1) * 2]));
        return reinterpret_cast<binptr>(bin - offsetof(mem_chunk, fd));
    }

    [[nodiscard]] inline binptr next_bin(binptr bin) {
        constexpr auto bin_header_size = sizeof(binptr) << 1;
        return reinterpret_cast<binptr>(
                reinterpret_cast<char*>(bin) + bin_header_size);
    }

    inline void init_bins(arena* ar) {
        for (UINT i = 1; i < NBINS; ++i) {
            binptr bin = bin_at(ar, i);
            bin->fd = bin->bk = bin;
        }
    }

    /*
        We use bitmap to determine whether a bin has chunks or not. The binmap array
        in the arena struct is an array of unsigned integers where each bit represents
        the state of a bin whether it's empty or not.

        Note: arena->binmap => UINT binmap[BINMAP_SIZE] as defined in arena.cpp
    */

    [[nodiscard]] inline bool bin_has_chunks(const arena* ar, const UINT bin_idx) {
        UINT binmap_idx = bin_idx / 32;
        UINT bit_idx = bin_idx % 32;
        return (ar->binmap[binmap_idx] & (1 << bit_idx)) != 0;
    }

    inline void set_bin_index_bit(arena* ar, const UINT bin_idx) {
        UINT binmap_idx = bin_idx / 32;
        UINT bit_idx = bin_idx % 32;
        ar->binmap[binmap_idx] |= 1 << bit_idx;
    }

    inline void clear_bin_index_bit(arena* ar, const UINT bin_idx) {
        UINT binmap_idx = bin_idx / 32;
        UINT bit_idx = bin_idx % 32;
        ar->binmap[binmap_idx] &= ~(1 << bit_idx);
    }

    inline void unlink_chunk_from_freelist(chunkptr ptr) {
        validate_free_chunk(ptr);
        ptr->bk->fd = ptr->fd;
        ptr->fd->bk = ptr->bk;

        if (!in_smallbin_range(get_chunk_size(ptr)) && ptr->fd_nextsize != nullptr) {
            if (ptr->fd_nextsize->bk_nextsize != ptr || ptr->bk_nextsize->fd_nextsize != ptr) {
                static constexpr char msg[] = "large bin's doubly-linked free list corrupted";
                memalloc_fatal(msg, sizeof(msg) - 1);
            }

            // if there's at least one chunk next to ptr with the same size
            if (ptr->fd->fd_nextsize == nullptr) {
                if (ptr->fd_nextsize == ptr) {
                    // ptr is the only unique size in the bin
                    // so its fd_nextsize = bk_nextsize = ptr
                    ptr->fd->fd_nextsize = ptr->fd;
                    ptr->fd->bk_nextsize = ptr->fd;
                } else {
                    ptr->fd->fd_nextsize = ptr->fd_nextsize;
                    ptr->fd->bk_nextsize = ptr->bk_nextsize;
                    ptr->bk_nextsize->fd_nextsize = ptr->fd;
                    ptr->fd_nextsize->bk_nextsize = ptr->fd;
                }
            } else {
                ptr->fd_nextsize->bk_nextsize = ptr->bk_nextsize;
                ptr->bk_nextsize->fd_nextsize = ptr->fd_nextsize;
            }
        }
    }

    [[nodiscard]] inline chunkptr merge_prev_free_chunk(chunkptr ptr) {
        auto prev = prev_free_chunk(ptr);
        if (prev == nullptr) return ptr;
        unlink_chunk_from_freelist(prev);
        auto size = get_chunk_size(prev) + get_chunk_size(ptr);
        set_chunk_size(prev, size);
        return prev;
    }

    [[nodiscard]] inline chunkptr merge_next_free_chunk(chunkptr ptr) {
        auto next = next_free_chunk(ptr);
        if (next == nullptr) return ptr;
        unlink_chunk_from_freelist(next);
        auto size = get_chunk_size(next) + get_chunk_size(ptr);
        set_chunk_size(ptr, size);
        return ptr;
    }

    inline void chunk_to_smallbin(arena* ar, chunkptr ptr) {
        auto ptr_size = get_chunk_size(ptr);
        auto bin_idx = bin_index(ptr_size);
        binptr bin = bin_at(ar, bin_idx);

        if (bin->fd == bin) {
            bin->fd = bin->bk = ptr;
            ptr->fd = ptr->bk = bin;
            set_bin_index_bit(ar, bin_idx);
            return;
        }

        ptr->fd = bin->fd;
        bin->fd->bk = ptr;
        ptr->bk = bin;
        bin->fd = ptr;
    }

    inline void chunk_to_largebin(arena* ar, chunkptr ptr) {
        auto ptr_size = get_chunk_size(ptr);
        auto bin_idx = bin_index(ptr_size);
        binptr bin = bin_at(ar, bin_idx);

        if (bin->fd == bin) {
            bin->fd = bin->bk = ptr;
            ptr->fd = ptr->bk = bin;
            ptr->fd_nextsize = ptr->bk_nextsize = ptr;
            set_bin_index_bit(ar, bin_idx);
            return;
        }

        if (ptr_size < get_chunk_size(bin->bk)) {
            // plain ring connection between the old smallest and ptr (new smallest)
            ptr->bk = bin->bk;
            bin->bk->fd = ptr;
            // nextsize ring connection between the old smallest and ptr (new smallest)
            ptr->bk_nextsize = bin->fd->bk_nextsize;
            bin->fd->bk_nextsize->fd_nextsize = ptr;
            // nextsize ring connection between the largest chunk and ptr
            ptr->fd_nextsize = bin->fd;
            bin->fd->bk_nextsize = ptr;
            // close circular plain ring
            bin->bk = ptr;
            ptr->fd = bin;
        }
        else {
            auto current = bin->fd;
            auto current_size = get_chunk_size(current);

            while (ptr_size < current_size) {
                current = current->fd_nextsize;
                current_size = get_chunk_size(current);
            }

            if (ptr_size == current_size) {
                ptr->fd = current->fd;
                current->fd->bk = ptr;
                ptr->bk = current;
                current->fd = ptr;
                ptr->fd_nextsize = ptr->bk_nextsize = nullptr;
            } else {
                // plain & nextsize backward ring connection between ptr and the
                // upper distinct-sized chunk
                ptr->bk = current->bk;
                current->bk->fd = ptr;
                ptr->bk_nextsize = current->bk_nextsize;
                current->bk_nextsize->fd_nextsize = ptr;
                // plain & nextsize forward ring connection between ptr and the
                // next distinct-sized chunk
                ptr->fd = current;
                ptr->fd_nextsize = current;
                current->bk = ptr;
                current->bk_nextsize = ptr;
            }
        }
    }

    // move chunks from unsorted bin into their respective bins
    inline void sort_to_bin(arena* ar, chunkptr ptr) {
        validate_free_chunk(ptr);
        if (auto ptr_size = get_chunk_size(ptr); in_smallbin_range(ptr_size))
            chunk_to_smallbin(ar, ptr);
        else
            chunk_to_largebin(ar, ptr);
    }

    /* Check unsorted bin for exact size while sorting
       other sizes into their appropriate bins
    */
    [[nodiscard]] inline chunkptr get_from_unsortedbin(arena* ar, const SIZET sz) {
        auto unsortedbin = bin_at(ar, 1);
        auto next_chunk = unsortedbin->fd;
        while (next_chunk != unsortedbin) {
            next_chunk->bk->fd = next_chunk->fd;
            next_chunk->fd->bk = next_chunk->bk;
            auto current_chunk = next_chunk;
            next_chunk = next_chunk->fd;

            if (sz == get_chunk_size(current_chunk)) return current_chunk;
            sort_to_bin(ar, current_chunk);
        }
        // no candidate available
        return nullptr;
    }

    [[nodiscard]] inline chunkptr search_nextbins(arena* ar, const UINT start_idx) {
        bool is_smallsize = start_idx < NUM_SMALL_BINS;
        chunkptr candidate = nullptr;
        auto bin_idx = start_idx;

        do {
            bin_idx = is_smallsize && bin_idx == start_idx ? bin_idx + 2 : bin_idx + 1;
            if (!bin_has_chunks(ar, bin_idx)) continue;
            const auto bin = bin_at(ar, bin_idx);
            candidate = bin->bk;
        } while (!candidate && bin_idx < NBINS - 2);

        if (!candidate) return nullptr;

        unlink_chunk_from_freelist(candidate);
        return candidate;
    }

    // take from small bins
    [[nodiscard]] inline chunkptr exact_size_chunk(arena* ar, const SIZET sz, tcache_perthread* tcache) {
        auto bin_idx = bin_index(sz);
        if (bin_has_chunks(ar, bin_idx)) {
            auto bin = bin_at(ar, bin_idx);
            auto chunk = bin->bk;
            unlink_chunk_from_freelist(chunk);
            set_next_chunk_prev_inuse(chunk);
            // Fill tcache while we're here
            int refill_count = TCACHE_FILL_COUNT - 1;
            auto current_chunk = bin->bk;
            while (current_chunk != bin && refill_count > 0) {
                auto next_chunk = current_chunk->bk;
                if (tcache->is_full(sz)) break;
                unlink_chunk_from_freelist(current_chunk);
                tcache->push(current_chunk);
                current_chunk = next_chunk;
                refill_count--;
            }
            return chunk;
        }

        if (ar->last_split_remainder) {
            auto last_remainder = ar->last_split_remainder;
            if (
                auto remainder_size = get_chunk_size(last_remainder);
                sz == remainder_size || remainder_size - sz >= MIN_SIZE
            ) {
                if (sz == remainder_size) {
                    ar->last_split_remainder = nullptr;
                    set_next_chunk_prev_inuse(last_remainder);
                    return last_remainder;
                }
                auto new_remainder = split_chunk(last_remainder, sz);
                set_prev_inuse(new_remainder);
                ar->last_split_remainder = new_remainder;
                return last_remainder;
            }
        }

        auto chunk = get_from_unsortedbin(ar, sz);
        if (chunk != nullptr) {
            set_next_chunk_prev_inuse(chunk);
            return chunk;
        }

        // search larger (small) bins
        chunk = search_nextbins(ar, bin_idx);
        if (chunk == nullptr) return nullptr;

        if (auto remainder = split_chunk(chunk, sz)) {
            set_prev_inuse(remainder);
            ar->last_split_remainder = remainder;
        } else set_next_chunk_prev_inuse(chunk);

        return chunk;
    }

    // take from large bins
    [[nodiscard]] inline chunkptr large_size_chunk(arena* ar, const SIZET sz) {
        auto chunk = get_from_unsortedbin(ar, sz);
        if (chunk != nullptr) {
            set_next_chunk_prev_inuse(chunk);
            return chunk;
        }

        if (auto bin_idx = bin_index(sz); !bin_has_chunks(ar, bin_idx)) {
            chunk = search_nextbins(ar, bin_idx);
            if (!chunk) return nullptr;
        } else {
            chunk = bin_at(ar, bin_idx)->fd;
            auto current_chunk = chunk;
            while (sz < get_chunk_size(current_chunk)) {
                current_chunk = current_chunk->fd_nextsize;
                if (current_chunk == chunk) {
                    chunk = current_chunk->bk_nextsize;
                    break;
                }
            }
            unlink_chunk_from_freelist(chunk);
        }

        if (get_chunk_size(chunk) - sz >= MIN_SIZE) {
            auto remainder = split_chunk(chunk, sz);
            set_prev_inuse(remainder);
            if (ar->last_split_remainder) {
                auto unsortedbin = bin_at(ar, 1);
                unsortedbin->fd->bk = ar->last_split_remainder;
                ar->last_split_remainder->fd = unsortedbin->fd;
                ar->last_split_remainder->bk = unsortedbin;
                unsortedbin->fd = ar->last_split_remainder;
            }
            ar->last_split_remainder = remainder;
        } else set_next_chunk_prev_inuse(chunk);

        return chunk;
    }

}

#endif