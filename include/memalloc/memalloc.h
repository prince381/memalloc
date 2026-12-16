//
// Created by prince-debian on 12/16/26.
//

#ifndef MEMALLOC_H
#define MEMALLOC_H

#include <stddef.h>

#if defined(_WIN32)
# if defined(MEMALLOC_BUILD)
#   define MEMALLOC_API __declspec(dllexport)
# else
#   define MEMALLOC_API __declspec(dllimport)
# endif
#else
# define MEMALLOC_API __attribute__((visibility("default")))
#endif

#define M_ARENA_MAX         0x1
#define M_MMAP_THRESHOLD    0x2
#define M_PERTURB           0x3
#define M_TRIM_THRESHOLD    0x4

#ifdef __cplusplus
extern "C" {
#endif

MEMALLOC_API void*  memalloc_malloc(size_t size);
MEMALLOC_API void*  memalloc_calloc(size_t nmemb, size_t size);
MEMALLOC_API void*  memalloc_realloc(void* ptr, size_t size);
MEMALLOC_API void   memalloc_free(void* ptr);
MEMALLOC_API void*  memalloc_aligned_alloc(size_t alignment, size_t size);
MEMALLOC_API void*  memalloc_aligned_realloc(void* ptr, size_t alignment, size_t size);
MEMALLOC_API size_t memalloc_usable_size(const void* ptr);
MEMALLOC_API void   memalloc_set_param(int param, size_t value);
MEMALLOC_API int    memalloc_trim(size_t pad);

#ifdef __cplusplus
}
#endif

#endif //MEMALLOC_H