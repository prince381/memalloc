//
// Created by prince-debian on 9/19/26.
//

#ifndef MEMALLOC_MEMALLOC_H
#define MEMALLOC_MEMALLOC_H

#include <cstddef>
#include <type_traits>

namespace memalloc {
    using SIZET = size_t;

    [[nodiscard]] const char* version_string() noexcept;

    [[nodiscard]] int version() noexcept;

    template <typename T,
                typename = std::enable_if_t<std::is_pointer_v<T> || std::is_integral_v<T>>>
    [[nodiscard]] constexpr T memalloc_alignup(T addr, std::size_t align_sz) noexcept {
        std::uintptr_t raw_addr = 0;

        if constexpr (std::is_pointer_v<T>)
            raw_addr = reinterpret_cast<std::uintptr_t>(addr);
        else
            raw_addr = static_cast<std::uintptr_t>(addr);

        std::uintptr_t aligned = (raw_addr + (align_sz - 1)) & ~(align_sz - 1);

        if constexpr (std::is_pointer_v<T>)
            return reinterpret_cast<T>(aligned);
        else
            return static_cast<T>(aligned);
    }

    inline constexpr int M_ARENA_MAX = 0x1;
    inline constexpr int M_MMAP_THRESHOLD = 0x2;
    inline constexpr int M_PERTURB = 0x3;
    inline constexpr int M_TRIM_THRESHOLD = 0x4;

    void memalloc_ensure_init() noexcept;

    void memalloc_set_param(int, std::size_t) noexcept;

    [[nodiscard]] std::size_t memalloc_usable_size(void*) noexcept;

    [[nodiscard]] void* memalloc_allocate(std::size_t) noexcept;

    [[nodiscard]] void* memalloc_reallocate(void*, std::size_t) noexcept;

    void memalloc_free(const void*) noexcept;

    int memalloc_trim(SIZET) noexcept;

    struct init_state {
        std::uintptr_t key;
        SIZET processors;
        SIZET arenas_by_cores;
        SIZET page_size;
    };

    init_state test_memalloc_global_init() noexcept;

    [[nodiscard]] void* allocate(std::size_t size) noexcept;

    void free(const void* ptr) noexcept;

}

#endif //MEMALLOC_MEMALLOC_H
