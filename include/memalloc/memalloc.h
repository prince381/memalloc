//
// Created by prince-debian on 9/19/26.
//

#ifndef MEMALLOC_MEMALLOC_H
#define MEMALLOC_MEMALLOC_H

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <random>

namespace memalloc {
    [[nodiscard]] const char* version_string() noexcept;

    [[nodiscard]] int version() noexcept;

    template <typename T,
                typename = std::enable_if_t<std::is_pointer_v<T> || std::is_integral_v<T>>>
    [[nodiscard]] constexpr T alignup(T addr, std::size_t align_sz) noexcept {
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

    using SIZET = size_t;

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
