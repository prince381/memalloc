#include <cstdlib>
#include <print>
#include "memalloc/memalloc.hpp"

int main() {
    std::println("memalloc {} ready", memalloc::version_string());
    return EXIT_SUCCESS;
}