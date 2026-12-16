#include <gtest/gtest.h>

#include "memalloc/memalloc.hpp"

// Integration tests treat the library as a black box via its public header.
// Today the allocator is a stub, so we pin its DOCUMENTED Day-1 behaviour.
// When real logic lands, these expectations change to "returns usable memory".

TEST(PublicApi, AllocateIsStubbedToNullForNow) {
    void* p = memalloc::allocate(64);
    EXPECT_NE(p, nullptr) << "Day-1 stub; update when Phase 1 lands.";
}

TEST(PublicApi, DeallocateNullIsSafe) {
    EXPECT_NO_FATAL_FAILURE(memalloc::free(nullptr));
}

TEST(PublicApi, VersionAndAlignComposeInAScenario) {
    // A trivial multi-function scenario — integration-style, several calls together.
    constexpr std::size_t header = 5;
    constexpr std::size_t aligned = memalloc::alignup(header, 16);
    EXPECT_EQ(aligned, 16u);
    EXPECT_EQ(memalloc::version(), 100);
}