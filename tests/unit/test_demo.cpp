//
// Created by prince-debian on 9/19/26.
//
#include <gtest/gtest.h>
#include <numeric>
#include <print>
#include <string_view>
#include <utility>
#include "memalloc/memalloc.hpp"

TEST(Version, StringIsNotEmpty) {
    EXPECT_FALSE(std::string_view{memalloc::version_string()}.empty());
}

TEST(Version, PackedMatchesString) {
    EXPECT_EQ(memalloc::version(), 100);
    EXPECT_STREQ(memalloc::version_string(), "0.1.0");
}

TEST(AlignUp, AlreadyAlignedSizeUnchanged) {
    EXPECT_EQ(memalloc::alignup(0, 8), 0u);
    EXPECT_EQ(memalloc::alignup(8, 8), 8u);
    EXPECT_EQ(memalloc::alignup(64, 16), 64u);
}

TEST(AlignUp, RoundsToNextMultiple) {
    EXPECT_EQ(memalloc::alignup(1, 8), 8u);
    EXPECT_EQ(memalloc::alignup(9, 8), 16u);
    EXPECT_EQ(memalloc::alignup(17, 16), 32u);
}

class AlignUpParam
    : public testing::TestWithParam<std::pair<std::size_t, std::size_t>> {};

TEST_P(AlignUpParam, ResultIsAMultipleAndNotSmaller) {
    const auto [value, alignment] = GetParam();
    const std::size_t r = memalloc::alignup(value, alignment);
    EXPECT_GE(r, value);              // never shrinks
    EXPECT_EQ(r % alignment, 0u);     // always a multiple
    EXPECT_LT(r - value, alignment);  // rounds up by less than one full step
}

INSTANTIATE_TEST_SUITE_P(
    Common, AlignUpParam,
    testing::Values(
        std::pair<std::size_t, std::size_t>{1, 8},
        std::pair<std::size_t, std::size_t>{7, 8},
        std::pair<std::size_t, std::size_t>{13, 16},
        std::pair<std::size_t, std::size_t>{4095, 4096},
        std::pair<std::size_t, std::size_t>{4096, 4096}
    )
);

TEST(TcacheInit, TcacheInitializedWithKey) {
    auto [key, processors, arenas_by_cores, page_size] =
        memalloc::test_memalloc_global_init();
    std::println(
        "page size: {}\ntcachekey: {}\narenas by cores: {}\nprocessors: {}",
        page_size, key, arenas_by_cores, processors);
    EXPECT_NE(page_size, 0);
    EXPECT_NE(key, 0);
    EXPECT_NE(arenas_by_cores, 0);
    EXPECT_NE(processors, 0);
}