/* Copyright (c) 2026, Huawei Technologies Co., Ltd. */

#include "config.h"
#include "hs.h"
#include "fat_database.h"
#include "gtest/gtest.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

TEST(CompileBounds, SingleNullOutputs) {
    const char *patterns[] = {nullptr, "abc"};
    const unsigned modes[] = {HS_MODE_BLOCK, HS_MODE_STREAM, HS_MODE_VECTORED};
    for (bool literal : {false, true}) {
        for (const char *pattern : patterns) {
            for (unsigned mode : modes) {
                for (unsigned nulls = pattern ? 1 : 0; nulls < 4; nulls++) {
                    SCOPED_TRACE(::testing::Message()
                                 << literal << "," << mode << "," << nulls);
                    hs_database_t *db = nullptr;
                    hs_compile_error_t *error = nullptr;
                    const hs_error_t result = literal
                        ? hs_compile_lit(pattern, 0, 3, mode, nullptr,
                                         nulls & 1 ? nullptr : &db,
                                         nulls & 2 ? nullptr : &error)
                        : hs_compile(pattern, 0, mode, nullptr,
                                     nulls & 1 ? nullptr : &db,
                                     nulls & 2 ? nullptr : &error);
                    EXPECT_EQ(HS_COMPILER_ERROR, result);
                    EXPECT_EQ(nullptr, db);
                    if (!(nulls & 2)) {
                        ASSERT_NE(nullptr, error);
                        hs_free_compile_error(error);
                    }
                }
            }
        }
    }
}

TEST(CompileBounds, FatSingleNullOutputs) {
    const char *patterns[] = {nullptr, "abc"};
    for (bool literal : {false, true}) {
        for (const char *pattern : patterns) {
            for (unsigned nulls = pattern ? 1 : 0; nulls < 4; nulls++) {
                fat_hs_database_t *db = nullptr;
                hs_compile_error_t *error = nullptr;
                const hs_error_t result = literal
                    ? fat_hs_compile_lit(pattern, 0, 3, HS_MODE_BLOCK, nullptr,
                                         nulls & 1 ? nullptr : &db,
                                         nulls & 2 ? nullptr : &error)
                    : fat_hs_compile(pattern, 0, HS_MODE_BLOCK, nullptr,
                                     nulls & 1 ? nullptr : &db,
                                     nulls & 2 ? nullptr : &error);
                EXPECT_EQ(HS_COMPILER_ERROR, result);
                EXPECT_EQ(nullptr, db);
                if (!(nulls & 2)) {
                    ASSERT_NE(nullptr, error);
                    hs_free_compile_error(error);
                }
            }
        }
    }
}

TEST(CompileBounds, MultiNullElements) {
    const size_t lengths[] = {3, 3};
    const unsigned variants[] = {0, HS_FLAG_QUIET, HS_FLAG_COMBINATION};
    for (bool fat : {false, true}) {
        for (unsigned kind = 0; kind < 3; kind++) {
            for (unsigned bad = 0; bad < 2; bad++) {
                for (unsigned variant : variants) {
                    SCOPED_TRACE(::testing::Message()
                                 << fat << "," << kind << "," << bad
                                 << "," << variant);
                    const char *patterns[] = {"abc", "def"};
                    patterns[bad] = nullptr;
                    unsigned flags[] = {0, 0};
                    flags[bad] = variant;
                    hs_compile_error_t *error = nullptr;
                    hs_database_t *db = nullptr;
                    fat_hs_database_t *fatDb = nullptr;
                    hs_error_t result;
                    if (fat) {
                        if (kind == 0) {
                            result = fat_hs_compile_multi(patterns, flags, nullptr,
                                2, HS_MODE_BLOCK, nullptr, &fatDb, &error);
                        } else if (kind == 1) {
                            result = fat_hs_compile_ext_multi(patterns, flags,
                                nullptr, nullptr, 2, HS_MODE_BLOCK, nullptr,
                                &fatDb, &error);
                        } else {
                            result = fat_hs_compile_lit_multi(patterns, flags,
                                nullptr, lengths, 2, HS_MODE_BLOCK, nullptr,
                                &fatDb, &error);
                        }
                    } else if (kind == 0) {
                        result = hs_compile_multi(patterns, flags, nullptr, 2,
                            HS_MODE_BLOCK, nullptr, &db, &error);
                    } else if (kind == 1) {
                        result = hs_compile_ext_multi(patterns, flags, nullptr,
                            nullptr, 2, HS_MODE_BLOCK, nullptr, &db, &error);
                    } else {
                        result = hs_compile_lit_multi(patterns, flags, nullptr,
                            lengths, 2, HS_MODE_BLOCK, nullptr, &db, &error);
                    }
                    EXPECT_EQ(HS_COMPILER_ERROR, result);
                    EXPECT_EQ(nullptr, db);
                    EXPECT_EQ(nullptr, fatDb);
                    ASSERT_NE(nullptr, error);
                    EXPECT_EQ((int)bad, error->expression);
                    hs_free_compile_error(error);
                }
            }
        }
    }
}

TEST(CompileBounds, MissingLiteralLengths) {
    const char *patterns[] = {"abc"};
    hs_database_t *db = nullptr;
    fat_hs_database_t *fat = nullptr;
    hs_compile_error_t *error = nullptr;
    EXPECT_EQ(HS_COMPILER_ERROR, hs_compile_lit_multi(patterns, nullptr,
        nullptr, nullptr, 1, HS_MODE_BLOCK, nullptr, &db, &error));
    EXPECT_EQ(nullptr, db);
    ASSERT_NE(nullptr, error);
    hs_free_compile_error(error);
    error = nullptr;
    EXPECT_EQ(HS_COMPILER_ERROR, fat_hs_compile_lit_multi(patterns, nullptr,
        nullptr, nullptr, 1, HS_MODE_BLOCK, nullptr, &fat, &error));
    EXPECT_EQ(nullptr, fat);
    ASSERT_NE(nullptr, error);
    hs_free_compile_error(error);
}

TEST(FatDatabaseBounds, RejectsInvalidLengthsBeforeWriting) {
    const u32 lengths[][2] = {
        {UINT32_MAX - 15U, 32}, {UINT32_MAX, UINT32_MAX},
        {0, UINT32_MAX}, {32, 0}, {0, 32}, {8, 9}
    };
    for (const auto &length : lengths) {
        SCOPED_TRACE(::testing::Message() << length[0] << "," << length[1]);
        fat_hs_database header = {};
        header.magic = HS_DB_MAGIC;
        header.version = HS_DB_VERSION;
        header.x86_length = length[0];
        header.arm_length = length[1];
        const size_t fields = offsetof(fat_hs_database, padding);
        std::vector<char> bytes(fields + 16, 0);
        memcpy(bytes.data(), &header, fields);
        fat_hs_database_t *db = nullptr;
        EXPECT_EQ(HS_INVALID,
                  fat_hs_deserialize_database(bytes.data(), bytes.size(), &db));
        EXPECT_EQ(nullptr, db);
        size_t size = 0;
        EXPECT_EQ(HS_INVALID, fat_hs_serialized_database_size(
                      bytes.data(), bytes.size(), &size));
        alignas(8) std::array<unsigned char, 512> target;
        target.fill(0xa5);
        const auto original = target;
        EXPECT_EQ(HS_INVALID, fat_hs_deserialize_database_at(
                      bytes.data(), bytes.size(),
                      reinterpret_cast<fat_hs_database_t *>(target.data())));
        EXPECT_EQ(original, target);
    }
}

TEST(FatDatabaseBounds, RoundTripAndCallerAllocatedMemory) {
    const char *patterns[] = {"first", "second"};
    const size_t lengths[] = {5, 6};
    fat_hs_database_t *db = nullptr;
    hs_compile_error_t *error = nullptr;
    ASSERT_EQ(HS_SUCCESS, fat_hs_compile_lit_multi(patterns, nullptr, nullptr,
        lengths, 2, HS_MODE_BLOCK, nullptr, &db, &error));
    ASSERT_EQ(nullptr, error);
    char *bytes = nullptr;
    size_t length = 0, size = 0, queried = 0;
    ASSERT_EQ(HS_SUCCESS, fat_hs_serialize_database(db, &bytes, &length));
    ASSERT_EQ(HS_SUCCESS, fat_hs_database_size(db, &size));
    ASSERT_EQ(HS_SUCCESS, fat_hs_serialized_database_size(bytes, length, &queried));
    EXPECT_EQ(size, queried);
    fat_hs_database_t *decoded = nullptr;
    ASSERT_EQ(HS_SUCCESS, fat_hs_deserialize_database(bytes, length, &decoded));
    std::vector<u64a> storage((size + sizeof(u64a) - 1) / sizeof(u64a));
    auto *at = reinterpret_cast<fat_hs_database_t *>(storage.data());
    ASSERT_EQ(HS_SUCCESS, fat_hs_deserialize_database_at(bytes, length, at));
    for (const auto *copy : {decoded, at}) {
        EXPECT_EQ(db->x86_length, copy->x86_length);
        EXPECT_EQ(db->arm_length, copy->arm_length);
        EXPECT_EQ(0, memcmp((const char *)db + db->x86_bytecode,
                          (const char *)copy + copy->x86_bytecode, db->x86_length));
        EXPECT_EQ(0, memcmp((const char *)db + db->arm_bytecode,
                          (const char *)copy + copy->arm_bytecode, db->arm_length));
    }
    free(bytes);
    hs_free_compile_error(error);
    fat_hs_free_database(decoded);
    fat_hs_free_database(db);
}

} // namespace
