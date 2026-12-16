//
// Created by prince-debian on 9/19/26.
//

#ifndef MEMALLOC_MEMALLOC_HPP
#define MEMALLOC_MEMALLOC_HPP

#if defined(_WIN32)
# if defined(MEMALLOC_BUILD)
#   define MEMALLOC_API __declspec(dllexport)
# else
#   define MEMALLOC_API __declspec(dllimport)
# endif
#else
# define MEMALLOC_API __attribute__((visibility("default")))
#endif

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace memalloc {

    inline constexpr int M_ARENA_MAX = 0x1;
    inline constexpr int M_MMAP_THRESHOLD = 0x2;
    inline constexpr int M_PERTURB = 0x3;
    inline constexpr int M_TRIM_THRESHOLD = 0x4;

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

    [[nodiscard]] void* malloc(std::size_t size) noexcept;

    [[nodiscard]] void* calloc(std::size_t nmemb, std::size_t size) noexcept;

    [[nodiscard]] void* realloc(void* ptr, std::size_t new_size) noexcept;

    [[nodiscard]] void* aligned_alloc(std::size_t alignment, std::size_t size) noexcept;

    [[nodiscard]] void* aligned_realloc(void* ptr, std::size_t alignment, std::size_t size) noexcept;

    void free(void* ptr) noexcept;

    [[nodiscard]] std::size_t usable_size(const void* ptr) noexcept;

    void set_param(int param, std::size_t value) noexcept;

    int trim(std::size_t pad) noexcept;

    [[nodiscard]] const char* version_string() noexcept;

    [[nodiscard]] int version() noexcept;

}

#endif //MEMALLOC_MEMALLOC_HPP
