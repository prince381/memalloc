#ifndef ARENA_HPP
#define ARENA_HPP

#include "memalloc_fwd.hpp"
#include "tcache.hpp"

namespace memalloc {

    void init_thread_exit_arena_detacher_hook() noexcept;

    void init_main_arena();

    [[nodiscard]] arena* get_main_arena() noexcept;

    [[nodiscard]] arena* get_thread_arena() noexcept;

    [[nodiscard]] bool is_main_arena(const arena*) noexcept;

    void bind_tcache(tcache_perthread* tcache) noexcept;

    [[nodiscard]] chunkptr arena_allocate_chunk(SIZET, tcache_perthread*, const alloc_params*) noexcept;

    [[nodiscard]] bool grow_chunk_in_place(chunkptr, SIZET) noexcept;

    void arena_deallocate_chunk(chunkptr, const alloc_params*) noexcept;

    int per_arena_heap_trim(SIZET) noexcept;

}

#endif