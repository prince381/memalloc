#include <cstdlib>
#include <print>
#include "memalloc/memalloc.h"

int main() {
    std::println("memalloc {} ready", memalloc::version_string());
    return EXIT_SUCCESS;
}