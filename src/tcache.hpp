//
// Created by prince-debian on 11/16/26.
//
#ifndef APP_TCACHE_H
#define APP_TCACHE_H

#include "memalloc_fwd.hpp"
#include "chunk.hpp"

namespace memalloc {

    inline constexpr UINT TCACHE_SMALL_BINS = 62;
    inline constexpr UINT TCACHE_FILL_COUNT = 16;
    inline constexpr SIZET TCACHE_MAX_SMALL_SIZE = MIN_SIZE + (TCACHE_SMALL_BINS - 1) * SMALL_BIN_WIDTH;

    struct tcache_entry {
        tcache_entry* next;
        std::uintptr_t key;
    };

    struct tcache_perthread {
        UINT counts[TCACHE_SMALL_BINS] = {};
        tcache_entry* entries[TCACHE_SMALL_BINS] = {nullptr};
        std::uintptr_t _tcache_key = 0;
        bool initialized = false;

        void init() {
            if ((_tcache_key = generate_key()) != 0)
                initialized = true;
        }

        static UINT csize2tidx(SIZET sz) noexcept {
            sz = max(sz, MIN_SIZE);
            return static_cast<UINT>((sz - MIN_SIZE) / SMALL_BIN_WIDTH);
        }

        [[nodiscard]] static tcache_entry* reveal_next(tcache_entry* entry) noexcept {
            if (entry == nullptr || entry->next == nullptr) return nullptr;
            auto L = reinterpret_cast<std::uintptr_t>(&entry->next) >> 12;
            auto next_entry = reinterpret_cast<tcache_entry*>(
                reinterpret_cast<std::uintptr_t>(entry->next) ^ L);
            return next_entry;
        }

        [[nodiscard]] bool empty_bin(SIZET size) const noexcept {
            auto idx = csize2tidx(size);
            return entries[idx] == nullptr;
        }

        [[nodiscard]] void* pop(SIZET size) noexcept {
            if (!initialized) init();
            auto idx = csize2tidx(size);
            if (entries[idx] == nullptr) return nullptr;
            auto entry = entries[idx];
            auto next_entry = reveal_next(entry);
            if (next_entry) {
                auto ptr = reinterpret_cast<chunkptr>(
                    reinterpret_cast<char*>(next_entry) - CHUNK_MEM_OFFSET);
                mem_chunk_validate(ptr);
            }
            entry->key = 0;
            entry->next = nullptr;
            counts[idx]--;
            entries[idx] = next_entry;
            return entry;
        }

        [[nodiscard]] bool is_full(SIZET size) const noexcept {
            auto idx = csize2tidx(size);
            return entries[idx] != nullptr && counts[idx] == TCACHE_FILL_COUNT;
        }

        void double_free_abort(void* ptr) noexcept {
            if (!initialized) init();
            auto size = get_chunk_size(mem2chunk(ptr));
            if (
                auto entry = static_cast<tcache_entry*>(ptr);
                entry->key == _tcache_key && entries[csize2tidx(size)]
            ) {
                auto current_entry = entries[csize2tidx(size)];
                while (current_entry) {
                    if (entry == current_entry) {
                        static constexpr char msg[] = "attempted double free: aborting program...";
                        memalloc_fatal(msg, sizeof(msg) - 1);
                    }
                    current_entry = reveal_next(current_entry);
                }
            }
        }

        /* Assumes chunk is non-null, aligned, and cache has available slots.
        Always check that is_full returns false before using this function.
        */
        void push(chunkptr ptr) noexcept {
            if (!initialized) init();
            auto csize = get_chunk_size(ptr);
            auto idx = csize2tidx(csize);
            auto new_entry = reinterpret_cast<tcache_entry*>(
                reinterpret_cast<char*>(ptr) + CHUNK_MEM_OFFSET);
            if (entries[idx]) {
                auto L = reinterpret_cast<std::uintptr_t>(&new_entry->next) >> 12;
                auto scrambled_next = L ^ reinterpret_cast<std::uintptr_t>(entries[idx]);
                new_entry->next = reinterpret_cast<tcache_entry*>(scrambled_next);
            } else {
                new_entry->next = nullptr;
            }
            new_entry->key =  _tcache_key;
            entries[idx] = new_entry;
            counts[idx]++;
        }
    };

}

#endif //APP_TCACHE_H