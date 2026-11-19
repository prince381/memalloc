#ifdef __WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
#include <sys/mman.h>
#endif
#include <atomic>

#include "os_module.hpp"

namespace memalloc {

    constinit static std::atomic<bool> sys_info_initialized{false};
    static SYS_HW_INFO system_info;

    void init_sys_config() noexcept {
        SYS_HW_INFO sys_hw_info{};
#ifdef __WIN32
        SYSTEM_INFO sys_info;
        GetSystemInfo(&sys_info);

        MEMORYSTATUSEX mem_status;
        mem_status.dwLength = sizeof(mem_status);
        GlobalMemoryStatusEx(&mem_status);

        sys_hw_info.nprocs = static_cast<SIZET>(sys_info.dwNumberOfProcessors);
        sys_hw_info.page_size = static_cast<SIZET>(sys_info.dwPageSize);
        sys_hw_info.total_mem = static_cast<SIZET>(mem_status.ullTotalPhys);
        sys_hw_info.avail_mem = static_cast<SIZET>(mem_status.ullAvailPhys);
#else
        const SIZET total_pages = sysconf(_SC_PHYS_PAGES);
        const SIZET avail_pages = sysconf(_SC_AVPHYS_PAGES);

        sys_hw_info.nprocs = static_cast<SIZET>(sysconf(_SC_NPROCESSORS_ONLN));
        sys_hw_info.page_size = static_cast<SIZET>(sysconf(_SC_PAGESIZE));
        sys_hw_info.total_mem = total_pages * sys_hw_info.page_size;
        sys_hw_info.avail_mem = avail_pages * sys_hw_info.page_size;
#endif
        system_info = sys_hw_info;
    }

    SYS_HW_INFO* sys_hw_info() noexcept {
        if (!sys_info_initialized.load(std::memory_order_acquire)) {
            init_sys_config();
            sys_info_initialized.store(true, std::memory_order_release);
        }
        return &system_info;
    }

    [[nodiscard]] void* reserve_mem(SIZET size, const SIZET alignment) noexcept {
        void* raw_ptr;
        SIZET total_reservation = size + alignment;
#ifdef __WIN32
        raw_ptr = VirtualAlloc(nullptr, total_reservation, MEM_RESERVE, PAGE_NOACCESS);
        if (raw_ptr == nullptr) return nullptr;
        auto raw_addr = reinterpret_cast<std::uintptr_t>(raw_ptr);
        std::uintptr_t aligned_addr = (raw_addr + (alignment - 1)) & ~(alignment - 1);
        VirtualFree(raw_ptr, 0, MEM_RELEASE);
        raw_ptr = VirtualAlloc(
            reinterpret_cast<void*>(aligned_addr),
            size,
            MEM_RESERVE,
            PAGE_NOACCESS
        );
#else
        raw_ptr = mmap(
            nullptr,
            total_reservation,
            PROT_NONE,
            MAP_ANONYMOUS | MAP_PRIVATE,
            -1, 0);

        if (raw_ptr == MAP_FAILED) return nullptr;
        auto raw_addr = reinterpret_cast<std::uintptr_t>(raw_ptr);
        std::uintptr_t aligned_addr = (raw_addr + (alignment - 1)) & ~(alignment - 1);

        const auto leading_padding = aligned_addr - raw_addr;
        if (leading_padding) munmap(raw_ptr, leading_padding);
        if (const auto trail_padding = total_reservation - (leading_padding + size))
            munmap(reinterpret_cast<void*>(aligned_addr + size), trail_padding);

        raw_ptr = reinterpret_cast<void*>(aligned_addr);
#endif
        return raw_ptr;
    }

    bool commit_mem(void* ptr, SIZET size) noexcept {
        if (ptr == nullptr) return false;
#ifdef __WIN32
        return VirtualAlloc(ptr, size, MEM_COMMIT, PAGE_READWRITE) != nullptr;
#else
        return mprotect(ptr, size, PROT_READ | PROT_WRITE) == 0;
#endif
    }

    [[nodiscard]] void* reserve_and_commit(const SIZET rsize, const SIZET csize, const SIZET alignment) noexcept
    {
#ifdef __WIN32
        auto ptr = reserve(rsize, alignment);
        if (!ptr) return nullptr;
        return VirtualAlloc(ptr, csize, MEM_COMMIT, PAGE_READWRITE);
#else
        auto ptr = reserve_mem(rsize, alignment);
        if (!ptr) return nullptr;
        if (mprotect(ptr, csize, PROT_READ | PROT_WRITE) != 0) return nullptr;
        return ptr;
#endif
    }

    [[nodiscard]] void* acquire_mem(const SIZET size, const SIZET alignment) noexcept {
        return reserve_and_commit(size, size, alignment);
    }

    bool decommit_mem(void* ptr, SIZET size) noexcept {
        if (ptr == nullptr) return false;
#ifdef __WIN32
        return VirtualFree(ptr, size, MEM_DECOMMIT) != 0;
#else
        if (madvise(ptr, size, MADV_DONTNEED) != 0) return false;
        return mprotect(ptr, size, PROT_NONE) == 0;
#endif
    }

    void release_mem(void* ptr, const SIZET size) noexcept {
        if (!ptr) return;
#ifdef __WIN32
        VirtualFree(ptr, 0, MEM_RELEASE);
#else
        munmap(ptr, size);
#endif
    }

}
