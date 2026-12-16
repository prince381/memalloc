//
// Created by prince-debian on 12/16/26.
//

#include "memalloc/memalloc.hpp"
#include "memalloc/memalloc.h"

extern "C" void*  memalloc_malloc(size_t size) { return memalloc::malloc(size); }
extern "C" void*  memalloc_calloc(size_t nmemb, size_t size) { return memalloc::calloc(nmemb, size); }
extern "C" void*  memalloc_realloc(void* ptr, size_t size) { return memalloc::realloc(ptr, size); }
extern "C" void   memalloc_free(void* ptr) { memalloc::free(ptr); }
extern "C" void*  memalloc_aligned_alloc(size_t alignment, size_t size)
{
    return memalloc::aligned_alloc(alignment, size);
}
extern "C" void*  memalloc_aligned_realloc(void* ptr, size_t alignment, size_t size)
{
    return memalloc::aligned_realloc(ptr, alignment, size);
}
extern "C" size_t memalloc_usable_size(const void* ptr) { return memalloc::usable_size(ptr); }
extern "C" void   memalloc_set_param(int param, size_t value) { return memalloc::set_param(param, value); }
extern "C" int    memalloc_trim(size_t pad) { return memalloc::trim(pad); }
