#ifndef OS_MODULE_HPP
#define OS_MODULE_HPP

#include "memalloc_fwd.hpp"

namespace memalloc {

    struct SYS_HW_INFO {
        SIZET nprocs;
        SIZET page_size;
        SIZET total_mem;
        SIZET avail_mem;
    };

    void init_sys_config() noexcept;

    SYS_HW_INFO* sys_hw_info() noexcept;

    [[nodiscard]] void* reserve_mem(SIZET, SIZET) noexcept;

    bool commit_mem(void*, SIZET) noexcept;

    [[nodiscard]] void* reserve_and_commit(SIZET, SIZET, SIZET) noexcept;

    [[nodiscard]] void* acquire_mem(SIZET, SIZET) noexcept;

    bool decommit_mem(void*, SIZET) noexcept;

    void release_mem(void*, SIZET) noexcept;

}

#endif