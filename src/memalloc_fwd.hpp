#ifndef MEMALLOC_FWD_HPP
#define MEMALLOC_FWD_HPP

/*
    Bin Indexing:

    Bins for sizes < MIN_LARGE_SIZE bytes (smallbins) contain chunks of all the same size,
    spaced SMALLBIN_WIDTH bytes apart. On a 64-bit machine (target system) there are 62
    smallbins occupying indices 2-63. Bin 0 does not exist and Bin 1 is used as unsorted bin.

    Larger bins are approximately logarithmically spaced:

    -------------------------------------------------------------------------
    Tier           Width (bytes)        Bin indices    Size range (bytes)
    -------------------------------------------------------------------------
    32 bins              64             64–95          [1024, 3072)
    16 bins             512             96–111         [3072, 11264)
    8 bins             4096             112–119        [11264, 44032)
    4 bins            32768             120–123        [44032, 175104)
    2 bins           262144             124–125        [175104, 699392)
    1 bin          what's left          126            [699392, ∞)
    -------------------------------------------------------------------------

    The size range for each tier is a half-open interval. It includes its low end and
    excludes its high end. For example, if the MIN_LARGE_SIZE on a 64-bit machine is
    1024 bytes, the first 32 bins (64-byte spaced) will have a size range from
    1024 to 3071, hence [1024, 3072). 3072 becomes the starting size for the next tier
    (16 bins, 512-byte spaced).

    Given a size sz >= MIN_LARGE_SIZE, we need to detect the tier it falls in and the
    bin index within that tier. For this, we need the tier boundaries, the starting size
    and the width. A tier starts at S bytes, has bins of width W = 2^k, and its first bin
    index is B. A size sz in that tier is (sz - S) bytes past the start. How many whole bins
    is that past the start? (sz - S) / W. So the bin index is B + (sz - S) / W, and since W
    is a power of 2, the division is exactly (sz - S) >> k.

    The bins top out around 1MB because we expect to service large requests via mmap.
*/

#include <cstddef>
#include <cstdlib>
#include <chrono>
#include <atomic>
#include <mutex>
#include <new>
#include <type_traits>

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
        #define NOMINMAX
    #endif
    #include <windows.h>
    #include <bcrypt.h>
    #pragma comment(lib, "bcrypt.lib")
#else
    #include <unistd.h>
    #include <sys/random.h>
#endif

#if defined(_MSC_VER)
    #include <intrin.h>
#endif

#if defined(_MSC_VER)
    #define FORCE_INLINE __forceinline
    #define NO_INLINE    __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
    #define FORCE_INLINE __attribute__((always_inline)) inline
    #define NO_INLINE    __attribute__((noinline))
#else
    #define FORCE_INLINE inline
    #define NO_INLINE
#endif


namespace memalloc {

    using SIZET = std::size_t;
    using UINT8 = std::uint8_t;
    using UINT16 = std::uint16_t;
    using UINT = std::uint32_t;
    using UINT64 = std::uint64_t;

#ifdef __cpp_lib_hardware_interference_size
    inline constexpr SIZET CACHE_LINE_SIZE = std::hardware_destructive_interference_size;
#else
    inline constexpr SIZET CACHE_LINE_SIZE = 64;
#endif

    struct mem_chunk;
    using chunkptr = mem_chunk*;
    using binptr = mem_chunk*;

    inline constexpr SIZET PTR_SIZE = sizeof(void*);
    inline constexpr SIZET MAX_REQUEST = PTRDIFF_MAX;
    inline constexpr SIZET MIN_PAGE_SIZE = 4096UL;
    inline constexpr SIZET MAX_ALIGN = 8192UL;
    inline constexpr SIZET ALLOC_ALIGNMENT =
        alignof(std::max_align_t) == 16 ? alignof(std::max_align_t) : 2 * alignof(std::max_align_t);
    inline constexpr SIZET ALLOC_ALIGNMENT_MASK = ALLOC_ALIGNMENT - 1;
    inline constexpr SIZET CHUNK_MEM_OFFSET = 2 * sizeof(SIZET);
    inline constexpr SIZET CHUNK_HDR_SIZE = 2 * sizeof(SIZET);
    inline constexpr SIZET MIN_CHUNK_SIZE = (2 * sizeof(SIZET)) + (2 * sizeof(chunkptr));
    inline constexpr SIZET MIN_SIZE = (
        MIN_CHUNK_SIZE + ALLOC_ALIGNMENT_MASK) & ~ALLOC_ALIGNMENT_MASK;

    inline constexpr UINT NBINS = 128;
    inline constexpr UINT NUM_SMALL_BINS = 64;
    inline constexpr SIZET SMALL_BIN_WIDTH = ALLOC_ALIGNMENT;
    inline constexpr UINT BINMAP_SIZE = 4;
    inline constexpr SIZET MIN_LARGE_SIZE = NUM_SMALL_BINS * SMALL_BIN_WIDTH;
    inline constexpr SIZET TIER_START_64 = MIN_LARGE_SIZE;
    inline constexpr SIZET TIER_START_512 = TIER_START_64 + (32 << 6);
    inline constexpr SIZET TIER_START_4KB = TIER_START_512 + (16 << 9);
    inline constexpr SIZET TIER_START_32KB = TIER_START_4KB + (8 << 12);
    inline constexpr SIZET TIER_START_256KB = TIER_START_32KB + (4 << 15);
    inline constexpr SIZET TIER_END_256KB = TIER_START_256KB + (2 << 18);

    inline constexpr SIZET ARENA_TOP_SIZE = 128 * 1024UL;
    inline constexpr SIZET DEFAULT_TOP_PAD = 64 * 1024UL;
    inline constexpr SIZET DEFAULT_TOP_TRIM_THRESHOLD = ARENA_TOP_SIZE;
    inline constexpr SIZET DEFAULT_N_MMAPS_MAX = 65536UL;
    inline constexpr SIZET MMAP_THRESHOLD_MIN = 128 * 1024UL;
    inline constexpr SIZET MMAP_THRESHOLD_MAX = 32 * 1024 * 1024UL;
    inline constexpr SIZET DEFAULT_MAX_ARENAS = 64;
    inline constexpr SIZET MAX_ARENA_HEAP_SIZE = 256 * 1024 * 1024UL;
    inline constexpr SIZET HEAP_ALIGNMENT = MAX_ARENA_HEAP_SIZE;

    template <typename T, typename = std::enable_if_t<std::is_integral_v<T>>>
    T max(const T& a, const T& b) {
        return a > b ? a : b;
    }

    template <typename T, typename = std::enable_if_t<std::is_integral_v<T>>>
    T min(const T& a, const T& b) {
        return a < b ? a : b;
    }

    inline bool mul_overflow(std::size_t a, std::size_t b, std::size_t* out) noexcept {
#if defined(__GNUC__) || defined(__clang__)
        return __builtin_mul_overflow(a, b, out);
#else
        *out = a * b;
        return a != 0 && *out / a != b;
#endif
    }

    inline bool add_overflow(std::size_t a, std::size_t b, std::size_t* out) noexcept {
#if defined(__GNUC__) || defined(__clang__)
        return __builtin_add_overflow(a, b, out);
#else
        *out = a + b;
        return a != 0 && *out < a;
#endif
    }

    inline bool valid_alignment(std::size_t a) noexcept {
        return a != 0 && (a & (a - 1)) == 0 && a <= MAX_ALIGN;
    }

    [[noreturn]] inline void memalloc_fatal_abort() noexcept {
#if defined(_MSC_VER)
        __fastfail(7);
#elif defined(__GNUC__) || defined(__clang__)
        __builtin_trap();
#else
        volatile int* crash = nullptr;
        *crash = 0;
        while (true) {};
#endif
    }

    [[noreturn]] inline void memalloc_fatal(const char* msg, SIZET len) noexcept {
#if defined(_WIN32)
        HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
        if (h && h != INVALID_HANDLE_VALUE) {
            while (len > 0) {
                DWORD chunk = (len > 0xFFFFFFFFu) ? 0xFFFFFFFFu : static_cast<DWORD>(len);
                DWORD written = 0;
                if (!WriteFile(h, msg, chunk, &written, nullptr) || written == 0) break;
                msg += written;
                len -= written;
            }
        }
#else
        while (len > 0) {
            auto n = write(STDOUT_FILENO, msg, len);
            if (n <= 0) break;
            msg += n;
            len -= static_cast<SIZET>(n);
        }
#endif
        memalloc_fatal_abort();
    }

    inline void memalloc_print(const char* msg, SIZET len) noexcept {
#if defined(_WIN32)
        HANDLE h = GetStdHandle(STD_OUT_HANDLE);
        if (h && h != INVALID_HANDLE_VALUE) {
            while (len > 0) {
                DWORD chunk = (len > 0xFFFFFFFFu) ? 0xFFFFFFFFu : static_cast<DWORD>(len);
                DWORD written = 0;
                if (!WriteFile(h, msg, chunk, &written, nullptr) || written == 0) break;
                msg += written;
                len -= written;
            }
        }
#else
        while (len > 0) {
            auto n = write(STDOUT_FILENO, msg, len);
            if (n <= 0) break;
            msg += n;
            len -= static_cast<SIZET>(n);
        }
#endif
    }

    /* Weak, malloc-free fallback. Used ONLY if the OS RNG is unavailable.
    Mixes a high-resolution clock with two ASLR-randomised addresses,
    then avalanches the bits (splitmix64-style) so they spread.
    */
    [[nodiscard]] inline std::uintptr_t entropy_fallback() noexcept {
        std::uintptr_t x = 0;
        x ^= static_cast<std::uintptr_t>(
            std::chrono::high_resolution_clock::now().time_since_epoch().count());
        int local = 0;
        x ^= reinterpret_cast<std::uintptr_t>(&local);            // stack address
        x ^= reinterpret_cast<std::uintptr_t>(&entropy_fallback); // code address
        x += 0x9E3779B97F4A7C15ull;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
        x ^= (x >> 31);
        return x;
    }

    [[nodiscard]] inline std::uintptr_t generate_key() noexcept {
        std::uintptr_t key = 0;
        bool ok = false;
#if defined(_WIN32)
        ok = (BCryptGenRadom(nullptr,
                            reinterpret_cast<PUCHAR>(&key),
                            sizeof(key),
                            BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0);
#elif defined(__APPLE__)
        arc4random(&key, sizeof(key));
        ok = true;
#else
        const ssize_t n = getrandom(&key, sizeof(key), GRND_NONBLOCK);
        ok = (n == static_cast<ssize_t>(sizeof(key)));
#endif
        if (!ok) key = entropy_fallback();
        if (key == 0) key = 0x9E3779B97F4A7C15ull;
        return key;
    }

    struct arena {
        std::uintptr_t _key;

        std::mutex arena_lock;

        /* Bins packed */
        binptr bins[(NBINS * 2) - 4];

        /* Bitmap of bins */
        UINT binmap[BINMAP_SIZE];

        /* The base of the topmost chunk (Wilderness).
        This is the contiguous heap of memory used by this arena.
        Grows as we request more heap memory from this arena and can also shrink
        when we free up heap memory.
        */
        chunkptr top;

        /* The start of this arena's heap memory. Stays the same throughout the
        lifetime of this arena. This is equal to arena.top at the initialization of this heap.
        */
        chunkptr heap_start;

        /* The remainder from the most recent split of a small request */
        chunkptr last_split_remainder;

        /* Memory allocated from the system in this arena */
        SIZET system_mem;
        SIZET max_system_mem;

        /* Linked list of arenas */
        arena* next;

        /* Linked list of free arenas */
        arena* next_free;

        /* Number of threads attached to this arena. */
        UINT attached_threads;
    };

    struct alloc_params {
        /*============= Tunable parameters =================*/

        /* Top chunk (wilderness) trim threshold */
        alignas(CACHE_LINE_SIZE) std::atomic<SIZET> top_trim_threshold{DEFAULT_TOP_TRIM_THRESHOLD};

        /* Minimum allocation request serviced with mmap. */
        alignas(CACHE_LINE_SIZE) std::atomic<SIZET> mmap_threshold{MMAP_THRESHOLD_MIN};

        /* Number of mmaped regions that are live now. */
        alignas(CACHE_LINE_SIZE) std::atomic<UINT> n_mmaps{0};

        /* A latch: set once the user manually sets mmap_threshold, which
        disables the adaptive floating behavior. Manual overrides means
        "stop learning from frees".
        */
        std::atomic<bool> no_dynamic_mmap_threshold = false;

        /* Hard cap on the number of arenas the process can create. */
        std::atomic<UINT> arena_max{DEFAULT_MAX_ARENAS};

        /* A latch: set once the user manually sets arena_max.
        Creating arenas for new threads will depend on arena_max threshold
        and not arena_soft.
        */
        std::atomic<bool> us_arena_max = false;

        /* Perturb byte: non-zero poison byte used to fill the user payload memory
        after allocation and right before freeing
        */
        UINT8 perturb_byte{0};

        /*============= Read-only parameters =================*/

        /* Top chunk padding (extra bytes requested) each time heap grows
        to avoid growing the top chunk too often.
        */
        SIZET top_pad{DEFAULT_TOP_PAD};
        /* Cap on live mmap regions. The ceiling n_mmaps can reach.
        Checked before servicing a request via mmap.
        */
        UINT n_mmaps_max{DEFAULT_N_MMAPS_MAX};
        /* Default arena count tied to the number of cores, past which new threads
        start sharing arenas instead of creating new ones:
        min(max(8, n_arenas_from_cores), arena_max)
        */
        UINT arena_soft{DEFAULT_MAX_ARENAS};
    };

    struct alloc_stats {
        /* The most regions ever live simultaneously since the start of a process. */
        UINT max_n_mmaps{0};

        /* Current total bytes in mmapped regions. */
        SIZET mmapped_mem{0};

        /* High-water mark of mmapped bytes. The highest mmapped_mem has ever reached
        since the start of a process.
        */
        SIZET max_mmaped_mem{0};
    };

}

#endif