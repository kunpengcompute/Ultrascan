/* Copyright (c) 2026, Huawei Technologies Co., Ltd. */

#include "config.h"
#include "fat_database.h"
#include "nfa/accel.h"
#include "rose/rose_build_engine_blob.h"
#include "gtest/gtest.h"

#include <array>

using namespace ue2;

TEST(AccelBounds, EndAndPenaltyBoundaries) {
    const std::array<u8, 96> data = {};
    struct Case {
        size_t position, end, previous, expected;
    };
    const Case cases[] = {
        {0, 96, 0, 32}, {3, 96, 0, 35}, {4, 96, 0, 12},
        {0, 48, 0, 48}, {0, 49, 0, 32},
        {70, 96, 0, 78}, {72, 96, 0, 96}, {73, 96, 0, 96},
        {95, 96, 95, 96}, {96, 96, 96, 96},
        {0, 96, 96, 32}, {0, 0, 0, 0}, {0, 8, 0, 8}
    };
    for (const auto &c : cases) {
        SCOPED_TRACE(::testing::Message() << c.position << "," << c.end
                                         << "," << c.previous);
        EXPECT_EQ(data.data() + c.expected,
                  accelNextOffset(data.data() + c.position,
                                  data.data() + c.end,
                                  data.data() + c.previous));
    }
}

TEST(FatSizeLimits, WideArithmeticAndOffsetRange) {
    size_t size = 0;
    EXPECT_EQ(HS_SUCCESS, fat_hs_calc_database_size(128, 256, &size));
    EXPECT_EQ(sizeof(fat_hs_database) + 128U + 256U +
                  FAT_DB_ALIGNMENT_PADDING, size);
    EXPECT_EQ(HS_INVALID,
              fat_hs_calc_database_size(UINT32_MAX, 0, &size));
    EXPECT_EQ(HS_INVALID,
              fat_hs_calc_database_size(UINT32_MAX - 15U, 32, &size));

    // The two lengths may fit their fields but exceed a 32-bit allocation.
    const hs_error_t result = fat_hs_calc_database_size(0, UINT32_MAX, &size);
    if (SIZE_MAX > UINT32_MAX) {
        ASSERT_EQ(HS_SUCCESS, result);
        EXPECT_EQ((u64a)sizeof(fat_hs_database) + UINT32_MAX +
                      FAT_DB_ALIGNMENT_PADDING, (u64a)size);
    } else {
        EXPECT_EQ(HS_INVALID, result);
    }
}

TEST(RoseSizeLimits, CheckedAdditionAndAlignment) {
    EXPECT_EQ(192U, checkedRoseEngineSize(65, 64, 64));
    EXPECT_EQ(UINT32_MAX, checkedRoseEngineSize(UINT32_MAX));
    EXPECT_THROW(checkedRoseEngineSize(UINT32_MAX, 1), ResourceLimitError);
    EXPECT_THROW(checkedRoseEngineSize(UINT32_MAX, 0, 64), ResourceLimitError);
    EXPECT_THROW(checkedRoseEngineSize(UINT32_MAX - 63U, 1, 64),
                 ResourceLimitError);
    EXPECT_EQ(UINT32_MAX - 63U,
              checkedRoseEngineSize(UINT32_MAX - 128U, 64, 64));
    if (SIZE_MAX > UINT32_MAX) {
        EXPECT_THROW(checkedRoseEngineSize((size_t)((u64a)UINT32_MAX + 1U)),
                     ResourceLimitError);
    }
}

TEST(RoseSizeLimits, RejectsAppendBeforeAllocatingOrReading) {
    RoseEngineBlob blob;
    const u8 value = 42;
    EXPECT_THROW(blob.add(&value, UINT32_MAX, 64), ResourceLimitError);
    EXPECT_TRUE(blob.empty());
    const u32 offset = blob.add(&value, 1, 1);
    EXPECT_EQ((u32)RoseEngineBlob::base_offset, offset);
    EXPECT_EQ(1U, blob.size());
    const u32 aligned = blob.add(&value, 1, 64);
    EXPECT_EQ(0U, aligned % 64);
    EXPECT_EQ((size_t)aligned + 1 - RoseEngineBlob::base_offset, blob.size());
}
