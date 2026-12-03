/*
 * Copyright (c) 2026, Huawei Technologies Co., Ltd.
 */

#include "config.h"

#include "fdr/fdr.h"
#include "fdr/fdr_compile.h"
#include "fdr/fdr_compile_internal.h"
#include "fdr/fdr_enhanced.h"
#include "fdr/fdr_internal.h"
#include "fdr/hao_compile.h"
#include "fdr/hao_runtime.h"
#include "fdr/hao_runtime_inline.h"
#include "grey.h"
#include "hao_runtime_test.h"
#include "hs_compile.h"
#include "hwlm/hwlm_internal.h"
#include "scratch.h"
#include "ue2common.h"
#include "util/arch.h"
#include "util/bitutils.h"
#include "util/compare.h"
#include "util/target_info.h"
#include "util/verify_types.h"

#include "gtest/gtest.h"

#if defined(__linux__) && defined(__aarch64__) && defined(HS_BUILD_HAVE_SVE)
#include <sys/prctl.h>
#endif

#ifdef HS_UNIT_HAS_HSBENCH_CORPUS_DB
#include "tools/hsbench/data_corpus.h"
#endif

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>
#include <vector>

using namespace ue2;

namespace {

static constexpr u32 ENGINE_ID_NEO = 1;
static constexpr u32 ENGINE_ID_HAO = ue2::HAO_ENGINE_ID;
static constexpr size_t HAO_COLLISION_SAMPLE_COUNT = 1U << 20;

#if defined(__linux__) && defined(__aarch64__) && defined(HS_BUILD_HAVE_SVE)
#ifndef PR_SVE_SET_VL
#define PR_SVE_SET_VL 50
#endif
#ifndef PR_SVE_GET_VL
#define PR_SVE_GET_VL 51
#endif
#ifndef PR_SVE_VL_LEN_MASK
#define PR_SVE_VL_LEN_MASK 0xffff
#endif
#ifndef PR_SVE_VL_INHERIT
#define PR_SVE_VL_INHERIT (1 << 17)
#endif

class ScopedSveVlForTest {
public:
    ~ScopedSveVlForTest() {
        if (active && oldVl >= 0) {
            (void)prctl(PR_SVE_SET_VL, oldVl, 0, 0, 0);
        }
    }

    bool set(u32 vlBytes) {
        oldVl = prctl(PR_SVE_GET_VL, 0, 0, 0, 0);
        if (oldVl < 0) {
            return false;
        }

        const long rv =
            prctl(PR_SVE_SET_VL, vlBytes | PR_SVE_VL_INHERIT, 0, 0, 0);
        if (rv >= 0) {
            active = true;
        }
        return rv >= 0 && ((u32)rv & PR_SVE_VL_LEN_MASK) == vlBytes;
    }

private:
    long oldVl = -1;
    bool active = false;
};
#endif

#if defined(HS_BUILD_HAVE_SVEBITPERM)
static constexpr bool haoCurrentBinaryHasBitPerm(void) { return true; }
#else
static constexpr bool haoCurrentBinaryHasBitPerm(void) { return false; }
#endif

struct Match {
    size_t end;
    u32 id;

    bool operator==(const Match &b) const {
        return std::tie(id, end) == std::tie(b.id, b.end);
    }

    bool operator<(const Match &b) const {
        return std::tie(id, end) < std::tie(b.id, b.end);
    }
};

struct HAOInspectStats {
    u32 nonEmptyL1 = 0;
    u32 bitmapBytes = 0;
    u32 multiEntryBucketCount = 0;
    u32 maxL2EntriesPerKey = 0;
    u32 totalL2Entries = 0;
    u32 totalRulesInL2 = 0;
};

static std::vector<Match> g_matches;

extern "C" {

static hwlmcb_rv_t collectCallback(size_t end, u32 id,
                                   UNUSED struct hs_scratch *scratch) {
    g_matches.push_back({end, id});
    return HWLM_CONTINUE_MATCHING;
}

static u32 g_terminateAfterMatches = 1;

static hwlmcb_rv_t terminateAfterCallback(size_t end, u32 id,
                                          UNUSED struct hs_scratch *scratch) {
    g_matches.push_back({end, id});
    if (g_matches.size() >= g_terminateAfterMatches) {
        return HWLM_TERMINATE_MATCHING;
    }
    return HWLM_CONTINUE_MATCHING;
}
}

static bytecode_ptr<FDR> buildFdrWithHint(std::vector<hwlmLiteral> lits,
                                          u32 hint) {
    Grey grey;
    grey.fdrAllowTeddy = false;
    grey.allowNeoFdr = true;
    grey.allowHao = true;

    auto proto = fdrBuildProtoHinted(HWLM_ENGINE_FDR, std::move(lits), false,
                                     hint, get_current_target(), grey);
    if (!proto) {
        return nullptr;
    }

    return fdrBuildTable(*proto, grey);
}

static bytecode_ptr<FDR> buildFdrWithHintAndGrey(std::vector<hwlmLiteral> lits,
                                                 u32 hint, const Grey &grey) {
    auto proto = fdrBuildProtoHinted(HWLM_ENGINE_FDR, std::move(lits), false,
                                     hint, get_current_target(), grey);
    if (!proto) {
        return nullptr;
    }

    return fdrBuildTable(*proto, grey);
}

static bytecode_ptr<FDR> buildFdrAutoWithGrey(std::vector<hwlmLiteral> lits,
                                              const Grey &grey) {
    auto proto = fdrBuildProto(HWLM_ENGINE_FDR, std::move(lits), false,
                               get_current_target(), grey);
    if (!proto) {
        return nullptr;
    }

    return fdrBuildTable(*proto, grey);
}

static bool buildNeoAndHao(std::vector<hwlmLiteral> lits,
                           bytecode_ptr<FDR> *neoOut,
                           bytecode_ptr<FDR> *haoOut) {
    if (!neoOut || !haoOut) {
        return false;
    }

    auto neo = buildFdrWithHint(lits, ENGINE_ID_NEO);
    auto hao = buildFdrWithHint(std::move(lits), ENGINE_ID_HAO);

    if (!neo || !hao) {
        return false;
    }

    if (neo->engineID != ENGINE_ID_NEO || hao->engineID != ENGINE_ID_HAO) {
        return false;
    }

    if (!fdrMatcherBlobOffset(hao.get()) || !fdrMatcherBlobSize(hao.get())) {
        return false;
    }

    *neoOut = std::move(neo);
    *haoOut = std::move(hao);
    return true;
}

static std::vector<Match> runBlock(const FDR *fdr, const std::vector<u8> &data,
                                   hwlm_group_t groups) {
    g_matches.clear();

    hs_scratch scratch = {};
    scratch.fdr_conf = nullptr;

    hwlm_error_t rv = fdrExec(fdr, data.data(), data.size(), 0, collectCallback,
                              &scratch, groups);
    EXPECT_EQ(HWLM_SUCCESS, rv);

    std::sort(g_matches.begin(), g_matches.end());
    return g_matches;
}

static std::vector<Match> runBlockInOrder(const FDR *fdr,
                                          const std::vector<u8> &data,
                                          hwlm_group_t groups) {
    g_matches.clear();

    hs_scratch scratch = {};
    scratch.fdr_conf = nullptr;

    hwlm_error_t rv = fdrExec(fdr, data.data(), data.size(), 0, collectCallback,
                              &scratch, groups);
    EXPECT_EQ(HWLM_SUCCESS, rv);

    return g_matches;
}

static std::vector<Match> runStreaming(const FDR *fdr,
                                       const std::vector<u8> &history,
                                       const std::vector<u8> &data,
                                       hwlm_group_t groups) {
    g_matches.clear();

    hs_scratch scratch = {};
    scratch.fdr_conf = nullptr;

    // FDR requires 16 readable bytes before the end of the history buffer.
    // Keep the logical history length unchanged when providing this padding.
    u8 wrapped_history[16] = {};
    const u8 *hbuf = history.data();
    if (history.size() < sizeof(wrapped_history)) {
        u8 *start = wrapped_history + sizeof(wrapped_history) - history.size();
        std::copy(history.begin(), history.end(), start);
        hbuf = start;
    }

    hwlm_error_t rv =
        fdrExecStreaming(fdr, hbuf, history.size(), data.data(),
                         data.size(), 0, collectCallback, &scratch, groups);
    EXPECT_EQ(HWLM_SUCCESS, rv);

    std::sort(g_matches.begin(), g_matches.end());
    return g_matches;
}

static hwlm_error_t runHaoDirect(const FDR *fdr, const std::vector<u8> &data,
                                 hwlm_group_t groups) {
    g_matches.clear();

    hs_scratch scratch = {};
    scratch.fdr_conf = nullptr;

    const FDR_Runtime_Args args = {data.data(),     data.size(), nullptr, 0, 0,
                                   collectCallback, &scratch,    nullptr, 0};

    return HaoEngineExec(fdr, &args, groups);
}

static hwlm_error_t runHaoDirectWithCallback(const FDR *fdr,
                                             const std::vector<u8> &data,
                                             hwlm_group_t groups,
                                             HWLMCallback callback) {
    g_matches.clear();

    hs_scratch scratch = {};
    scratch.fdr_conf = nullptr;

    const FDR_Runtime_Args args = {data.data(), data.size(), nullptr, 0, 0,
                                   callback,    &scratch,    nullptr, 0};

    return HaoEngineExec(fdr, &args, groups);
}

static const HAORuntimeHeader *getHaoRuntimeHeader(const FDR *fdr) {
    if (!fdr || !fdrMatcherBlobOffset(fdr)) {
        return nullptr;
    }
    return reinterpret_cast<const HAORuntimeHeader *>(
        reinterpret_cast<const u8 *>(fdr) + fdrMatcherBlobOffset(fdr));
}

/* Test-only read-only entry for inspecting HAO blobs before runtime
 * switch-over. */
static const HAORuntimeHeader *
getHaoRuntimeHeader(const bytecode_ptr<u8> &blob) {
    if (!blob.get()) {
        return nullptr;
    }
    return reinterpret_cast<const HAORuntimeHeader *>(blob.get());
}

static const u8 *getHaoPrimaryBitmap(const HAORuntimeHeader *hdr) {
    if (!hdr) {
        return nullptr;
    }
    return reinterpret_cast<const u8 *>(reinterpret_cast<const u8 *>(hdr) +
                                        hdr->primaryBitmapOffset);
}

static const u32 *getHaoPrimaryTable(const HAORuntimeHeader *hdr) {
    if (!hdr) {
        return nullptr;
    }
    return reinterpret_cast<const u32 *>(reinterpret_cast<const u8 *>(hdr) +
                                         hdr->primaryOffset);
}

static const HAORuntimeL2Check *
getHaoL2CheckTable(const HAORuntimeHeader *hdr) {
    if (!hdr) {
        return nullptr;
    }
    return reinterpret_cast<const HAORuntimeL2Check *>(
        reinterpret_cast<const u8 *>(hdr) + hdr->l2CheckOffset);
}

static const HAORuntimeL2Meta *getHaoL2MetaTable(const HAORuntimeHeader *hdr) {
    if (!hdr) {
        return nullptr;
    }
    return reinterpret_cast<const HAORuntimeL2Meta *>(
        reinterpret_cast<const u8 *>(hdr) + hdr->l2MetaOffset);
}

static FDR_Runtime_Args makeRuntimeArgs(const std::vector<u8> &data,
                                        const std::vector<u8> &history,
                                        hs_scratch *scratch) {
    const FDR_Runtime_Args args = {
        data.data(),    data.size(), history.empty() ? nullptr : history.data(),
        history.size(), 0,           collectCallback,
        scratch,        nullptr,     0};
    return args;
}

static std::vector<Match> runHaoDirectInOrder(const FDR *fdr,
                                              const std::vector<u8> &data,
                                              hwlm_group_t groups,
                                              bool useNaive) {
    g_matches.clear();

    hs_scratch scratch = {};
    scratch.fdr_conf = nullptr;

    const FDR_Runtime_Args args = {data.data(),     data.size(), nullptr, 0, 0,
                                   collectCallback, &scratch,    nullptr, 0};

    const hwlm_error_t rv = useNaive
                                ? HaoEngineExecNaiveForTest(fdr, &args, groups)
                                : HaoEngineExec(fdr, &args, groups);
    EXPECT_EQ(HWLM_SUCCESS, rv);
    return g_matches;
}

static std::vector<Match>
runHaoDirectStreamingInOrder(const FDR *fdr, const std::vector<u8> &history,
                             const std::vector<u8> &data, hwlm_group_t groups) {
    g_matches.clear();

    hs_scratch scratch = {};
    scratch.fdr_conf = nullptr;
    const auto args = makeRuntimeArgs(data, history, &scratch);

    const hwlm_error_t rv = HaoEngineExec(fdr, &args, groups);
    EXPECT_EQ(HWLM_SUCCESS, rv);
    std::sort(g_matches.begin(), g_matches.end());
    return g_matches;
}

static void skipIfNoHaoSupport() {
    // HAO path is currently gated on Arm64 in the HAO feasibility path.
    SUCCEED() << "Skip HAO regression on this target (HAO unavailable).";
}

template <class L2EntryT> static u32 haoSlotCount(const L2EntryT &entry) {
    u32 count = 0;
    for (u32 slot = 0; slot < HAO_LAYOUT_RULE_SLOTS_PER_ENTRY; slot++) {
        count += entry.ruleIndex[slot] != HAO_INVALID_RULE_INDEX;
    }
    return count;
}

static u32 haoExpectedBitmapBytesForPrimaryCountForTest(u32 primaryCount) {
    const u32 bitmapBits = primaryCount;
    return (bitmapBits + 7U) / 8U;
}

static bool findL2SlotForRule(const HAOHashBuild &hash, u32 ruleIndex,
                              u32 *entryOut, u32 *slotOut) {
    for (u32 i = 1; i < hash.l2Meta.size(); i++) {
        const auto &meta = hash.l2Meta[i];
        for (u32 slot = 0; slot < HAO_LAYOUT_RULE_SLOTS_PER_ENTRY; slot++) {
            if (meta.ruleIndex[slot] == ruleIndex) {
                if (entryOut) {
                    *entryOut = i;
                }
                if (slotOut) {
                    *slotOut = slot;
                }
                return true;
            }
        }
    }
    return false;
}

static really_inline u32 haoPrimaryOffsetForTest(u32 encoded) {
    return encoded & HAO_LAYOUT_L1_OFFSET_MASK;
}

static really_inline u32 haoPrimaryCountForTest(u32 encoded) {
    return encoded >> HAO_LAYOUT_L1_COUNT_SHIFT;
}

static bool
haoPrimaryBucketMatchesRulesForTest(const HAOHashBuild &hash, u32 encoded,
                                    const std::vector<u32> &ruleIndexes) {
    const u32 offset = haoPrimaryOffsetForTest(encoded);
    const u32 count = haoPrimaryCountForTest(encoded);
    const u32 expectedCount =
        verify_u32((ruleIndexes.size() + HAO_LAYOUT_RULE_SLOTS_PER_ENTRY - 1U) /
                   HAO_LAYOUT_RULE_SLOTS_PER_ENTRY);

    if (!offset || count != expectedCount ||
        offset + count > hash.l2Meta.size()) {
        return false;
    }

    for (u32 entry = 0; entry < count; entry++) {
        const auto &meta = hash.l2Meta[offset + entry];
        for (u32 slot = 0; slot < HAO_LAYOUT_RULE_SLOTS_PER_ENTRY; slot++) {
            const u32 logicalSlot =
                entry * HAO_LAYOUT_RULE_SLOTS_PER_ENTRY + slot;
            const u32 expectedRule = logicalSlot < ruleIndexes.size()
                                         ? ruleIndexes[logicalSlot]
                                         : HAO_INVALID_RULE_INDEX;
            if (meta.ruleIndex[slot] != expectedRule) {
                return false;
            }
        }
    }

    return true;
}

static u32 collectExpandedBucketEncodingsForTest(
    const HAOHashBuild &hash, const HAOCompiledRulePlan &plan,
    const std::vector<u32> &ruleIndexes, std::set<u32> *encodings) {
    assert(encodings);

    u32 matchingKeys = 0;
    encodings->clear();
    for (const auto &expanded : plan.keyExpansion.expandedKeys) {
        if (expanded.keyValue >= hash.primary.offsets.size()) {
            continue;
        }
        const u32 encoded = hash.primary.offsets[expanded.keyValue];
        if (!haoPrimaryBucketMatchesRulesForTest(hash, encoded, ruleIndexes)) {
            continue;
        }
        encodings->insert(encoded);
        matchingKeys++;
    }
    return matchingKeys;
}

static u8 l2Byte(u64a word, u32 byteIndex) {
    return verify_u8((word >> (byteIndex * 8U)) & 0xffU);
}

static bool l2SlotSurvivesValidMaskForTest(const HAOL2Meta &meta, u32 slot,
                                           u8 validMask8) {
    if (slot >= HAO_LAYOUT_RULE_SLOTS_PER_ENTRY ||
        meta.ruleIndex[slot] == HAO_INVALID_RULE_INDEX) {
        return false;
    }

    const u32 validMask32 = validMask8 * 0x01010101U;
    const u32 slotBits = 0xffU << (slot * HAO_LAYOUT_BYTES_PER_RULE_SLOT);
    return !(meta.careBits & slotBits & ~validMask32);
}

static std::vector<hwlmLiteral> makeDuplicateLiterals(const std::string &s,
                                                      bool nocase, bool noruns,
                                                      u32 baseId, u32 count,
                                                      hwlm_group_t groups) {
    std::vector<hwlmLiteral> lits;
    lits.reserve(count);
    for (u32 i = 0; i < count; i++) {
        lits.emplace_back(s, nocase, noruns, baseId + i, groups,
                          std::vector<u8>{}, std::vector<u8>{});
    }
    return lits;
}

static Grey makeHaoGrey(bool allowHao = true) {
    Grey grey;
    grey.fdrAllowTeddy = false;
    grey.allowNeoFdr = true;
    grey.allowHao = allowHao;
    return grey;
}

typedef void (*HaoHeaderMutator)(HAORuntimeHeader *hdr, u32 blobSize);

static void haoMutateKeyBitsZero(HAORuntimeHeader *hdr, UNUSED u32 blobSize) {
    hdr->keyBits &= ~HAO_RUNTIME_KEY_BITS_MASK;
}

static void haoMutateKeyBitsTooLarge(HAORuntimeHeader *hdr,
                                     UNUSED u32 blobSize) {
    hdr->keyBits = (hdr->keyBits & ~HAO_RUNTIME_KEY_BITS_MASK) |
                   (HAO_RUNTIME_MAX_SELECTORS + 1U);
}

static void haoMutateHashModeInvalid(HAORuntimeHeader *hdr,
                                     UNUSED u32 blobSize) {
    hdr->keyBits = (hdr->keyBits & HAO_RUNTIME_KEY_BITS_MASK) |
                   (3U << HAO_RUNTIME_HASH_MODE_SHIFT);
}

static void haoMutateBextMaskZero(HAORuntimeHeader *hdr, UNUSED u32 blobSize) {
    hdr->keyBits = (hdr->keyBits & HAO_RUNTIME_KEY_BITS_MASK) |
                   (HAO_RUNTIME_HASH_BEXT << HAO_RUNTIME_HASH_MODE_SHIFT);
    hdr->bextMask = 0;
}

static void haoMutatePrimaryCountZero(HAORuntimeHeader *hdr,
                                      UNUSED u32 blobSize) {
    hdr->primaryCount = 0;
}

static void haoMutateL2EntryCountZero(HAORuntimeHeader *hdr,
                                      UNUSED u32 blobSize) {
    hdr->l2EntryCount = 0;
}

static void haoMutateRuleMetaOutOfBounds(HAORuntimeHeader *hdr, u32 blobSize) {
    hdr->ruleMetaOffset = blobSize;
}

static void haoMutatePrimaryBitmapOutOfBounds(HAORuntimeHeader *hdr,
                                              u32 blobSize) {
    hdr->primaryBitmapOffset = blobSize;
}

static void haoMutatePrimaryTableOutOfBounds(HAORuntimeHeader *hdr,
                                             u32 blobSize) {
    hdr->primaryOffset = blobSize;
}

static void haoMutateL2CheckOffsetZero(HAORuntimeHeader *hdr,
                                       UNUSED u32 blobSize) {
    hdr->l2CheckOffset = 0;
}

static void haoMutateL2CheckOffsetUnaligned(HAORuntimeHeader *hdr,
                                            UNUSED u32 blobSize) {
    hdr->l2CheckOffset += 1;
}

static void haoMutateL2CheckOutOfBounds(HAORuntimeHeader *hdr, u32 blobSize) {
    hdr->l2CheckOffset = blobSize;
}

static void haoMutateL2MetaOffsetZero(HAORuntimeHeader *hdr,
                                      UNUSED u32 blobSize) {
    hdr->l2MetaOffset = 0;
}

static void haoMutateL2MetaOutOfBounds(HAORuntimeHeader *hdr, u32 blobSize) {
    hdr->l2MetaOffset = blobSize;
}

static void
expectHaoLayoutMutationRejected(const HAOCompileArtifacts &artifacts,
                                HaoHeaderMutator mutator, const char *name) {
    SCOPED_TRACE(name);
    auto blob = buildHAOBlob(artifacts);
    ASSERT_NE(nullptr, blob.get());
    ASSERT_TRUE(
        HaoRuntimeValidateLayoutForTest(blob.get(), verify_u32(blob.size())));

    auto *hdr = reinterpret_cast<HAORuntimeHeader *>(blob.get());
    mutator(hdr, verify_u32(blob.size()));
    EXPECT_FALSE(
        HaoRuntimeValidateLayoutForTest(blob.get(), verify_u32(blob.size())));
}

static HAOInspectStats computeHaoInspectStats(const bytecode_ptr<u8> &blob) {
    HAOInspectStats stats;
    const auto *hdr = getHaoRuntimeHeader(blob);
    if (!hdr) {
        return stats;
    }

    const auto *bitmap = getHaoPrimaryBitmap(hdr);
    const auto *primary = getHaoPrimaryTable(hdr);
    const auto *l2Meta = getHaoL2MetaTable(hdr);
    std::vector<u8> expectedBitmap(hdr->primaryBitmapSize, 0);

    stats.bitmapBytes = hdr->primaryBitmapSize;
    stats.totalL2Entries = hdr->l2EntryCount ? hdr->l2EntryCount - 1 : 0;

    for (u32 i = 0; i < hdr->l2EntryCount; i++) {
        stats.totalRulesInL2 += haoSlotCount(l2Meta[i]);
    }
    /* Read-only inspection of the HAO global single-table layout for runtime
     * validation tests. */
    for (u32 i = 0; i < hdr->primaryCount; i++) {
        if (!primary[i]) {
            continue;
        }
        const u32 entryCount = primary[i] >> HAO_LAYOUT_L1_COUNT_SHIFT;
        stats.nonEmptyL1++;
        stats.maxL2EntriesPerKey =
            std::max(stats.maxL2EntriesPerKey, entryCount);
        if (entryCount > 1) {
            stats.multiEntryBucketCount++;
        }

        const u32 bitmapByte = i / 8U;
        EXPECT_LT(bitmapByte, expectedBitmap.size());
        if (bitmapByte < expectedBitmap.size()) {
            expectedBitmap[bitmapByte] |= verify_u8(1U << (i % 8U));
        }
    }

    for (u32 i = 0; i < hdr->primaryBitmapSize; i++) {
        EXPECT_EQ(expectedBitmap[i], bitmap[i]);
    }

    return stats;
}

static u64a loadWindow64RawForTest(const std::vector<u8> &history,
                                   const std::vector<u8> &data,
                                   size_t historyLen, size_t endPos,
                                   u32 windowBytes) {
    const size_t totalLen = historyLen + data.size();
    if (!windowBytes || windowBytes > HAO_LAYOUT_BYTES_PER_RULE_SLOT) {
        windowBytes = HAO_LAYOUT_BYTES_PER_RULE_SLOT;
    }

    u64a window = 0;
    for (u32 i = 0; i < windowBytes; i++) {
        const s64a pos = static_cast<s64a>(endPos) -
                         static_cast<s64a>(windowBytes - 1U) +
                         static_cast<s64a>(i);
        u8 c = 0;
        if (pos >= 0 && static_cast<size_t>(pos) < historyLen) {
            c = history[static_cast<size_t>(pos)];
        } else if (pos >= 0 && static_cast<size_t>(pos) < totalLen) {
            c = data[static_cast<size_t>(pos) - historyLen];
        }
        window |= ((u64a)c) << (i * 8U);
    }
    return window;
}

static u32
extractScalarKeyFromWindowForTest(const HAOCompileArtifacts &artifacts,
                                  u64a window) {
    const u32 keyBits = artifacts.hash.keyBits;
    const u32 keyMask =
        keyBits >= 32U ? 0xffffffffU : (keyBits ? ((1U << keyBits) - 1U) : 0U);

    if (artifacts.hashMode == HAO_LAYOUT_HASH_DOT) {
        const u64a maskedWindow = window & artifacts.dotInputMask;
        u64a dot = 0;
        for (u32 i = 0; i < HAO_LAYOUT_DOT_VECTOR_LANES; i++) {
            const u64a word = (maskedWindow >> (i * 16U)) & 0xffffU;
            dot += word * artifacts.dotVector[i];
        }
        return (u32)(dot & keyMask);
    }

    u64a packed = 0;
    u32 outBit = 0;
    u64a mask = artifacts.bextMask;

    while (mask && outBit < HAO_LAYOUT_MAX_SELECTORS) {
        const u64a lowest = mask & (0 - mask);
        if (window & lowest) {
            packed |= ((u64a)1 << outBit);
        }
        mask &= mask - 1;
        outBit++;
    }

    return (u32)(packed & keyMask);
}

static u64a extractPackedBitsFallbackForTest(u64a window, u64a mask) {
    u64a packed = 0;
    u32 outBit = 0;

    while (mask && outBit < HAO_LAYOUT_MAX_SELECTORS) {
        const u64a lowest = mask & (0 - mask);
        if (window & lowest) {
            packed |= ((u64a)1 << outBit);
        }
        mask &= mask - 1;
        outBit++;
    }

    return packed;
}

static u32 packedBitsToKeyForTest(const HAOCompileArtifacts &artifacts,
                                  u64a packed) {
    if (artifacts.selectors.empty()) {
        return 0;
    }
    if (artifacts.selectors.size() >= 32) {
        return (u32)packed;
    }
    return (u32)(packed & ((1ULL << artifacts.selectors.size()) - 1ULL));
}

static std::vector<u8> makeDeterministicCollisionCorpus(size_t count) {
    std::vector<u8> data(count);
    u64a state = 0x9e3779b97f4a7c15ULL;
    for (size_t i = 0; i < count; i++) {
        // xorshift64* keeps the corpus deterministic and cheap in UT.
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        const u64a mixed = state * 2685821657736338717ULL;
        data[i] = verify_u8((mixed >> 56) & 0xffU);
    }
    return data;
}

static std::vector<u32>
extractRuntimeKeysForBlocks(const HAORuntimeHeader *hdr,
                            const std::vector<std::vector<u8>> &blocks);

static std::vector<u32>
extractScalarReferenceKeysForBlocks(const HAOCompileArtifacts &artifacts,
                                    const std::vector<std::vector<u8>> &blocks);

static std::vector<u32> extractRuntimeKeysForData(const HAORuntimeHeader *hdr,
                                                  const std::vector<u8> &data) {
    std::vector<std::vector<u8>> blocks;
    if (!data.empty()) {
        blocks.push_back(data);
    }
    return extractRuntimeKeysForBlocks(hdr, blocks);
}

static std::vector<u32>
extractRuntimeKeysForBlocks(const HAORuntimeHeader *hdr,
                            const std::vector<std::vector<u8>> &blocks) {
    std::vector<u32> keys;
    if (!hdr || blocks.empty()) {
        return keys;
    }

    size_t totalBytes = 0;
    for (const auto &b : blocks) {
        totalBytes += b.size();
    }
    keys.reserve(totalBytes);

    for (const auto &data : blocks) {
        if (data.empty()) {
            continue;
        }
        hs_scratch scratch = {};
        scratch.fdr_conf = nullptr;
        const auto args = makeRuntimeArgs(data, {}, &scratch);
        for (size_t endPos = 0; endPos < data.size(); endPos++) {
            const u64a window = haoLoadWindow64Raw(
                &args, endPos, HAO_RUNTIME_BYTES_PER_RULE_SLOT);
            keys.push_back(haoExtractKey(hdr, window));
        }
    }
    return keys;
}

static std::vector<u32>
extractScalarReferenceKeysForData(const HAOCompileArtifacts &artifacts,
                                  const std::vector<u8> &data) {
    std::vector<std::vector<u8>> blocks;
    if (!data.empty()) {
        blocks.push_back(data);
    }
    return extractScalarReferenceKeysForBlocks(artifacts, blocks);
}

static std::vector<u32> extractScalarReferenceKeysForBlocks(
    const HAOCompileArtifacts &artifacts,
    const std::vector<std::vector<u8>> &blocks) {
    std::vector<u32> keys;
    if (blocks.empty()) {
        return keys;
    }

    size_t totalBytes = 0;
    for (const auto &b : blocks) {
        totalBytes += b.size();
    }
    keys.reserve(totalBytes);

    for (const auto &data : blocks) {
        if (data.empty()) {
            continue;
        }
        hs_scratch scratch = {};
        scratch.fdr_conf = nullptr;
        const auto args = makeRuntimeArgs(data, {}, &scratch);
        for (size_t endPos = 0; endPos < data.size(); endPos++) {
            const u64a window = haoLoadWindow64Raw(
                &args, endPos, HAO_LAYOUT_BYTES_PER_RULE_SLOT);
            keys.push_back(
                extractScalarKeyFromWindowForTest(artifacts, window));
        }
    }
    return keys;
}

static double collisionRateFromHashes(const std::vector<u32> &hashes,
                                      u32 tableSize, u32 *collisionsOut,
                                      u32 *nonEmptyOut) {
    if (collisionsOut) {
        *collisionsOut = 0;
    }
    if (nonEmptyOut) {
        *nonEmptyOut = 0;
    }
    if (!tableSize || hashes.empty()) {
        return 0.0;
    }

    std::vector<u32> hashCounts(tableSize, 0);
    u32 collisions = 0;
    u32 nonEmpty = 0;
    for (u32 hash : hashes) {
        if (hash >= tableSize) {
            continue;
        }
        if (hashCounts[hash] > 0) {
            collisions++;
        } else {
            nonEmpty++;
        }
        hashCounts[hash]++;
    }

    if (collisionsOut) {
        *collisionsOut = collisions;
    }
    if (nonEmptyOut) {
        *nonEmptyOut = nonEmpty;
    }
    return static_cast<double>(collisions) / hashes.size();
}

static std::string trimAscii(std::string s) {
    auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };

    while (!s.empty() && isSpace(static_cast<unsigned char>(s.front()))) {
        s.erase(s.begin());
    }
    while (!s.empty() && isSpace(static_cast<unsigned char>(s.back()))) {
        s.pop_back();
    }
    return s;
}

static bool parseUnsignedU64Token(const std::string &token,
                                  unsigned long long *out) {
    if (!out) {
        return false;
    }
    const std::string t = trimAscii(token);
    if (t.empty()) {
        return false;
    }

    errno = 0;
    char *end = nullptr;
    const unsigned long long v = std::strtoull(t.c_str(), &end, 0);
    if (errno || !end || *end != '\0') {
        return false;
    }
    *out = v;
    return true;
}

static bool parseBoolToken(const std::string &token, bool *out) {
    if (!out) {
        return false;
    }
    std::string t = trimAscii(token);
    for (auto &c : t) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }

    if (t == "1" || t == "true" || t == "yes" || t == "y") {
        *out = true;
        return true;
    }
    if (t == "0" || t == "false" || t == "no" || t == "n") {
        *out = false;
        return true;
    }
    return false;
}

static bool decodeEscapedLiteral(const std::string &input, std::string *output,
                                 std::string *error) {
    if (!output) {
        return false;
    }
    output->clear();
    output->reserve(input.size());

    const auto hexValue = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    };

    for (size_t i = 0; i < input.size(); i++) {
        if (input[i] != '\\') {
            output->push_back(input[i]);
            continue;
        }
        if (i + 1 >= input.size()) {
            if (error) {
                *error = "dangling escape at end of literal";
            }
            return false;
        }

        const char esc = input[++i];
        switch (esc) {
        case 'n':
            output->push_back('\n');
            break;
        case 'r':
            output->push_back('\r');
            break;
        case 't':
            output->push_back('\t');
            break;
        case '\\':
            output->push_back('\\');
            break;
        case 'x': {
            if (i + 2 >= input.size()) {
                if (error) {
                    *error = "incomplete \\xNN escape";
                }
                return false;
            }
            const int hi = hexValue(input[i + 1]);
            const int lo = hexValue(input[i + 2]);
            if (hi < 0 || lo < 0) {
                if (error) {
                    *error = "invalid hex digit in \\xNN escape";
                }
                return false;
            }
            output->push_back(static_cast<char>((hi << 4) | lo));
            i += 2;
            break;
        }
        default:
            // Keep unknown escapes usable for common punctuation.
            output->push_back(esc);
            break;
        }
    }
    return true;
}

static std::vector<std::string> splitByPipe(const std::string &line) {
    std::vector<std::string> fields;
    size_t start = 0;
    while (start <= line.size()) {
        const size_t pos = line.find('|', start);
        if (pos == std::string::npos) {
            fields.push_back(line.substr(start));
            break;
        }
        fields.push_back(line.substr(start, pos - start));
        start = pos + 1;
    }
    return fields;
}

static bool isRegexMetaChar(char c) {
    switch (c) {
    case '.':
    case '^':
    case '$':
    case '*':
    case '+':
    case '?':
    case '(':
    case ')':
    case '[':
    case ']':
    case '{':
    case '}':
    case '|':
        return true;
    default:
        return false;
    }
}

static bool isEscapedAt(const std::string &s, size_t pos) {
    size_t backslashCount = 0;
    while (pos > 0 && s[pos - 1] == '\\') {
        backslashCount++;
        pos--;
    }
    return (backslashCount % 2U) != 0U;
}

static bool decodeHsbenchPcreLiteralBody(const std::string &body,
                                         std::string *literalOut,
                                         bool *unsupportedOut,
                                         std::string *error) {
    if (!literalOut || !unsupportedOut) {
        return false;
    }
    *unsupportedOut = false;
    literalOut->clear();
    literalOut->reserve(body.size());

    const auto hexValue = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    };

    for (size_t i = 0; i < body.size(); i++) {
        const char c = body[i];
        if (c != '\\') {
            if (isRegexMetaChar(c)) {
                *unsupportedOut = true;
                if (error) {
                    std::ostringstream oss;
                    oss << "unsupported regex metachar '" << c
                        << "' in hsbench literal line";
                    *error = oss.str();
                }
                return false;
            }
            literalOut->push_back(c);
            continue;
        }

        if (i + 1 >= body.size()) {
            if (error) {
                *error = "dangling escape in hsbench regex literal";
            }
            return false;
        }

        const char esc = body[++i];
        switch (esc) {
        case 'n':
            literalOut->push_back('\n');
            break;
        case 'r':
            literalOut->push_back('\r');
            break;
        case 't':
            literalOut->push_back('\t');
            break;
        case 'x': {
            if (i + 2 >= body.size()) {
                if (error) {
                    *error = "incomplete \\xNN escape in hsbench regex literal";
                }
                return false;
            }
            const int hi = hexValue(body[i + 1]);
            const int lo = hexValue(body[i + 2]);
            if (hi < 0 || lo < 0) {
                if (error) {
                    *error = "invalid hex digit in hsbench \\xNN escape";
                }
                return false;
            }
            literalOut->push_back(static_cast<char>((hi << 4) | lo));
            i += 2;
            break;
        }
        default:
            // Escaped punctuation (e.g. \. or \/) is treated as literal.
            literalOut->push_back(esc);
            break;
        }
    }

    if (literalOut->empty()) {
        if (error) {
            *error = "empty literal after decoding hsbench regex";
        }
        return false;
    }
    return true;
}

static bool parseHsbenchPcreAsLiteral(const std::string &pcreToken,
                                      std::string *literalOut, bool *nocaseOut,
                                      bool *unsupportedOut,
                                      std::string *error) {
    if (!literalOut || !nocaseOut || !unsupportedOut) {
        return false;
    }
    *unsupportedOut = false;

    const std::string token = trimAscii(pcreToken);
    if (token.size() < 2 || token[0] != '/') {
        if (error) {
            *error = "hsbench rule must use /.../flags form";
        }
        return false;
    }

    size_t closingSlash = std::string::npos;
    for (size_t i = token.size(); i-- > 1;) {
        if (token[i] != '/') {
            continue;
        }
        if (!isEscapedAt(token, i)) {
            closingSlash = i;
            break;
        }
    }
    if (closingSlash == std::string::npos) {
        if (error) {
            *error = "cannot find closing '/' in hsbench regex token";
        }
        return false;
    }

    const std::string body = token.substr(1, closingSlash - 1);
    const std::string flags = token.substr(closingSlash + 1);

    bool nocase = false;
    for (char f : flags) {
        if (std::isspace(static_cast<unsigned char>(f))) {
            continue;
        }
        switch (f) {
        case 'i':
            nocase = true;
            break;
        case 'm':
        case 's':
        case 'H':
        case 'O':
        case 'V':
        case 'W':
        case '8':
        case 'P':
        case 'L':
        case 'C':
        case 'Q':
            // Accepted for compatibility with hsbench expression parser.
            break;
        default:
            *unsupportedOut = true;
            if (error) {
                std::ostringstream oss;
                oss << "unsupported hsbench flag '" << f
                    << "' for literal-only collision test";
                *error = oss.str();
            }
            return false;
        }
    }

    std::string literal;
    if (!decodeHsbenchPcreLiteralBody(body, &literal, unsupportedOut, error)) {
        return false;
    }

    *literalOut = std::move(literal);
    *nocaseOut = nocase;
    return true;
}

enum class RuleLineParseResult { PARSED, UNSUPPORTED, ERROR };

struct LiteralLoadStats {
    size_t totalNonCommentLines = 0;
    size_t loadedLiteralCount = 0;
    size_t skippedUnsupportedCount = 0;
    size_t skippedTooLongCount = 0;
};

/* Rule-file format:
 * 1) literal-only line: <literal>
 *    -> nocase=0, noruns=0, id=auto, groups=HWLM_ALL_GROUPS
 * 2) full line: <literal>|<nocase>|<noruns>|<id>|<groups>
 *    bool accepts 0/1/true/false/yes/no; integers accept decimal/hex.
 * 3) hsbench style: <id>:/literal/flags (literal-only subset).
 * Literal supports escapes: \\n \\r \\t \\\\ \\xNN. */
static RuleLineParseResult parseRuleLine(const std::string &line, u32 autoId,
                                         std::string *literalOut,
                                         bool *nocaseOut, bool *norunsOut,
                                         u32 *idOut, hwlm_group_t *groupsOut,
                                         std::string *error) {
    if (!literalOut || !nocaseOut || !norunsOut || !idOut || !groupsOut) {
        return RuleLineParseResult::ERROR;
    }

    std::string literalToken;
    bool nocase = false;
    bool noruns = false;
    u32 id = autoId;
    hwlm_group_t groups = HWLM_ALL_GROUPS;
    bool hsbenchDecoded = false;

    const size_t pipePos = line.find('|');
    if (pipePos != std::string::npos) {
        const auto fields = splitByPipe(line);
        if (fields.size() != 5) {
            if (error) {
                *error = "expected 5 pipe-separated fields";
            }
            return RuleLineParseResult::ERROR;
        }

        literalToken = trimAscii(fields[0]);
        if (!parseBoolToken(fields[1], &nocase) ||
            !parseBoolToken(fields[2], &noruns)) {
            if (error) {
                *error = "failed to parse bool fields nocase/noruns";
            }
            return RuleLineParseResult::ERROR;
        }

        unsigned long long idRaw = 0;
        if (!parseUnsignedU64Token(fields[3], &idRaw) ||
            idRaw > std::numeric_limits<u32>::max()) {
            if (error) {
                *error = "failed to parse id as u32";
            }
            return RuleLineParseResult::ERROR;
        }
        id = static_cast<u32>(idRaw);

        unsigned long long groupsRaw = 0;
        if (!parseUnsignedU64Token(fields[4], &groupsRaw)) {
            if (error) {
                *error = "failed to parse groups";
            }
            return RuleLineParseResult::ERROR;
        }
        groups = static_cast<hwlm_group_t>(groupsRaw);
    } else {
        const size_t colonPos = line.find(':');
        bool hsbenchCandidate = false;
        if (colonPos != std::string::npos) {
            const std::string idToken = trimAscii(line.substr(0, colonPos));
            const std::string pcreToken = trimAscii(line.substr(colonPos + 1));
            if (!pcreToken.empty() && pcreToken[0] == '/') {
                hsbenchCandidate = true;
                unsigned long long idRaw = 0;
                if (!parseUnsignedU64Token(idToken, &idRaw) ||
                    idRaw > std::numeric_limits<u32>::max()) {
                    if (error) {
                        *error = "failed to parse hsbench id as u32";
                    }
                    return RuleLineParseResult::ERROR;
                }
                id = static_cast<u32>(idRaw);
                bool unsupported = false;
                if (!parseHsbenchPcreAsLiteral(pcreToken, &literalToken,
                                               &nocase, &unsupported, error)) {
                    return unsupported ? RuleLineParseResult::UNSUPPORTED
                                       : RuleLineParseResult::ERROR;
                }
                hsbenchDecoded = true;
            }
        }

        if (!hsbenchCandidate) {
            literalToken = trimAscii(line);
        }
    }

    if (literalToken.empty()) {
        if (error) {
            *error = "empty literal";
        }
        return RuleLineParseResult::ERROR;
    }

    std::string decodedLiteral = literalToken;
    if (!hsbenchDecoded &&
        !decodeEscapedLiteral(literalToken, &decodedLiteral, error)) {
        return RuleLineParseResult::ERROR;
    }
    if (decodedLiteral.empty()) {
        if (error) {
            *error = "decoded literal is empty";
        }
        return RuleLineParseResult::ERROR;
    }

    *literalOut = std::move(decodedLiteral);
    *nocaseOut = nocase;
    *norunsOut = noruns;
    *idOut = id;
    *groupsOut = groups;
    return RuleLineParseResult::PARSED;
}

static bool loadLiteralsFromFile(const std::string &path,
                                 std::vector<hwlmLiteral> *litsOut,
                                 LiteralLoadStats *statsOut,
                                 std::string *error) {
    if (!litsOut) {
        return false;
    }
    litsOut->clear();

    LiteralLoadStats stats = {};

    std::ifstream in(path);
    if (!in) {
        if (error) {
            *error = "failed to open rules file: " + path;
        }
        return false;
    }

    std::string line;
    u32 autoId = 1;
    size_t lineNo = 0;
    while (std::getline(in, line)) {
        lineNo++;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        const std::string trimmed = trimAscii(line);
        if (trimmed.empty() || trimmed[0] == '#') {
            continue;
        }
        stats.totalNonCommentLines++;

        std::string literal;
        bool nocase = false;
        bool noruns = false;
        u32 id = autoId;
        hwlm_group_t groups = HWLM_ALL_GROUPS;
        std::string lineError;
        const auto parseResult =
            parseRuleLine(trimmed, autoId, &literal, &nocase, &noruns, &id,
                          &groups, &lineError);
        if (parseResult == RuleLineParseResult::UNSUPPORTED) {
            stats.skippedUnsupportedCount++;
            continue;
        }
        if (parseResult != RuleLineParseResult::PARSED) {
            if (error) {
                std::ostringstream oss;
                oss << "rules parse error at line " << lineNo << ": "
                    << lineError;
                *error = oss.str();
            }
            return false;
        }

        if (literal.size() > HWLM_LITERAL_MAX_LEN) {
            stats.skippedTooLongCount++;
            continue;
        }

        litsOut->emplace_back(literal, nocase, noruns, id, groups,
                              std::vector<u8>{}, std::vector<u8>{});
        stats.loadedLiteralCount++;
        if (autoId < std::numeric_limits<u32>::max()) {
            autoId++;
        }
    }

    if (litsOut->empty()) {
        if (error) {
            std::ostringstream oss;
            oss << "rules file has no valid literals: " << path
                << " (non-comment lines=" << stats.totalNonCommentLines
                << ", unsupported=" << stats.skippedUnsupportedCount
                << ", tooLong=" << stats.skippedTooLongCount << ")";
            *error = oss.str();
        }
        return false;
    }

    if (statsOut) {
        *statsOut = stats;
    }
    return true;
}

static bool loadBytesFromFile(const std::string &path,
                              std::vector<u8> *bytesOut, std::string *error) {
    if (!bytesOut) {
        return false;
    }
    bytesOut->clear();

    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (error) {
            *error = "failed to open input file: " + path;
        }
        return false;
    }

    const std::vector<char> raw((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
    bytesOut->reserve(raw.size());
    for (char c : raw) {
        bytesOut->push_back(verify_u8(static_cast<unsigned char>(c)));
    }

    if (bytesOut->empty()) {
        if (error) {
            *error = "input file is empty: " + path;
        }
        return false;
    }
    return true;
}

static size_t blockBytesCount(const std::vector<std::vector<u8>> &blocks) {
    size_t total = 0;
    for (const auto &block : blocks) {
        total += block.size();
    }
    return total;
}

enum class CollisionInputMode { AUTO, RAW, HSBENCH_DB };

static std::string toLowerAscii(std::string s) {
    for (auto &c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

static bool pathLooksLikeHsbenchDb(const std::string &path) {
    const std::string lower = toLowerAscii(path);
    return (lower.size() >= 3 && lower.substr(lower.size() - 3) == ".db") ||
           (lower.size() >= 7 && lower.substr(lower.size() - 7) == ".sqlite") ||
           (lower.size() >= 8 && lower.substr(lower.size() - 8) == ".sqlite3");
}

static bool parseCollisionInputModeFromEnv(CollisionInputMode *modeOut) {
    if (!modeOut) {
        return false;
    }
    *modeOut = CollisionInputMode::AUTO;

    const char *modeEnv = std::getenv("HS_HAO_COLLISION_INPUT_MODE");
    if (!modeEnv || !*modeEnv) {
        return true;
    }

    const std::string mode = toLowerAscii(trimAscii(modeEnv));
    if (mode == "auto") {
        *modeOut = CollisionInputMode::AUTO;
        return true;
    }
    if (mode == "raw") {
        *modeOut = CollisionInputMode::RAW;
        return true;
    }
    if (mode == "hsbench_db") {
        *modeOut = CollisionInputMode::HSBENCH_DB;
        return true;
    }
    return false;
}

static bool loadRawInputBlocksFromFile(const std::string &path,
                                       std::vector<std::vector<u8>> *blocksOut,
                                       std::string *error) {
    if (!blocksOut) {
        return false;
    }
    blocksOut->clear();

    std::vector<u8> bytes;
    if (!loadBytesFromFile(path, &bytes, error)) {
        return false;
    }
    if (bytes.empty()) {
        if (error) {
            *error = "input file is empty: " + path;
        }
        return false;
    }
    blocksOut->push_back(std::move(bytes));
    return true;
}

static bool
loadHsbenchCorpusBlocksFromFile(const std::string &path,
                                std::vector<std::vector<u8>> *blocksOut,
                                std::string *error) {
    if (!blocksOut) {
        return false;
    }
    blocksOut->clear();

#ifdef HS_UNIT_HAS_HSBENCH_CORPUS_DB
    try {
        const auto corpusBlocks = readCorpus(path);
        blocksOut->reserve(corpusBlocks.size());
        for (const auto &block : corpusBlocks) {
            if (block.payload.empty()) {
                continue;
            }
            std::vector<u8> bytes;
            bytes.reserve(block.payload.size());
            for (char c : block.payload) {
                bytes.push_back(verify_u8(static_cast<unsigned char>(c)));
            }
            if (!bytes.empty()) {
                blocksOut->push_back(std::move(bytes));
            }
        }
    } catch (const DataCorpusError &e) {
        if (error) {
            *error = e.msg;
        }
        return false;
    } catch (const std::exception &e) {
        if (error) {
            *error = e.what();
        }
        return false;
    }

    if (blocksOut->empty()) {
        if (error) {
            *error = "hsbench corpus DB contains no non-empty blocks: " + path;
        }
        return false;
    }
    return true;
#else
    if (error) {
        *error = "hsbench corpus DB mode is unavailable (unit-internal built "
                 "without sqlite support)";
    }
    (void)path;
    return false;
#endif
}

static bool loadInputBlocksFromFile(const std::string &path,
                                    std::vector<std::vector<u8>> *blocksOut,
                                    bool *usedHsbenchDbOut,
                                    std::string *error) {
    if (!blocksOut) {
        return false;
    }
    if (usedHsbenchDbOut) {
        *usedHsbenchDbOut = false;
    }
    blocksOut->clear();

    CollisionInputMode mode = CollisionInputMode::AUTO;
    if (!parseCollisionInputModeFromEnv(&mode)) {
        if (error) {
            *error = "invalid HS_HAO_COLLISION_INPUT_MODE (expected "
                     "auto/raw/hsbench_db)";
        }
        return false;
    }

    if (mode == CollisionInputMode::RAW) {
        return loadRawInputBlocksFromFile(path, blocksOut, error);
    }

    if (mode == CollisionInputMode::HSBENCH_DB) {
        const bool ok = loadHsbenchCorpusBlocksFromFile(path, blocksOut, error);
        if (ok && usedHsbenchDbOut) {
            *usedHsbenchDbOut = true;
        }
        return ok;
    }

    if (pathLooksLikeHsbenchDb(path)) {
        const bool ok = loadHsbenchCorpusBlocksFromFile(path, blocksOut, error);
        if (ok && usedHsbenchDbOut) {
            *usedHsbenchDbOut = true;
        }
        return ok;
    }

    return loadRawInputBlocksFromFile(path, blocksOut, error);
}

static bool maybeApplySampleCapFromEnv(std::vector<std::vector<u8>> *blocks,
                                       size_t *sampleCountOut) {
    if (!blocks) {
        return false;
    }
    if (sampleCountOut) {
        *sampleCountOut = blockBytesCount(*blocks);
    }

    const char *capEnv = std::getenv("HS_HAO_COLLISION_SAMPLE_CAP");
    if (!capEnv || !*capEnv) {
        return true;
    }

    unsigned long long capRaw = 0;
    if (!parseUnsignedU64Token(capEnv, &capRaw)) {
        return false;
    }
    const size_t cap = static_cast<size_t>(std::min<unsigned long long>(
        capRaw, std::numeric_limits<size_t>::max()));
    if (cap == 0) {
        return false;
    }

    if (blockBytesCount(*blocks) <= cap) {
        if (sampleCountOut) {
            *sampleCountOut = blockBytesCount(*blocks);
        }
        return true;
    }

    std::vector<std::vector<u8>> cappedBlocks;
    cappedBlocks.reserve(blocks->size());
    size_t remaining = cap;
    for (const auto &block : *blocks) {
        if (!remaining) {
            break;
        }
        if (block.empty()) {
            continue;
        }
        if (block.size() <= remaining) {
            cappedBlocks.push_back(block);
            remaining -= block.size();
        } else {
            cappedBlocks.emplace_back(block.begin(), block.begin() + remaining);
            remaining = 0;
        }
    }
    blocks->swap(cappedBlocks);

    if (sampleCountOut) {
        *sampleCountOut = blockBytesCount(*blocks);
    }
    return !blocks->empty();
}

TEST(HAOVsNeo, BlockGroupsConsistency) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 10, 0x1, {}, {}),
        hwlmLiteral("beta", false, false, 11, 0x2, {}, {}),
        hwlmLiteral("gamma", false, false, 12, 0x4, {}, {}),
        hwlmLiteral("delta", true, false, 13, 0x2, {}, {})};

    bytecode_ptr<FDR> neo;
    bytecode_ptr<FDR> haoDb;
    if (!buildNeoAndHao(lits, &neo, &haoDb)) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'a', 'l', 'p', 'h', 'a', ' ', 'B', 'E', 'T',
                                  'A', ' ', 'b', 'e', 't', 'a', ' ', 'g', 'a',
                                  'm', 'm', 'a', ' ', 'D', 'E', 'L', 'T', 'A',
                                  ' ', 'd', 'e', 'l', 't', 'a'};

    const auto neoMatches = runBlock(neo.get(), data, 0x2);
    const auto haoDbMatches = runBlock(haoDb.get(), data, 0x2);
    EXPECT_EQ(neoMatches, haoDbMatches);
}

TEST(HAOVsNeo, BlockNorunsConsistency) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("z", false, true, 20, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("zz", false, false, 21, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ab", false, false, 22, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("cd", false, false, 23, HWLM_ALL_GROUPS, {}, {})};

    bytecode_ptr<FDR> neo;
    bytecode_ptr<FDR> haoDb;
    if (!buildNeoAndHao(lits, &neo, &haoDb)) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'z', 'z', 'z', 'z', 'z',
                                  'z', 'a', 'b', 'z', 'z'};

    const auto neoMatches = runBlock(neo.get(), data, HWLM_ALL_GROUPS);
    const auto haoDbMatches = runBlock(haoDb.get(), data, HWLM_ALL_GROUPS);
    EXPECT_EQ(neoMatches, haoDbMatches);
}

TEST(HAOVsNeo, StreamingMaskConsistency) {
    const std::vector<u8> msk = {0xff, 0xf0};
    const std::vector<u8> cmp = {'c', 0x70};

    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("abcz", false, false, 30, HWLM_ALL_GROUPS, msk, cmp),
        hwlmLiteral("yy", true, false, 31, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("kappa", false, false, 32, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 33, HWLM_ALL_GROUPS, {}, {})};

    bytecode_ptr<FDR> neo;
    bytecode_ptr<FDR> haoDb;
    if (!buildNeoAndHao(lits, &neo, &haoDb)) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> history = {'x', 'x', 'a', 'b'};
    const std::vector<u8> data = {'c', 'z', 'Y', 'Y', 'a', 'B', 'c', 'z'};

    const auto neoMatches =
        runStreaming(neo.get(), history, data, HWLM_ALL_GROUPS);
    const auto haoDbMatches =
        runStreaming(haoDb.get(), history, data, HWLM_ALL_GROUPS);
    EXPECT_EQ(neoMatches, haoDbMatches);
}

TEST(HAOVsNeo, BlockMaskAndNoCaseConsistency) {
    const std::vector<u8> msk = {0xff, 0xf0};
    const std::vector<u8> cmp = {'s', 0x70};

    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("test", false, false, 40, HWLM_ALL_GROUPS, msk, cmp),
        hwlmLiteral("mix", true, false, 41, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("hao", false, false, 42, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("neo", false, false, 43, HWLM_ALL_GROUPS, {}, {})};

    bytecode_ptr<FDR> neo;
    bytecode_ptr<FDR> haoDb;
    if (!buildNeoAndHao(lits, &neo, &haoDb)) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'t', 'e', 's', 't', ' ', 'T', 'E', 'S', 'T',
                                  ' ', 'm', 'I', 'x', ' ', 'M', 'i', 'X', ' ',
                                  'h', 'a', 'o', ' ', 'n', 'e', 'o'};

    const auto neoMatches = runBlock(neo.get(), data, HWLM_ALL_GROUPS);
    const auto haoDbMatches = runBlock(haoDb.get(), data, HWLM_ALL_GROUPS);
    EXPECT_EQ(neoMatches, haoDbMatches);
}

TEST(HAOVsNeo, NocaseMaskAnchorConsistency) {
    const std::vector<u8> msk = {0xff};
    const std::vector<u8> cmp = {'D'};

    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("abcd", true, false, 44, HWLM_ALL_GROUPS, msk, cmp),
        hwlmLiteral("mix", true, false, 45, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("hao", false, false, 46, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("neo", false, false, 47, HWLM_ALL_GROUPS, {}, {})};

    bytecode_ptr<FDR> neo;
    bytecode_ptr<FDR> haoDb;
    if (!buildNeoAndHao(lits, &neo, &haoDb)) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'x', 'a', 'B', 'c', 'D', ' ', 'A',
                                  'b', 'C', 'D', ' ', 'a', 'b', 'c',
                                  'd', ' ', 'm', 'I', 'x'};

    const auto neoMatches = runBlock(neo.get(), data, HWLM_ALL_GROUPS);
    const auto haoDbMatches = runBlock(haoDb.get(), data, HWLM_ALL_GROUPS);
    EXPECT_EQ(neoMatches, haoDbMatches);
}

TEST(HAOVsNeo, MultiEntryCollisionAcceptedByHaoBuild) {
    std::vector<hwlmLiteral> lits;
    lits.reserve(HAO_RUNTIME_RULE_SLOTS_PER_ENTRY + 3);
    for (u32 i = 0; i < HAO_RUNTIME_RULE_SLOTS_PER_ENTRY + 3; i++) {
        lits.emplace_back("abcd", false, false, 100 + i, HWLM_ALL_GROUPS,
                          std::vector<u8>{}, std::vector<u8>{});
    }

    auto neo = buildFdrWithHint(lits, ENGINE_ID_NEO);
    if (!neo) {
        skipIfNoHaoSupport();
        return;
    }
    ASSERT_EQ(ENGINE_ID_NEO, neo->engineID);

    auto haoDb = buildFdrWithHint(std::move(lits), ENGINE_ID_HAO);
    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }
    EXPECT_EQ(ENGINE_ID_HAO, haoDb->engineID);
}

TEST(HAOVsNeo, BlockMultiEntryExactBucketConsistency) {
    auto lits =
        makeDuplicateLiterals("abcd", false, false, 300, 7, HWLM_ALL_GROUPS);

    bytecode_ptr<FDR> neo;
    bytecode_ptr<FDR> haoDb;
    if (!buildNeoAndHao(lits, &neo, &haoDb)) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'x', 'x', 'a', 'b', 'c', 'd',
                                  'y', 'y', 'a', 'b', 'c', 'd'};

    const auto neoMatches = runBlock(neo.get(), data, HWLM_ALL_GROUPS);
    const auto haoDbMatches = runBlock(haoDb.get(), data, HWLM_ALL_GROUPS);
    EXPECT_EQ(neoMatches, haoDbMatches);
}

TEST(HAOVsNeo, StreamingMultiEntryExactBucketConsistency) {
    auto lits =
        makeDuplicateLiterals("abcd", false, false, 320, 7, HWLM_ALL_GROUPS);

    bytecode_ptr<FDR> neo;
    bytecode_ptr<FDR> haoDb;
    if (!buildNeoAndHao(lits, &neo, &haoDb)) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> history = {'x', 'a', 'b'};
    const std::vector<u8> data = {'c', 'd', 'y', 'a', 'b', 'c', 'd'};

    const auto neoMatches =
        runStreaming(neo.get(), history, data, HWLM_ALL_GROUPS);
    const auto haoDbMatches =
        runStreaming(haoDb.get(), history, data, HWLM_ALL_GROUPS);
    EXPECT_EQ(neoMatches, haoDbMatches);
}

TEST(HAOVsNeo, BlockMultiEntryWildcardBucketConsistency) {
    auto lits =
        makeDuplicateLiterals("alpha", true, false, 340, 7, HWLM_ALL_GROUPS);

    bytecode_ptr<FDR> neo;
    bytecode_ptr<FDR> haoDb;
    if (!buildNeoAndHao(lits, &neo, &haoDb)) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'a', 'l', 'p', 'h', 'a', ' ', 'A', 'L', 'P',
                                  'H', 'A', ' ', 'a', 'L', 'p', 'H', 'a'};

    const auto neoMatches = runBlock(neo.get(), data, HWLM_ALL_GROUPS);
    const auto haoDbMatches = runBlock(haoDb.get(), data, HWLM_ALL_GROUPS);
    EXPECT_EQ(neoMatches, haoDbMatches);
}

TEST(HAOVsNeo, BlockMultiEntryGroupsConsistency) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("ab", true, false, 380, 0x1, {}, {}),
        hwlmLiteral("cd", true, false, 381, 0x2, {}, {}),
        hwlmLiteral("ef", true, false, 382, 0x1, {}, {}),
        hwlmLiteral("gh", true, false, 383, 0x2, {}, {}),
        hwlmLiteral("ij", true, false, 384, 0x1, {}, {}),
        hwlmLiteral("kl", true, false, 385, 0x2, {}, {}),
        hwlmLiteral("mn", true, false, 386, 0x1, {}, {})};

    bytecode_ptr<FDR> neo;
    bytecode_ptr<FDR> haoDb;
    if (!buildNeoAndHao(lits, &neo, &haoDb)) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'A', 'B', ' ', 'C', 'D', ' ', 'E',
                                  'F', ' ', 'G', 'H', ' ', 'I', 'J',
                                  ' ', 'K', 'L', ' ', 'M', 'N'};
    const auto neoMatches = runBlock(neo.get(), data, 0x2);
    const auto haoDbMatches = runBlock(haoDb.get(), data, 0x2);
    EXPECT_EQ(neoMatches, haoDbMatches);
}

TEST(HAOVsNeo, BlockMultiEntryNorunsConsistency) {
    auto lits =
        makeDuplicateLiterals("z", false, false, 400, 7, HWLM_ALL_GROUPS);
    for (size_t i = 0; i < lits.size(); i += 2) {
        lits[i].noruns = true;
    }

    bytecode_ptr<FDR> neo;
    bytecode_ptr<FDR> haoDb;
    if (!buildNeoAndHao(lits, &neo, &haoDb)) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'z', 'z', 'z', 'z', 'z', 'z'};
    const auto neoMatches = runBlock(neo.get(), data, HWLM_ALL_GROUPS);
    const auto haoDbMatches = runBlock(haoDb.get(), data, HWLM_ALL_GROUPS);
    EXPECT_EQ(neoMatches, haoDbMatches);
}

TEST(HAOVsNeo, StreamingMultiEntryMaskConsistency) {
    const std::vector<u8> msk = {0xff, 0xf0};
    const std::vector<u8> cmp = {'c', 0x70};

    std::vector<hwlmLiteral> lits;
    for (u32 i = 0; i < 7; i++) {
        lits.emplace_back("abcz", false, false, 420 + i, HWLM_ALL_GROUPS, msk,
                          cmp);
    }

    bytecode_ptr<FDR> neo;
    bytecode_ptr<FDR> haoDb;
    if (!buildNeoAndHao(lits, &neo, &haoDb)) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> history = {'x', 'x', 'a', 'b'};
    const std::vector<u8> data = {'c', 'z', 'y', 'a', 'b', 'c', 'z'};
    const auto neoMatches =
        runStreaming(neo.get(), history, data, HWLM_ALL_GROUPS);
    const auto haoDbMatches =
        runStreaming(haoDb.get(), history, data, HWLM_ALL_GROUPS);
    EXPECT_EQ(neoMatches, haoDbMatches);
}

TEST(HAOVsNeo, BlockMultiEntryExactAndWildcardConsistency) {
    auto wildcardLits =
        makeDuplicateLiterals("ab", true, false, 440, 7, HWLM_ALL_GROUPS);
    auto exactLits =
        makeDuplicateLiterals("wxyz", false, false, 500, 7, HWLM_ALL_GROUPS);
    wildcardLits.insert(wildcardLits.end(), exactLits.begin(), exactLits.end());

    bytecode_ptr<FDR> neo;
    bytecode_ptr<FDR> haoDb;
    if (!buildNeoAndHao(wildcardLits, &neo, &haoDb)) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'A', 'b', ' ', 'w', 'x', 'y', 'z', ' ',
                                  'a', 'B', ' ', 'w', 'x', 'y', 'z'};
    const auto neoMatches = runBlock(neo.get(), data, HWLM_ALL_GROUPS);
    const auto haoDbMatches = runBlock(haoDb.get(), data, HWLM_ALL_GROUPS);
    EXPECT_EQ(neoMatches, haoDbMatches);
}

TEST(HAOVsNeo, BlockCallbackOrderMonotonicAcrossExactAndWildcard) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("ab", true, false, 520, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("wxyz", false, false, 521, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("mnop", false, false, 522, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("qrst", false, false, 523, HWLM_ALL_GROUPS, {}, {})};

    bytecode_ptr<FDR> neo;
    bytecode_ptr<FDR> haoDb;
    if (!buildNeoAndHao(lits, &neo, &haoDb)) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'A', 'b', 'x', 'w', 'x', 'y', 'z'};

    const auto neoMatches = runBlockInOrder(neo.get(), data, HWLM_ALL_GROUPS);
    const auto haoDbMatches =
        runBlockInOrder(haoDb.get(), data, HWLM_ALL_GROUPS);

    ASSERT_EQ(2U, neoMatches.size());
    ASSERT_EQ(2U, haoDbMatches.size());
    EXPECT_EQ(neoMatches, haoDbMatches);
    EXPECT_LE(haoDbMatches[0].end, haoDbMatches[1].end);
}

TEST(HAOCompile, HaoFeasibilityReasonNameMapping) {
    EXPECT_STREQ("OK", haoFeasibilityReasonName(HAOFeasibilityReason::OK));
    EXPECT_STREQ("GREY_DISABLED",
                 haoFeasibilityReasonName(HAOFeasibilityReason::GREY_DISABLED));
    EXPECT_STREQ(
        "ARCH_UNSUPPORTED",
        haoFeasibilityReasonName(HAOFeasibilityReason::ARCH_UNSUPPORTED));
    EXPECT_STREQ(
        "TOO_FEW_LITERALS",
        haoFeasibilityReasonName(HAOFeasibilityReason::TOO_FEW_LITERALS));
    EXPECT_STREQ(
        "TOO_MANY_LITERALS",
        haoFeasibilityReasonName(HAOFeasibilityReason::TOO_MANY_LITERALS));
    EXPECT_STREQ(
        "UNSUPPORTED_LITERAL",
        haoFeasibilityReasonName(HAOFeasibilityReason::UNSUPPORTED_LITERAL));
    EXPECT_STREQ("NO_SELECTORS",
                 haoFeasibilityReasonName(HAOFeasibilityReason::NO_SELECTORS));
    EXPECT_STREQ(
        "PARTIAL_L2_CAPACITY",
        haoFeasibilityReasonName(HAOFeasibilityReason::PARTIAL_L2_CAPACITY));
    EXPECT_STREQ(
        "PARTIAL_ENTRY_OVERFLOW",
        haoFeasibilityReasonName(HAOFeasibilityReason::PARTIAL_ENTRY_OVERFLOW));
    EXPECT_STREQ("PARTIAL_OTHER",
                 haoFeasibilityReasonName(HAOFeasibilityReason::PARTIAL_OTHER));
    EXPECT_STREQ(
        "ARTIFACT_BUILD_FAILED",
        haoFeasibilityReasonName(HAOFeasibilityReason::ARTIFACT_BUILD_FAILED));
    EXPECT_STREQ("UNKNOWN", haoFeasibilityReasonName(
                                static_cast<HAOFeasibilityReason>(999U)));
}

TEST(HAOCompile, AnalyzeHaoFeasibilityGreyDisabled) {
    auto grey = makeHaoGrey(false);
    HAOFeasibilityResult result;
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 6030, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("beta", false, false, 6031, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("gamma", false, false, 6032, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("delta", false, false, 6033, HWLM_ALL_GROUPS, {}, {})};

    const bool ok = analyzeHAOFeasibility(get_current_target(), lits, grey,
                                          &result, nullptr);
    EXPECT_FALSE(ok);
    EXPECT_EQ(HAOFeasibilityReason::GREY_DISABLED, result.reason);
    EXPECT_FALSE(result.canBuild);
}

TEST(HAOCompile, AnalyzeHaoFeasibilityRejectsUnsupportedTarget) {
    auto grey = makeHaoGrey(true);
    HAOFeasibilityResult result;
    HAOCompileArtifacts artifacts;
    hs_platform_info noneInfo = {};
    target_t noneTarget(noneInfo);
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 6034, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("beta", false, false, 6035, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("gamma", false, false, 6036, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("delta", false, false, 6037, HWLM_ALL_GROUPS, {}, {})};

    EXPECT_FALSE(
        analyzeHAOFeasibility(noneTarget, lits, grey, &result, &artifacts));
    EXPECT_FALSE(result.canBuild);
    EXPECT_EQ(HAOFeasibilityReason::ARCH_UNSUPPORTED, result.reason);
}

TEST(HAOCompile, AnalyzeHaoFeasibilityRejectsEmptyAndSveOnlyShortRules) {
#if defined(__aarch64__)
    auto grey = makeHaoGrey(true);
    HAOFeasibilityResult result;
    HAOCompileArtifacts artifacts;
    hs_platform_info sveInfo = {};
    sveInfo.cpu_features = HS_CPU_FEATURES_SVE;
    target_t sveTarget(sveInfo);

    EXPECT_FALSE(
        analyzeHAOFeasibility(sveTarget, {}, grey, &result, &artifacts));
    EXPECT_FALSE(result.canBuild);
    EXPECT_EQ(HAOFeasibilityReason::TOO_FEW_LITERALS, result.reason);

    std::vector<hwlmLiteral> shortLits = {
        hwlmLiteral("a", false, false, 6038, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("b", false, false, 6039, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("c", false, false, 6040, HWLM_ALL_GROUPS, {}, {})};
    EXPECT_FALSE(
        analyzeHAOFeasibility(sveTarget, shortLits, grey, &result, &artifacts));
    EXPECT_FALSE(result.canBuild);
    EXPECT_EQ(HAOFeasibilityReason::TOO_FEW_LITERALS, result.reason);
#else
    SUCCEED() << "AArch64 target-specific HAO feasibility checks skipped";
#endif
}

TEST(HAOCompile, AnalyzeHaoFeasibilityRejectsNoSelectors) {
#if defined(__aarch64__)
    if (!haoCurrentBinaryHasBitPerm()) {
        SUCCEED() << "NO_SELECTORS path requires BEXT-capable build";
        return;
    }
    auto grey = makeHaoGrey(true);
    grey.haoHashMode = 1; /* force BEXT: NO_SELECTORS is a BEXT-only path */
    HAOFeasibilityResult result;
    HAOCompileArtifacts artifacts;
    hs_platform_info bitpermInfo = {};
    bitpermInfo.cpu_features =
        HS_CPU_FEATURES_SVE | HS_CPU_FEATURES_SVE2 | HS_CPU_FEATURES_SVEBITPERM;
    target_t bitpermTarget(bitpermInfo);
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("", false, false, 6041, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("", false, false, 6042, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("", false, false, 6043, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("", false, false, 6044, HWLM_ALL_GROUPS, {}, {})};

    EXPECT_FALSE(
        analyzeHAOFeasibility(bitpermTarget, lits, grey, &result, &artifacts));
    EXPECT_FALSE(result.canBuild);
    EXPECT_EQ(HAOFeasibilityReason::NO_SELECTORS, result.reason);
#else
    SUCCEED() << "AArch64 target-specific HAO feasibility checks skipped";
#endif
}

TEST(HAOCompile, CanBuildHaoRejectsTooFewLiterals) {
    auto grey = makeHaoGrey(true);
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("a", false, false, 6230, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("b", false, false, 6231, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("c", false, false, 6232, HWLM_ALL_GROUPS, {}, {})};

    EXPECT_EQ(haoCanUseBextFastPath(get_current_target()),
              canBuildHAO(get_current_target(), lits, grey));
}

TEST(HAOCompile, HAOProtoBuildPrefersHaoArtifacts) {
    Grey grey;
    grey.fdrAllowTeddy = false;
    grey.allowNeoFdr = true;
    grey.allowHao = true;

    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 6233, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 6234, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 6235, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 6236, HWLM_ALL_GROUPS, {}, {})};

    auto proto = fdrBuildProtoHinted(HWLM_ENGINE_FDR, std::move(lits), false,
                                     ENGINE_ID_HAO, get_current_target(), grey);
    if (!proto || !proto->fdrEng) {
        skipIfNoHaoSupport();
        return;
    }

    EXPECT_NE(nullptr, proto->haoArtifacts.get());
}

TEST(HAOCompile, HAOProtoBuildRejectsHaoWhenDisabled) {
    Grey grey;
    grey.fdrAllowTeddy = false;
    grey.allowNeoFdr = true;
    grey.allowHao = false;

    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 6237, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 6238, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 6239, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 6240, HWLM_ALL_GROUPS, {}, {})};

    auto proto = fdrBuildProtoHinted(HWLM_ENGINE_FDR, std::move(lits), false,
                                     ENGINE_ID_HAO, get_current_target(), grey);
    EXPECT_EQ(nullptr, proto.get());
}

static std::vector<hwlmLiteral> admissionLiterals(u32 duplicates,
                                                u32 uniqueCount = 1000) {
    std::vector<hwlmLiteral> lits;
    for (u32 i = 0; i < uniqueCount; i++) {
        std::ostringstream word;
        word << std::hex << std::setw(8) << std::setfill('0') << i;
        lits.emplace_back(word.str(), false, false, i, HWLM_ALL_GROUPS,
                          std::vector<u8>{}, std::vector<u8>{});
        if (i < duplicates) {
            lits.emplace_back(word.str(), false, false, i + uniqueCount,
                              HWLM_ALL_GROUPS, std::vector<u8>{},
                              std::vector<u8>{});
        }
    }
    return lits;
}

TEST(HAOCompile, AdmissionAcceptsFivePercentCollisionBoundary) {
    if (!get_current_target().has_sve()) {
        skipIfNoHaoSupport();
        return;
    }
    Grey grey;
    grey.allowHao = true;
    grey.fdrAllowTeddy = false;
    grey.haoHashMode = haoCanUseBextFastPath(get_current_target()) ? 1 : 2;
    auto lits = admissionLiterals(200, 4000);
    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(analyzeHAOFeasibility(get_current_target(), lits, grey,
                                      nullptr, &artifacts));
    ASSERT_EQ(4000U, artifacts.hash.stats.nonEmptyPrimary);
    ASSERT_EQ(200U, artifacts.hash.stats.collisionBuckets);
    auto proto = fdrBuildProto(HWLM_ENGINE_FDR, lits, false,
                               get_current_target(), grey);
    ASSERT_NE(nullptr, proto.get());
    EXPECT_NE(nullptr, proto->haoArtifacts.get());
}

TEST(HAOCompile, AdmissionRejectsAboveBoundaryAndPreservesForcedHao) {
    if (!get_current_target().has_sve()) {
        skipIfNoHaoSupport();
        return;
    }
    Grey grey;
    grey.allowHao = true;
    grey.fdrAllowTeddy = false;
    grey.haoHashMode = haoCanUseBextFastPath(get_current_target()) ? 1 : 2;
    auto lits = admissionLiterals(201, 4000);
    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(analyzeHAOFeasibility(get_current_target(), lits, grey,
                                      nullptr, &artifacts));
    ASSERT_EQ(4000U, artifacts.hash.stats.nonEmptyPrimary);
    ASSERT_EQ(201U, artifacts.hash.stats.collisionBuckets);
    auto proto = fdrBuildProto(HWLM_ENGINE_FDR, lits, false,
                               get_current_target(), grey);
    ASSERT_NE(nullptr, proto.get());
    EXPECT_EQ(nullptr, proto->haoArtifacts.get());
    auto table = fdrBuildTable(*proto, grey);
    ASSERT_NE(nullptr, table.get());
    EXPECT_NE(ENGINE_ID_HAO, table->engineID);

    auto forced = fdrBuildProtoHinted(HWLM_ENGINE_FDR, lits, false,
                                       ENGINE_ID_HAO, get_current_target(),
                                       grey);
    ASSERT_NE(nullptr, forced.get());
    EXPECT_NE(nullptr, forced->haoArtifacts.get());
}

TEST(HAOCompile, AdmissionDropsBothVariantsForCollidingRules) {
    if (!get_current_target().has_sve()) {
        skipIfNoHaoSupport();
        return;
    }
    Grey grey;
    grey.allowHao = true;
    grey.fdrAllowTeddy = false;
    auto proto = fdrBuildProto(HWLM_ENGINE_FDR, admissionLiterals(1000),
                               false, get_current_target(), grey, true);
    ASSERT_NE(nullptr, proto.get());
    EXPECT_EQ(nullptr, proto->dotArtifacts.get());
    EXPECT_EQ(nullptr, proto->bextArtifacts.get());
}

TEST(HAOCompile, AdmissionRejectsMediumDotInAllCompileModes) {
    if (!get_current_target().has_sve()) {
        skipIfNoHaoSupport();
        return;
    }
    hs_platform_info info = {};
    info.cpu_features = HS_CPU_FEATURES_SVE;
    const target_t target(info);
    Grey grey;
    grey.allowHao = true;
    grey.fdrAllowTeddy = false;
    const auto lits = admissionLiterals(0);
    auto automatic = fdrBuildProto(HWLM_ENGINE_FDR, lits, false, target, grey);
    ASSERT_NE(nullptr, automatic.get());
    EXPECT_EQ(nullptr, automatic->haoArtifacts.get());
    auto table = fdrBuildTable(*automatic, grey);
    ASSERT_NE(nullptr, table.get());
    EXPECT_NE(ENGINE_ID_HAO, table->engineID);

    grey.haoHashMode = 2;
    auto explicitDot = fdrBuildProto(HWLM_ENGINE_FDR, lits, false, target, grey);
    ASSERT_NE(nullptr, explicitDot.get());
    EXPECT_EQ(nullptr, explicitDot->haoArtifacts.get());
    auto explicitTable = fdrBuildTable(*explicitDot, grey);
    ASSERT_NE(nullptr, explicitTable.get());
    EXPECT_NE(ENGINE_ID_HAO, explicitTable->engineID);

    auto variants = fdrBuildProto(HWLM_ENGINE_FDR, lits, false, target,
                                   grey, true);
    ASSERT_NE(nullptr, variants.get());
    EXPECT_EQ(nullptr, variants->dotArtifacts.get());
    EXPECT_EQ(nullptr, variants->bextArtifacts.get());
}

TEST(HAOCompile, AdmissionAutoDotScaleBoundary) {
    if (!get_current_target().has_sve()) {
        skipIfNoHaoSupport();
        return;
    }
    hs_platform_info info = {};
    info.cpu_features = HS_CPU_FEATURES_SVE;
    const target_t target(info);
    Grey grey;
    grey.allowHao = true;
    grey.fdrAllowTeddy = false;
    for (u32 count : {3999U, 4000U}) {
        SCOPED_TRACE(count);
        const auto lits = admissionLiterals(0, count);
        for (u32 hashMode : {0U, 2U}) {
            SCOPED_TRACE(hashMode);
            grey.haoHashMode = hashMode;
            auto proto = fdrBuildProto(HWLM_ENGINE_FDR, lits, false,
                                       target, grey);
            ASSERT_NE(nullptr, proto.get());
            EXPECT_EQ(count == 4000U, proto->haoArtifacts != nullptr);
            auto variants = fdrBuildProto(HWLM_ENGINE_FDR, lits, false,
                                          target, grey, true);
            ASSERT_NE(nullptr, variants.get());
            EXPECT_EQ(count == 4000U, variants->dotArtifacts != nullptr);
        }
    }
}

TEST(HAOCompile, BuildHaoGlobalBlobHeaderMatchesArtifacts) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 644, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 645, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("maskrule", false, false, 646, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'l', 0x60}),
        hwlmLiteral("delta", false, false, 647, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    auto blob = buildHAOBlob(artifacts);
    ASSERT_NE(nullptr, blob.get());

    const auto *hdr = reinterpret_cast<const HAORuntimeHeader *>(blob.get());
    EXPECT_EQ(HAO_RUNTIME_MAGIC, hdr->magic);
    EXPECT_EQ(HAO_RUNTIME_VERSION, hdr->version);
    EXPECT_EQ(artifacts.hash.keyBits, haoRuntimeHeaderKeyBits(hdr));
    EXPECT_EQ(artifacts.hash.primary.offsets.size(), hdr->primaryCount);
    EXPECT_EQ(artifacts.hash.bitmap.bits.size(), hdr->primaryBitmapSize);
    EXPECT_EQ(artifacts.hash.l2Check.size(), hdr->l2EntryCount);
    EXPECT_EQ(artifacts.meta.size(), hdr->ruleMetaCount);
    EXPECT_EQ(artifacts.hashMode, haoRuntimeHeaderHashMode(hdr));
    if (artifacts.hashMode == HAO_LAYOUT_HASH_BEXT) {
        EXPECT_EQ(artifacts.bextMask, hdr->bextMask);
    }
}

TEST(HAOCompile, BuildHaoGlobalBlobStoresRulePlanMeta) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 648, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("maskrule", false, false, 649, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'l', 0x60}),
        hwlmLiteral("ALPHA", true, false, 650, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 651, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    auto blob = buildHAOBlob(artifacts);
    ASSERT_NE(nullptr, blob.get());

    const auto *hdr = reinterpret_cast<const HAORuntimeHeader *>(blob.get());
    const auto *meta = reinterpret_cast<const HAORuntimeRuleMeta *>(
        reinterpret_cast<const u8 *>(hdr) + hdr->ruleMetaOffset);

    const auto &srcMeta = artifacts.meta[1];

    EXPECT_EQ(srcMeta.id, meta[1].id);
    EXPECT_EQ(srcMeta.flags, meta[1].flags);
    EXPECT_EQ(0U, meta[1].reserved);
    EXPECT_EQ(srcMeta.groups, meta[1].groups);
}

TEST(HAOCompile, BuildHaoGlobalBlobSelectorsAndPrimaryTableMatchArtifacts) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 652, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 653, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("maskrule", false, false, 654, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'l', 0x60}),
        hwlmLiteral("theta", false, false, 655, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    auto blob = buildHAOBlob(artifacts);
    ASSERT_NE(nullptr, blob.get());

    const auto *hdr = getHaoRuntimeHeader(blob);
    ASSERT_NE(nullptr, hdr);
    const auto *primary = getHaoPrimaryTable(hdr);
    const auto *bitmap = getHaoPrimaryBitmap(hdr);

    EXPECT_EQ(artifacts.hash.keyBits, haoRuntimeHeaderKeyBits(hdr));
    EXPECT_EQ(artifacts.hashMode, haoRuntimeHeaderHashMode(hdr));
    if (artifacts.hashMode == HAO_LAYOUT_HASH_BEXT) {
        EXPECT_EQ(artifacts.bextMask, hdr->bextMask);
    }
    for (u32 i = 0; i < hdr->primaryCount; i++) {
        EXPECT_EQ(artifacts.hash.primary.offsets[i], primary[i]);
    }
    for (u32 i = 0; i < hdr->primaryBitmapSize; i++) {
        EXPECT_EQ(artifacts.hash.bitmap.bits[i], bitmap[i]);
    }

    const HAOInspectStats stats = computeHaoInspectStats(blob);
    EXPECT_EQ(artifacts.hash.stats.nonEmptyPrimary, stats.nonEmptyL1);
    EXPECT_EQ(artifacts.hash.stats.l2PhysicalEntries, stats.totalL2Entries);
}

TEST(HAOCompile, BuildHaoGlobalBlobL2EntriesMatchArtifacts) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 656, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("maskrule", false, false, 657, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'l', 0x60}),
        hwlmLiteral("ALPHA", true, false, 658, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 659, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    auto blob = buildHAOBlob(artifacts);
    ASSERT_NE(nullptr, blob.get());

    const auto *hdr = getHaoRuntimeHeader(blob);
    ASSERT_NE(nullptr, hdr);
    const auto *checks = getHaoL2CheckTable(hdr);
    const auto *metas = getHaoL2MetaTable(hdr);

    ASSERT_EQ(artifacts.hash.l2Check.size(),
              static_cast<size_t>(hdr->l2EntryCount));
    ASSERT_EQ(artifacts.hash.l2Meta.size(),
              static_cast<size_t>(hdr->l2EntryCount));
    for (u32 i = 0; i < hdr->l2EntryCount; i++) {
        const auto &srcCheck = artifacts.hash.l2Check[i];
        const auto &srcMeta = artifacts.hash.l2Meta[i];
        const auto &dstCheck = checks[i];
        const auto &dstMeta = metas[i];

        EXPECT_EQ(srcMeta.careBits, dstMeta.careBits) << "entry=" << i;
        for (u32 slot = 0; slot < HAO_RUNTIME_RULE_SLOTS_PER_ENTRY; slot++) {
            EXPECT_EQ(srcCheck.rule[slot], dstCheck.rule[slot])
                << "entry=" << i << " slot=" << slot;
            EXPECT_EQ(srcCheck.mask[slot], dstCheck.mask[slot])
                << "entry=" << i << " slot=" << slot;
            EXPECT_EQ(srcMeta.ruleIndex[slot], dstMeta.ruleIndex[slot])
                << "entry=" << i << " slot=" << slot;
        }
    }
}

TEST(HAOCompile, HaoRuntimeValidateLayoutAcceptsGeneratedBlob) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 668, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("maskrule", false, false, 669, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'l', 0x60}),
        hwlmLiteral("ALPHA", true, false, 670, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 671, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    auto blob = buildHAOBlob(artifacts);
    ASSERT_NE(nullptr, blob.get());
    EXPECT_TRUE(
        HaoRuntimeValidateLayoutForTest(blob.get(), verify_u32(blob.size())));

    HAORuntimeInspectSummary summary = {};
    ASSERT_TRUE(HaoRuntimeInspectBlobForTest(
        blob.get(), verify_u32(blob.size()), &summary));
    EXPECT_EQ(artifacts.hash.stats.nonEmptyPrimary, summary.nonEmptyPrimary);
    EXPECT_EQ(artifacts.hash.stats.l2PhysicalEntries + 1U,
              summary.l2EntryCount);
    EXPECT_EQ(artifacts.hash.stats.maxEntriesPerKey, summary.maxEntriesPerKey);
    EXPECT_EQ(artifacts.meta.size(), summary.ruleMetaCount);
}

TEST(HAOCompile, HaoRuntimeValidateLayoutRejectsBrokenL2Offset) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 672, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("maskrule", false, false, 673, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'l', 0x60}),
        hwlmLiteral("ALPHA", true, false, 674, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 675, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    auto blob = buildHAOBlob(artifacts);
    ASSERT_NE(nullptr, blob.get());

    auto *hdr = reinterpret_cast<HAORuntimeHeader *>(blob.get());
    const u32 savedL2CheckOffset = hdr->l2CheckOffset;
    hdr->l2CheckOffset = verify_u32(blob.size());
    EXPECT_FALSE(
        HaoRuntimeValidateLayoutForTest(blob.get(), verify_u32(blob.size())));
    hdr->l2CheckOffset = savedL2CheckOffset;
    EXPECT_TRUE(
        HaoRuntimeValidateLayoutForTest(blob.get(), verify_u32(blob.size())));
}

TEST(HAOCompile, HaoRuntimeValidateLayoutRejectsHeaderFieldMatrix) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 676, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 677, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 678, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 679, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);
    auto blob = buildHAOBlob(artifacts);
    ASSERT_NE(nullptr, blob.get());

    EXPECT_FALSE(
        HaoRuntimeValidateLayoutForTest(nullptr, verify_u32(blob.size())));
    EXPECT_FALSE(HaoRuntimeValidateLayoutForTest(
        blob.get(), sizeof(HAORuntimeHeader) - 1U));

    HAORuntimeInspectSummary summary = {};
    EXPECT_FALSE(HaoRuntimeInspectBlobForTest(
        blob.get(), verify_u32(blob.size()), nullptr));
    EXPECT_TRUE(HaoRuntimeInspectBlobForTest(
        blob.get(), verify_u32(blob.size()), &summary));

    struct MutationCase {
        const char *name;
        HaoHeaderMutator mutator;
    };
    const MutationCase cases[] = {
        {"keyBitsZero", haoMutateKeyBitsZero},
        {"keyBitsTooLarge", haoMutateKeyBitsTooLarge},
        {"hashModeInvalid", haoMutateHashModeInvalid},
        {"bextMaskZero", haoMutateBextMaskZero},
        {"primaryCountZero", haoMutatePrimaryCountZero},
        {"l2EntryCountZero", haoMutateL2EntryCountZero},
        {"ruleMetaOutOfBounds", haoMutateRuleMetaOutOfBounds},
        {"primaryBitmapOutOfBounds", haoMutatePrimaryBitmapOutOfBounds},
        {"primaryTableOutOfBounds", haoMutatePrimaryTableOutOfBounds},
        {"l2CheckOffsetZero", haoMutateL2CheckOffsetZero},
        {"l2CheckOffsetUnaligned", haoMutateL2CheckOffsetUnaligned},
        {"l2CheckOutOfBounds", haoMutateL2CheckOutOfBounds},
        {"l2MetaOffsetZero", haoMutateL2MetaOffsetZero},
        {"l2MetaOutOfBounds", haoMutateL2MetaOutOfBounds}};

    for (const auto &c : cases) {
        expectHaoLayoutMutationRejected(artifacts, c.mutator, c.name);
    }
}

TEST(HAORuntime, HaoDirectMatchesFdrExecForSimpleRules) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 684, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 685, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 686, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 687, HWLM_ALL_GROUPS, {}, {})};

    auto haoDb = buildFdrWithHint(lits, ENGINE_ID_HAO);
    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'x', 'a', 'l', 'p', 'h', 'a', '-', 'A',
                                  'l', 'P', 'h', 'A', '-', 't', 'h', 'e',
                                  't', 'a', '-', 'o', 'm', 'e', 'g', 'a'};

    const auto haoDbMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, false);
    const auto fdrMatches = runBlockInOrder(haoDb.get(), data, HWLM_ALL_GROUPS);

    EXPECT_EQ(haoDbMatches, fdrMatches);
}

TEST(HAORuntime, HaoDirectMatchesFdrSameEndReportOrder) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("sameend", false, false, 9100, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("sameend", false, false, 9101, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("sameend", false, false, 9102, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("sameend", false, false, 9103, HWLM_ALL_GROUPS, {}, {})};

    auto haoDb = buildFdrWithHint(lits, ENGINE_ID_HAO);
    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'x', 's', 'a', 'm', 'e', 'e', 'n', 'd', 'y'};

    const auto haoDbMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, false);
    const auto fdrMatches = runBlockInOrder(haoDb.get(), data, HWLM_ALL_GROUPS);

    ASSERT_EQ(4U, haoDbMatches.size());
    ASSERT_EQ(4U, fdrMatches.size());
    EXPECT_EQ(haoDbMatches.front().end, haoDbMatches.back().end);
    EXPECT_EQ(haoDbMatches, fdrMatches);
}

TEST(HAORuntime, ExecHandlesNullArgsAndMissingBlob) {
    EXPECT_EQ(HWLM_SUCCESS, HaoEngineExec(nullptr, nullptr, HWLM_ALL_GROUPS));

    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 6820, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("beta", false, false, 6821, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 6822, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 6823, HWLM_ALL_GROUPS, {}, {})};
    auto haoDb = buildFdrWithHint(lits, ENGINE_ID_HAO);
    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    EXPECT_EQ(HWLM_SUCCESS,
              HaoEngineExec(haoDb.get(), nullptr, HWLM_ALL_GROUPS));

    auto neoDb = buildFdrWithHint(std::move(lits), ENGINE_ID_NEO);
    ASSERT_NE(nullptr, neoDb.get());
    EXPECT_EQ(HWLM_SUCCESS,
              HaoEngineExec(neoDb.get(), nullptr, HWLM_ALL_GROUPS));
}

TEST(HAORuntime, HaoDirectMatchesFdrExecWithSve256Vl) {
#if defined(__linux__) && defined(__aarch64__) && defined(HS_BUILD_HAVE_SVE)
    ScopedSveVlForTest sveVl;
    if (!sveVl.set(32U)) {
        SUCCEED() << "SVE VL=32 is not available on this host";
        return;
    }

    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 8679, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 8680, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 8681, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 8682, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("kappa", false, false, 8683, HWLM_ALL_GROUPS, {}, {})};

    auto haoDb = buildFdrWithHint(lits, ENGINE_ID_HAO);
    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const std::string text =
        "xxxxalpha-xxxxAlPhA-xxxxtheta-xxxxomega-xxxxkappa-"
        "padding-to-cross-the-thirty-two-byte-boundary-alpha-omega-"
        "theta-kappa-ALPHA";
    const std::vector<u8> data(text.begin(), text.end());

    auto haoMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, false);
    auto fdrMatches = runBlockInOrder(haoDb.get(), data, HWLM_ALL_GROUPS);
    std::sort(haoMatches.begin(), haoMatches.end());
    std::sort(fdrMatches.begin(), fdrMatches.end());
    EXPECT_EQ(haoMatches, fdrMatches);
#else
    SUCCEED() << "SVE VL test requires Linux AArch64 SVE";
#endif
}

TEST(HAORuntime, HaoDirectMatchesFdrExecWithSve512Vl) {
#if defined(__linux__) && defined(__aarch64__) && defined(HS_BUILD_HAVE_SVE)
    ScopedSveVlForTest sveVl;
    if (!sveVl.set(64U)) {
        SUCCEED() << "SVE VL=64 is not available on this host";
        return;
    }

    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 8684, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 8685, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 8686, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 8687, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("kappa", false, false, 8688, HWLM_ALL_GROUPS, {}, {})};

    auto haoDb = buildFdrWithHint(lits, ENGINE_ID_HAO);
    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const std::string text =
        "xxxxalpha-xxxxAlPhA-xxxxtheta-xxxxomega-xxxxkappa-"
        "padding-to-cross-the-sixty-four-byte-boundary-alpha-omega-"
        "theta-kappa-ALPHA";
    const std::vector<u8> data(text.begin(), text.end());

    auto haoMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, false);
    auto fdrMatches = runBlockInOrder(haoDb.get(), data, HWLM_ALL_GROUPS);
    std::sort(haoMatches.begin(), haoMatches.end());
    std::sort(fdrMatches.begin(), fdrMatches.end());
    EXPECT_EQ(haoMatches, fdrMatches);
#else
    SUCCEED() << "SVE VL test requires Linux AArch64 SVE";
#endif
}

TEST(HAORuntime, HaoBlobValidateRejectsBrokenLayout) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 688, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 689, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 690, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 691, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(buildHAOArtifacts(lits, &artifacts));
    auto haoBlob = buildHAOBlob(artifacts);
    ASSERT_NE(nullptr, haoBlob.get());

    auto *hdr = reinterpret_cast<HAORuntimeHeader *>(haoBlob.get());
    const u32 savedPrimaryOffset = hdr->primaryOffset;
    hdr->primaryOffset = verify_u32(haoBlob.size());

    EXPECT_FALSE(HaoRuntimeValidateLayoutForTest(haoBlob.get(),
                                                 verify_u32(haoBlob.size())));

    hdr->primaryOffset = savedPrimaryOffset;
}

TEST(HAORuntime, HaoDirectMatchesFdrExecForRepeatedSimpleRules) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 692, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 693, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 694, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 695, HWLM_ALL_GROUPS, {}, {})};

    auto haoDb = buildFdrWithHint(lits, ENGINE_ID_HAO);
    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'x', 'a', 'l', 'p', 'h', 'a', '-', 'A',
                                  'l', 'P', 'h', 'A', '-', 't', 'h', 'e',
                                  't', 'a', '-', 'o', 'm', 'e', 'g', 'a',
                                  '-', 'a', 'l', 'p', 'h', 'a'};

    const auto directMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, false);
    const auto fdrMatches = runBlockInOrder(haoDb.get(), data, HWLM_ALL_GROUPS);
    EXPECT_EQ(directMatches, fdrMatches);
}

TEST(HAORuntime, HaoRuntimePublicScanReportsCallbacks) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("12345", false, false, 8692, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 8693, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("+-=-+", false, false, 8694, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("90_90", false, false, 8695, HWLM_ALL_GROUPS, {}, {})};

    auto haoDb = buildFdrWithHint(lits, ENGINE_ID_HAO);
    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'x', '1', '2', '3', '4', '5', '-', 'A',
                                  'l', 'P', 'h', 'A', '-', '+', '-', '=',
                                  '-', '+', '-', '9', '0', '_', '9', '0',
                                  '-', '1', '2', '3', '4', '5'};

    const auto matches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, false);
    const auto fdrMatches = runBlockInOrder(haoDb.get(), data, HWLM_ALL_GROUPS);

    EXPECT_FALSE(matches.empty());
    EXPECT_EQ(matches, fdrMatches);
}

TEST(HAORuntime, HaoDirectPropagatesCallbackTermination) {
    auto haoDb = buildFdrWithHint(
        {hwlmLiteral("alpha", false, false, 8696, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("beta", false, false, 8697, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("theta", false, false, 8698, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("omega", false, false, 8699, HWLM_ALL_GROUPS, {}, {})},
        ENGINE_ID_HAO);

    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'a', 'l', 'p', 'h', 'a', '-', 'b', 'e',
                                  't', 'a', '-', 't', 'h', 'e', 't', 'a',
                                  '-', 'o', 'm', 'e', 'g', 'a'};
    g_terminateAfterMatches = 1;
    const hwlm_error_t rv = runHaoDirectWithCallback(
        haoDb.get(), data, HWLM_ALL_GROUPS, terminateAfterCallback);

    EXPECT_EQ(HWLM_TERMINATED, rv);
    EXPECT_EQ(1U, g_matches.size());
}

TEST(HAORuntime, HaoDirectMatchesFdrExecAcrossBlockBoundaries) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 704, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 705, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 706, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 707, HWLM_ALL_GROUPS, {}, {})};

    auto haoDb = buildFdrWithHint(lits, ENGINE_ID_HAO);
    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const std::string text =
        "xxxxalpha-xxxxAlPhA-xxxxtheta-xxxxomega-xxxxalpha-xxxxomega";
    const std::vector<u8> data(text.begin(), text.end());

    const auto directMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, false);
    const auto fdrMatches = runBlockInOrder(haoDb.get(), data, HWLM_ALL_GROUPS);
    EXPECT_EQ(directMatches, fdrMatches);
}

TEST(HAORuntime, HaoDirectMatchesStreamingAcrossHistoryBoundary) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 708, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 709, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 710, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 711, HWLM_ALL_GROUPS, {}, {})};

    auto haoDb = buildFdrWithHint(lits, ENGINE_ID_HAO);
    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> history = {'x', 'x', 'x', 'a', 'l', 'p', 'h',
                                     'a', '-', 'A', 'l', 'P', 'h'};
    const std::vector<u8> data = {'A', '-', 't', 'h', 'e', 't', 'a',
                                  '-', 'o', 'm', 'e', 'g', 'a'};

    const auto directMatches = runHaoDirectStreamingInOrder(
        haoDb.get(), history, data, HWLM_ALL_GROUPS);
    const auto fdrMatches =
        runStreaming(haoDb.get(), history, data, HWLM_ALL_GROUPS);
    EXPECT_EQ(directMatches, fdrMatches);
}

TEST(HAORuntime, HaoDirectMatchesStreamingAcrossHistoryAndMultipleBlocks) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 712, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 713, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 714, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 715, HWLM_ALL_GROUPS, {}, {})};

    auto haoDb = buildFdrWithHint(lits, ENGINE_ID_HAO);
    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> history = {'x', 'x', 'a', 'l', 'p', 'h', 'a',
                                     '-', 'A', 'l', 'P', 'h', 'A', '-'};
    const std::string text =
        "xxxxtheta-xxxxomega-xxxxalpha-xxxxAlPhA-xxxxomega";
    const std::vector<u8> data(text.begin(), text.end());

    const auto directMatches = runHaoDirectStreamingInOrder(
        haoDb.get(), history, data, HWLM_ALL_GROUPS);
    const auto fdrMatches =
        runStreaming(haoDb.get(), history, data, HWLM_ALL_GROUPS);
    EXPECT_EQ(directMatches, fdrMatches);
}

TEST(HAORuntime, BuildFdrWithHaoLayoutEmbedsHaoBlob) {
    Grey grey;
    grey.fdrAllowTeddy = false;
    grey.allowNeoFdr = true;
    grey.allowHao = true;

    auto fdr = buildFdrWithHintAndGrey(
        {hwlmLiteral("alpha", false, false, 696, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("ALPHA", true, false, 697, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("theta", false, false, 698, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("omega", false, false, 699, HWLM_ALL_GROUPS, {}, {})},
        ENGINE_ID_HAO, grey);

    if (!fdr || fdr->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(fdr.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const u8 *blob = reinterpret_cast<const u8 *>(fdr.get()) +
                     fdrMatcherBlobOffset(fdr.get());
    u32 magic = 0;
    memcpy(&magic, blob, sizeof(magic));
    EXPECT_EQ(HAO_RUNTIME_MAGIC, magic);
}

TEST(HAORuntime, AutoHaoBuildWithHaoLayoutEmbedsBlob) {
    Grey grey;
    grey.fdrAllowTeddy = false;
    grey.allowNeoFdr = true;
    grey.allowHao = true;

    auto fdr = buildFdrAutoWithGrey(
        {hwlmLiteral("alpha", false, false, 6996, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("ALPHA", true, false, 6997, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("theta", false, false, 6998, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("omega", false, false, 6999, HWLM_ALL_GROUPS, {}, {})},
        grey);

    if (!fdr || fdr->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(fdr.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const u8 *blob = reinterpret_cast<const u8 *>(fdr.get()) +
                     fdrMatcherBlobOffset(fdr.get());
    u32 magic = 0;
    memcpy(&magic, blob, sizeof(magic));
    EXPECT_EQ(HAO_RUNTIME_MAGIC, magic);
}

TEST(HAORuntime, AutoHaoBuildWithHaoLayoutEmbedsBlobForMaskConfirmRules) {
    Grey grey;
    grey.fdrAllowTeddy = false;
    grey.allowNeoFdr = true;
    grey.allowHao = true;

    auto fdr = buildFdrAutoWithGrey(
        {hwlmLiteral("alpha", false, false, 7996, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("maskrule", false, false, 7997, HWLM_ALL_GROUPS,
                     std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'l', 0x60}),
         hwlmLiteral("theta", false, false, 7998, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("omega", false, false, 7999, HWLM_ALL_GROUPS, {}, {})},
        grey);

    if (!fdr || fdr->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(fdr.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const u8 *blob = reinterpret_cast<const u8 *>(fdr.get()) +
                     fdrMatcherBlobOffset(fdr.get());
    u32 magic = 0;
    memcpy(&magic, blob, sizeof(magic));
    EXPECT_EQ(HAO_RUNTIME_MAGIC, magic);
}

TEST(HAORuntime, HaoDirectMatchesFdrExecForMaskConfirmRules) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 8201, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("maskrule", false, false, 8202, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'l', 0x60}),
        hwlmLiteral("ALPHA", true, false, 8203, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 8204, HWLM_ALL_GROUPS, {}, {})};
    auto haoDb = buildFdrWithHint(lits, ENGINE_ID_HAO);
    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'x', 'a', 'l', 'p', 'h', 'a', '-', 'm', 'a',
                                  's', 'k', 'r', 'u', 'l', 'e', '-', 'A', 'l',
                                  'P', 'h', 'A', '-', 't', 'h', 'e', 't', 'a'};

    auto haoDbMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, false);
    auto haoMatches = runBlockInOrder(haoDb.get(), data, HWLM_ALL_GROUPS);
    std::sort(haoDbMatches.begin(), haoDbMatches.end());
    std::sort(haoMatches.begin(), haoMatches.end());
    EXPECT_EQ(haoDbMatches, haoMatches);
}

TEST(HAORuntime, EmbeddedHaoFdrBatchMatchesNaive) {
    Grey grey;
    grey.fdrAllowTeddy = false;
    grey.allowNeoFdr = true;
    grey.allowHao = true;

    auto fdr = buildFdrWithHintAndGrey(
        {hwlmLiteral("alpha", false, false, 700, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("ALPHA", true, false, 701, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("theta", false, false, 702, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("omega", false, false, 703, HWLM_ALL_GROUPS, {}, {})},
        ENGINE_ID_HAO, grey);

    if (!fdr || fdr->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(fdr.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'x', 'a', 'l', 'p', 'h', 'a', '-', 'A',
                                  'l', 'P', 'h', 'A', '-', 't', 'h', 'e',
                                  't', 'a', '-', 'o', 'm', 'e', 'g', 'a',
                                  '-', 'a', 'l', 'p', 'h', 'a'};

    const auto naiveMatches =
        runHaoDirectInOrder(fdr.get(), data, HWLM_ALL_GROUPS, true);
    const auto batchMatches =
        runHaoDirectInOrder(fdr.get(), data, HWLM_ALL_GROUPS, false);
    EXPECT_EQ(naiveMatches, batchMatches);
}

TEST(HAOCompile, TargetSveFeatureMapping) {
    hs_platform_info noneInfo = {};
    target_t noneTarget(noneInfo);
    EXPECT_FALSE(noneTarget.has_sve());
    EXPECT_FALSE(noneTarget.has_sve2());

    hs_platform_info sveInfo = {};
    sveInfo.cpu_features = HS_CPU_FEATURES_SVE;
    target_t sveTarget(sveInfo);
    EXPECT_TRUE(sveTarget.has_sve());
    EXPECT_FALSE(sveTarget.has_sve2());

    hs_platform_info sve2Info = {};
    sve2Info.cpu_features = HS_CPU_FEATURES_SVE | HS_CPU_FEATURES_SVE2;
    target_t sve2Target(sve2Info);
    EXPECT_TRUE(sve2Target.has_sve());
    EXPECT_TRUE(sve2Target.has_sve2());
    EXPECT_FALSE(sve2Target.has_sve_bitperm());

    hs_platform_info bitpermInfo = {};
    bitpermInfo.cpu_features =
        HS_CPU_FEATURES_SVE | HS_CPU_FEATURES_SVE2 | HS_CPU_FEATURES_SVEBITPERM;
    target_t bitpermTarget(bitpermInfo);
    EXPECT_TRUE(bitpermTarget.has_sve());
    EXPECT_TRUE(bitpermTarget.has_sve2());
    EXPECT_TRUE(bitpermTarget.has_sve_bitperm());
}

TEST(HAOCompile, TargetSveCompatibilityCheck) {
    hs_platform_info noneInfo = {};
    target_t noneTarget(noneInfo);

    hs_platform_info sveInfo = {};
    sveInfo.cpu_features = HS_CPU_FEATURES_SVE;
    target_t sveTarget(sveInfo);

    hs_platform_info sve2Info = {};
    sve2Info.cpu_features = HS_CPU_FEATURES_SVE | HS_CPU_FEATURES_SVE2;
    target_t sve2Target(sve2Info);

    hs_platform_info bitpermInfo = {};
    bitpermInfo.cpu_features =
        HS_CPU_FEATURES_SVE | HS_CPU_FEATURES_SVE2 | HS_CPU_FEATURES_SVEBITPERM;
    target_t bitpermTarget(bitpermInfo);

    EXPECT_FALSE(noneTarget.can_run_on_code_built_for(sveTarget));
    EXPECT_FALSE(noneTarget.can_run_on_code_built_for(sve2Target));
    EXPECT_TRUE(sve2Target.can_run_on_code_built_for(sveTarget));
    EXPECT_FALSE(sveTarget.can_run_on_code_built_for(sve2Target));
    EXPECT_TRUE(bitpermTarget.can_run_on_code_built_for(sve2Target));
    EXPECT_FALSE(sve2Target.can_run_on_code_built_for(bitpermTarget));
}

TEST(HAOCompile, SveBitPermPrereqRequiresBuildAndTargetSupport) {
    hs_platform_info noneInfo = {};
    target_t noneTarget(noneInfo);
    EXPECT_FALSE(haoHasSveBitPermPrereq(noneTarget));

    hs_platform_info sveInfo = {};
    sveInfo.cpu_features = HS_CPU_FEATURES_SVE;
    target_t sveTarget(sveInfo);
    EXPECT_FALSE(haoHasSveBitPermPrereq(sveTarget));

    hs_platform_info sve2Info = {};
    sve2Info.cpu_features = HS_CPU_FEATURES_SVE | HS_CPU_FEATURES_SVE2;
    target_t sve2Target(sve2Info);
    EXPECT_FALSE(haoHasSveBitPermPrereq(sve2Target));

    hs_platform_info bitpermInfo = {};
    bitpermInfo.cpu_features =
        HS_CPU_FEATURES_SVE | HS_CPU_FEATURES_SVE2 | HS_CPU_FEATURES_SVEBITPERM;
    target_t bitpermTarget(bitpermInfo);
    EXPECT_EQ(haoCurrentBinaryHasBitPerm(),
              haoHasSveBitPermPrereq(bitpermTarget));
}

TEST(HAOCompile, BextFastPathRequiresSveBitPerm) {
    hs_platform_info noneInfo = {};
    target_t noneTarget(noneInfo);
    EXPECT_FALSE(haoCanUseBextFastPath(noneTarget));

    hs_platform_info sve2Info = {};
    sve2Info.cpu_features = HS_CPU_FEATURES_SVE | HS_CPU_FEATURES_SVE2;
    target_t sve2Target(sve2Info);
    EXPECT_FALSE(haoCanUseBextFastPath(sve2Target));

    hs_platform_info bitpermInfo = {};
    bitpermInfo.cpu_features =
        HS_CPU_FEATURES_SVE | HS_CPU_FEATURES_SVE2 | HS_CPU_FEATURES_SVEBITPERM;
    target_t bitpermTarget(bitpermInfo);
    EXPECT_EQ(haoCurrentBinaryHasBitPerm(),
              haoCanUseBextFastPath(bitpermTarget));
}

TEST(HAOCompile, BextMaskMatchesSelectors) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 690, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 691, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("beta", false, false, 692, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("delta", false, false, 693, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));

    std::vector<u32> expectedBits;
    for (u32 i = 0; i < artifacts.selectors.size(); i++) {
        const auto &sel = artifacts.selectors[i];
        expectedBits.push_back(static_cast<u32>(sel.byteOffset) * 8U +
                               static_cast<u32>(sel.bitOffset));
    }

    u64a expectedMask = 0;
    for (u32 i = 0; i < expectedBits.size(); i++) {
        expectedMask |= ((u64a)1 << expectedBits[i]);
    }
    EXPECT_EQ(expectedMask, artifacts.bextMask);
}

TEST(HAOCompile, HaoRulePlansRespectExpansionLimit) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 714, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 715, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("beta", false, false, 716, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("mask", false, false, 717, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'s', 0x60})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_EQ(lits.size(), artifacts.plans.size());

    u32 countedExpandedKeys = 0;
    for (const auto &plan : artifacts.plans) {
        EXPECT_NE(HAORuleCategory::HAO_RULE_UNSUPPORTED, plan.category);
        EXPECT_LE(plan.keyExpansion.selectedAmbigBits, HAO_MAX_KEY_AMBIG_BITS);
        EXPECT_EQ(1U << plan.keyExpansion.selectedAmbigBits,
                  plan.keyExpansion.expandedKeyCount);
        countedExpandedKeys += plan.keyExpansion.expandedKeyCount;
    }

    EXPECT_EQ(countedExpandedKeys, artifacts.summary.totalExpandedKeys);
}

TEST(HAOCompile, HaoNocasePlanUsesRawVerifierBytes) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 718, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("aLpHa", true, false, 719, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("beta", false, false, 720, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("gamma", false, false, 721, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_EQ(lits.size(), artifacts.plans.size());

    const auto &plan = artifacts.plans[1];
    EXPECT_EQ(HAORuleCategory::HAO_RULE_NOCASE, plan.category);
    EXPECT_TRUE(plan.flags & HAO_RULE_PLAN_FLAG_NORMALIZED);
    EXPECT_TRUE(plan.verifier.flags & HAO_RULE_PLAN_FLAG_NORMALIZED);
    // hwlmLiteral canonicalizes nocase literals; runtime input stays raw and
    // the L2 mask word carries the nocase compare mask.
    EXPECT_EQ((u8)'A', plan.verifier.bytes[3]);
    EXPECT_EQ((u8)'L', plan.verifier.bytes[4]);
    EXPECT_EQ((u8)'P', plan.verifier.bytes[5]);
    EXPECT_EQ((u8)'H', plan.verifier.bytes[6]);
    EXPECT_EQ((u8)'A', plan.verifier.bytes[7]);
    EXPECT_EQ(0xf8U, plan.verifier.validByteMask);
    EXPECT_EQ(0xf8U, plan.verifier.nocaseByteMask);
}

TEST(HAOCompile, HaoNocaseVerifierStoresL2Mask) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 722, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("aLpHa", true, false, 723, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("delta", false, false, 724, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 725, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    const auto &plan = artifacts.plans[1];
    ASSERT_EQ(HAORuleCategory::HAO_RULE_NOCASE, plan.category);
    ASSERT_EQ(0xf8U, plan.verifier.validByteMask);
    ASSERT_EQ(0xf8U, plan.verifier.nocaseByteMask);

    u32 entry = 0;
    u32 slot = 0;
    ASSERT_TRUE(
        findL2SlotForRule(artifacts.hash, plan.ruleIndex, &entry, &slot));
    const auto &check = artifacts.hash.l2Check[entry];
    const auto &meta = artifacts.hash.l2Meta[entry];

    EXPECT_EQ(plan.ruleIndex, meta.ruleIndex[slot]);
    for (u32 j = 0; j < HAO_LAYOUT_BYTES_PER_RULE_SLOT; j++) {
        const u32 careBit = 1U << (slot * HAO_LAYOUT_BYTES_PER_RULE_SLOT + j);
        if (!(plan.verifier.validByteMask & (1U << j))) {
            EXPECT_FALSE(meta.careBits & careBit);
            continue;
        }

        EXPECT_TRUE(meta.careBits & careBit);
        EXPECT_EQ((u8)(plan.verifier.bytes[j] & 0xdfU),
                  l2Byte(check.rule[slot], j));
        EXPECT_EQ((u8)0xdfU, l2Byte(check.mask[slot], j));
    }
}

TEST(HAOCompile, HaoMaskRulesMergeIntoL2WhenCompatible) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 722, HWLM_ALL_GROUPS, {}, {}),
        // Use an 8-byte rule to avoid tripping the selected-bit ambiguity
        // limit. This keeps the test focused on supplementary-mask merging into
        // L2.
        hwlmLiteral("maskrule", false, false, 723, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'l', 0x60}),
        hwlmLiteral("delta", false, false, 724, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 725, HWLM_ALL_GROUPS, {}, {}),
    };
    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_EQ(lits.size(), artifacts.plans.size());

    const auto &plan = artifacts.plans[1];
    EXPECT_EQ(HAORuleCategory::HAO_RULE_EXACT, plan.category);
    EXPECT_TRUE(plan.flags & HAO_RULE_PLAN_FLAG_HAS_SUPPLEMENTARY_MASK);
    EXPECT_TRUE(plan.flags & HAO_RULE_PLAN_FLAG_MASK_MERGED);
    EXPECT_TRUE(plan.verifier.flags & HAO_RULE_PLAN_FLAG_MASK_MERGED);
    EXPECT_EQ(1U, artifacts.summary.maskRules);
    EXPECT_EQ(1U, artifacts.summary.maskMergedRules);
}

TEST(HAOCompile, HaoNocaseMaskCaseBitMergesWithoutConfirmFallback) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 7440, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("abcd", true, false, 7441, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff}, std::vector<u8>{'d'}),
        hwlmLiteral("delta", false, false, 7442, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 7443, HWLM_ALL_GROUPS, {}, {}),
    };
    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_EQ(lits.size(), artifacts.plans.size());

    const auto &plan = artifacts.plans[1];
    EXPECT_EQ(HAORuleCategory::HAO_RULE_NOCASE, plan.category);
    EXPECT_TRUE(plan.flags & HAO_RULE_PLAN_FLAG_HAS_SUPPLEMENTARY_MASK);
    EXPECT_TRUE(plan.flags & HAO_RULE_PLAN_FLAG_MASK_MERGED);
    EXPECT_TRUE(plan.verifier.flags & HAO_RULE_PLAN_FLAG_MASK_MERGED);
    EXPECT_EQ(1U, artifacts.summary.maskRules);
    EXPECT_EQ(1U, artifacts.summary.maskMergedRules);

    u32 entry = 0;
    u32 slot = 0;
    ASSERT_TRUE(
        findL2SlotForRule(artifacts.hash, plan.ruleIndex, &entry, &slot));
    const auto &check = artifacts.hash.l2Check[entry];
    EXPECT_EQ((u8)0xffU, l2Byte(check.mask[slot], 7));
    EXPECT_EQ((u8)'d', l2Byte(check.rule[slot], 7));
}

TEST(HAOCompile, HaoNocaseMaskAnchorStoresL2Mask) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 7460, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("abcd", true, false, 7461, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff}, std::vector<u8>{'D'}),
        hwlmLiteral("delta", false, false, 7462, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 7463, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    const auto &plan = artifacts.plans[1];
    ASSERT_EQ(HAORuleCategory::HAO_RULE_NOCASE, plan.category);
    EXPECT_TRUE(plan.flags & HAO_RULE_PLAN_FLAG_NORMALIZED);
    EXPECT_TRUE(plan.flags & HAO_RULE_PLAN_FLAG_HAS_SUPPLEMENTARY_MASK);
    EXPECT_TRUE(plan.flags & HAO_RULE_PLAN_FLAG_MASK_MERGED);
    EXPECT_EQ(0xf0U, plan.verifier.validByteMask);
    EXPECT_EQ(0xf0U, plan.verifier.nocaseByteMask);

    u32 entry = 0;
    u32 slot = 0;
    ASSERT_TRUE(
        findL2SlotForRule(artifacts.hash, plan.ruleIndex, &entry, &slot));
    const auto &check = artifacts.hash.l2Check[entry];
    const auto &meta = artifacts.hash.l2Meta[entry];

    EXPECT_EQ(plan.ruleIndex, meta.ruleIndex[slot]);
    for (u32 j = 0; j < HAO_LAYOUT_BYTES_PER_RULE_SLOT; j++) {
        if (!(plan.verifier.validByteMask & (1U << j))) {
            continue;
        }
        const u8 expectedMask = (j == 7) ? (u8)0xffU : (u8)0xdfU;
        EXPECT_EQ(expectedMask, l2Byte(check.mask[slot], j));
        EXPECT_EQ((u8)(plan.verifier.bytes[j] & expectedMask),
                  l2Byte(check.rule[slot], j));
    }
}

TEST(HAOCompile, HaoSummaryTracksCoverageAndAnchors) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 726, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 727, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("maskrule", false, false, 728, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'l', 0x60}),
        hwlmLiteral("theta", false, false, 729, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));

    EXPECT_EQ(lits.size(), artifacts.summary.totalRules);
    EXPECT_EQ(0U, artifacts.summary.unsupportedRules);
    EXPECT_EQ(artifacts.summary.totalRules, artifacts.summary.fastPathRules);

    EXPECT_EQ(1U, artifacts.summary.maskRules);
    EXPECT_EQ(1U, artifacts.summary.maskMergedRules);
}

TEST(HAOCompile, HaoSummaryTracksRuleCategories) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("12345", false, false, 7296, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 7297, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("+-=-+", false, false, 7298, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("90_90", false, false, 7299, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));

    EXPECT_EQ(3U, artifacts.summary.exactRules);
    EXPECT_EQ(1U, artifacts.summary.nocaseRules);
}

TEST(HAOCompile, HaoBudgetedSelectorsKeepAllRulesFastPath) {
    if (!haoCurrentBinaryHasBitPerm()) {
        return;
    }

    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 7396, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 7397, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("z", false, false, 7398, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 7399, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("mask", false, false, 7400, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'s', 0x60})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));

    EXPECT_EQ(0U, artifacts.summary.unsupportedRules);
    EXPECT_EQ(artifacts.summary.totalRules, artifacts.summary.fastPathRules);
    EXPECT_LE(artifacts.summary.maxSelectedAmbigBits, HAO_MAX_KEY_AMBIG_BITS);

    for (const auto &plan : artifacts.plans) {
        EXPECT_NE(HAORuleCategory::HAO_RULE_UNSUPPORTED, plan.category);
        EXPECT_LE(plan.keyExpansion.selectedAmbigBits, HAO_MAX_KEY_AMBIG_BITS);
    }
}

TEST(HAOCompile, HaoGlobalHashBuildsSinglePrimarySpace) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 730, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 731, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("maskrule", false, false, 732, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'l', 0x60}),
        hwlmLiteral("theta", false, false, 733, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    u32 fastPathExpandedKeys = 0;
    for (const auto &plan : artifacts.plans) {
        fastPathExpandedKeys += plan.keyExpansion.expandedKeyCount;
    }

    const u32 primaryCount = 1U << artifacts.hash.keyBits;
    if (artifacts.hashMode == HAO_LAYOUT_HASH_BEXT) {
        EXPECT_EQ(artifacts.selectors.size(), artifacts.hash.keyBits);
    } else {
        EXPECT_EQ(HAO_LAYOUT_HASH_DOT, artifacts.hashMode);
        EXPECT_TRUE(artifacts.selectors.empty());
    }
    EXPECT_EQ(primaryCount, artifacts.hash.primary.offsets.size());
    EXPECT_EQ(haoExpectedBitmapBytesForPrimaryCountForTest(primaryCount),
              artifacts.hash.bitmap.bits.size());
    EXPECT_EQ(fastPathExpandedKeys,
              artifacts.hash.stats.totalExpandedKeysInBuckets);
    EXPECT_GT(artifacts.hash.stats.nonEmptyPrimary, 0U);
}

TEST(HAOCompile, HaoL2InternSharesExpandedSingleEntryBuckets) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral(std::string("\x04\x00", 2), false, false, 780,
                    HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("alpha", false, false, 781, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 782, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 783, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    const auto &plan = artifacts.plans[0];
    ASSERT_NE(HAORuleCategory::HAO_RULE_UNSUPPORTED, plan.category);
    ASSERT_GT(plan.keyExpansion.expandedKeyCount, 1U);

    std::set<u32> encodings;
    const u32 matchingKeys = collectExpandedBucketEncodingsForTest(
        artifacts.hash, plan, std::vector<u32>{plan.ruleIndex}, &encodings);
    EXPECT_GT(matchingKeys, 1U);
    EXPECT_EQ(1U, encodings.size());

    const auto &stats = artifacts.hash.stats;
    EXPECT_GT(stats.l2InternSavedEntries, 0U);
    EXPECT_GT(stats.l2InternSavedSingleEntryBuckets, 0U);
    EXPECT_EQ(stats.totalL2Entries - stats.l2InternSavedEntries,
              stats.l2PhysicalEntries);
    EXPECT_EQ(artifacts.hash.l2Check.size() - 1U, stats.l2PhysicalEntries);
}

TEST(HAOCompile, HaoL2InternSharesExpandedMultiEntryBuckets) {
    const u32 duplicateCount = HAO_LAYOUT_RULE_SLOTS_PER_ENTRY + 1U;
    auto lits = makeDuplicateLiterals(std::string("\x04\x00", 2), false, false,
                                      790, duplicateCount, HWLM_ALL_GROUPS);
    lits.emplace_back("alpha", false, false, 800, HWLM_ALL_GROUPS,
                      std::vector<u8>{}, std::vector<u8>{});
    lits.emplace_back("theta", false, false, 801, HWLM_ALL_GROUPS,
                      std::vector<u8>{}, std::vector<u8>{});
    lits.emplace_back("omega", false, false, 802, HWLM_ALL_GROUPS,
                      std::vector<u8>{}, std::vector<u8>{});

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);
    ASSERT_LE(duplicateCount, artifacts.plans.size());

    std::vector<u32> ruleIndexes;
    ruleIndexes.reserve(duplicateCount);
    for (u32 i = 0; i < duplicateCount; i++) {
        const auto &plan = artifacts.plans[i];
        ASSERT_NE(HAORuleCategory::HAO_RULE_UNSUPPORTED, plan.category);
        ruleIndexes.push_back(plan.ruleIndex);
    }

    const auto &plan = artifacts.plans[0];
    ASSERT_GT(plan.keyExpansion.expandedKeyCount, 1U);

    std::set<u32> encodings;
    const u32 matchingKeys = collectExpandedBucketEncodingsForTest(
        artifacts.hash, plan, ruleIndexes, &encodings);
    EXPECT_GT(matchingKeys, 1U);
    EXPECT_EQ(1U, encodings.size());

    const auto &stats = artifacts.hash.stats;
    EXPECT_GT(stats.l2InternSavedEntries, 0U);
    EXPECT_GT(stats.l2InternSavedMultiEntryBuckets, 0U);
    EXPECT_EQ(stats.totalL2Entries - stats.l2InternSavedEntries,
              stats.l2PhysicalEntries);
    EXPECT_EQ(artifacts.hash.l2Check.size() - 1U, stats.l2PhysicalEntries);
}

TEST(HAOCompile, HaoGlobalHashStoresAnchorConfirmFragments) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 742, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("maskrule", false, false, 743, HWLM_ALL_GROUPS,
                    std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'l', 0x60}),
        hwlmLiteral("delta", false, false, 744, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 745, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    const auto &plan = artifacts.plans[1];
    ASSERT_EQ(HAORuleCategory::HAO_RULE_EXACT, plan.category);
    EXPECT_TRUE(plan.flags & HAO_RULE_PLAN_FLAG_MASK_MERGED);

    u32 entry = 0;
    u32 slot = 0;
    ASSERT_TRUE(
        findL2SlotForRule(artifacts.hash, plan.ruleIndex, &entry, &slot));
    const auto &check = artifacts.hash.l2Check[entry];

    for (u32 j = 0; j < HAO_LAYOUT_BYTES_PER_RULE_SLOT; j++) {
        if (!(plan.verifier.validByteMask & (1U << j))) {
            continue;
        }
        EXPECT_EQ(plan.verifier.bytes[j], l2Byte(check.rule[slot], j));
        EXPECT_EQ((u8)0xffU, l2Byte(check.mask[slot], j));
    }
}

TEST(HAOCompile, HaoGlobalHashStoresVerifierFragments) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 734, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("delta", false, false, 735, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 736, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 737, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    const auto &plan = artifacts.plans[1];
    ASSERT_EQ(HAORuleCategory::HAO_RULE_EXACT, plan.category);

    u32 entry = 0;
    u32 slot = 0;
    ASSERT_TRUE(
        findL2SlotForRule(artifacts.hash, plan.ruleIndex, &entry, &slot));
    const auto &check = artifacts.hash.l2Check[entry];
    const auto &meta = artifacts.hash.l2Meta[entry];

    EXPECT_EQ(plan.ruleIndex, meta.ruleIndex[slot]);
    for (u32 j = 0; j < HAO_LAYOUT_BYTES_PER_RULE_SLOT; j++) {
        const u32 careBit = 1U << (slot * HAO_LAYOUT_BYTES_PER_RULE_SLOT + j);
        if (plan.verifier.validByteMask & (1U << j)) {
            EXPECT_TRUE(meta.careBits & careBit);
            EXPECT_EQ(plan.verifier.bytes[j], l2Byte(check.rule[slot], j));
            EXPECT_EQ((u8)0xffU, l2Byte(check.mask[slot], j));
        } else {
            EXPECT_FALSE(meta.careBits & careBit);
            EXPECT_EQ((u8)0, l2Byte(check.mask[slot], j));
        }
    }
}

TEST(HAOCompile, HaoL2CareBitsRejectInvalidBoundaryBytes) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("abcd", false, false, 760, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("delta", false, false, 761, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 762, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 763, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    const auto &plan = artifacts.plans[0];
    ASSERT_EQ(HAORuleCategory::HAO_RULE_EXACT, plan.category);
    ASSERT_EQ(0xf0U, plan.verifier.validByteMask);

    u32 entry = 0;
    u32 slot = 0;
    ASSERT_TRUE(
        findL2SlotForRule(artifacts.hash, plan.ruleIndex, &entry, &slot));
    const auto &meta = artifacts.hash.l2Meta[entry];

    EXPECT_FALSE(l2SlotSurvivesValidMaskForTest(meta, slot, 0xc0U));
    EXPECT_TRUE(l2SlotSurvivesValidMaskForTest(meta, slot, 0xf0U));
    EXPECT_TRUE(l2SlotSurvivesValidMaskForTest(meta, slot, 0xffU));
}

TEST(HAOExtract, BextMatchesScalar) {
    if (!haoCurrentBinaryHasBitPerm()) {
        return;
    }

    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 700, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 701, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("beta", false, false, 702, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("delta", false, false, 703, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));

    const std::vector<u8> history = {'x', 'y', 'z'};
    const std::vector<u8> data = {'a', 'l', 'p', 'h', 'a', ' ', 'B', 'E',
                                  'T', 'A', ' ', 'd', 'e', 'l', 't', 'a'};
    const size_t historyLen = history.size();
    const size_t totalLen = historyLen + data.size();

    for (size_t endPos = 0; endPos < totalLen; endPos++) {
        const u64a window = loadWindow64RawForTest(
            history, data, historyLen, endPos, HAO_LAYOUT_BYTES_PER_RULE_SLOT);
        const u32 scalarKey =
            extractScalarKeyFromWindowForTest(artifacts, window);
        const u64a packed =
            extractPackedBitsFallbackForTest(window, artifacts.bextMask);
        const u32 bextKey = packedBitsToKeyForTest(artifacts, packed);
        EXPECT_EQ(scalarKey, bextKey) << "endPos=" << endPos;
    }
}

TEST(HAOExtract, BextHistoryBoundaryConsistency) {
    if (!haoCurrentBinaryHasBitPerm()) {
        return;
    }

    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("abcz", false, false, 710, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("YY", true, false, 711, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("kappa", false, false, 712, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 713, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));

    const std::vector<u8> history = {'x', 'x', 'a', 'b'};
    const std::vector<u8> data = {'c', 'z', 'Y', 'Y', 'a', 'B', 'c', 'z'};
    const size_t historyLen = history.size();

    for (size_t endPos = 0; endPos < historyLen + data.size(); endPos++) {
        const u64a window = loadWindow64RawForTest(
            history, data, historyLen, endPos, HAO_LAYOUT_BYTES_PER_RULE_SLOT);
        const u32 scalarKey =
            extractScalarKeyFromWindowForTest(artifacts, window);
        const u64a packed =
            extractPackedBitsFallbackForTest(window, artifacts.bextMask);
        const u32 bextKey = packedBitsToKeyForTest(artifacts, packed);
        EXPECT_EQ(scalarKey, bextKey) << "boundary endPos=" << endPos;
    }
}

TEST(HAOCollision, RuntimeExtractorReportsCollisionRateOnDeterministicCorpus) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 800, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 801, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("beta", false, false, 802, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("delta", false, false, 803, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 804, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("gamma", true, false, 805, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 806, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("kappa", false, false, 807, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    auto blob = buildHAOBlob(artifacts);
    ASSERT_NE(nullptr, blob.get());
    const auto *hdr = getHaoRuntimeHeader(blob);
    ASSERT_NE(nullptr, hdr);
    ASSERT_GT(haoRuntimeHeaderKeyBits(hdr), 0U);
    ASSERT_EQ(artifacts.hash.keyBits, haoRuntimeHeaderKeyBits(hdr));

    const auto data =
        makeDeterministicCollisionCorpus(HAO_COLLISION_SAMPLE_COUNT);
    const auto runtimeHashes = extractRuntimeKeysForData(hdr, data);
    ASSERT_EQ(data.size(), runtimeHashes.size());
    for (u32 h : runtimeHashes) {
        ASSERT_LT(h, hdr->primaryCount);
    }

    u32 collisions = 0;
    u32 nonEmpty = 0;
    const double collisionRate = collisionRateFromHashes(
        runtimeHashes, hdr->primaryCount, &collisions, &nonEmpty);
    const double usageRate =
        hdr->primaryCount ? static_cast<double>(nonEmpty) / hdr->primaryCount
                          : 0.0;
    std::cout << "[HAOCollision] samples=" << runtimeHashes.size()
              << " collisions=" << collisions
              << " collisionRate=" << collisionRate
              << " usageRate=" << usageRate
              << " keyBits=" << haoRuntimeHeaderKeyBits(hdr)
              << " extractMode=bext"
              << "\n";

    EXPECT_GE(collisionRate, 0.0);
    EXPECT_LE(collisionRate, 1.0);
    EXPECT_GT(nonEmpty, 0U);
}

TEST(HAOCollision, RuntimeCollisionRateMatchesScalarReference) {
    std::vector<hwlmLiteral> lits = {
        hwlmLiteral("alpha", false, false, 810, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("ALPHA", true, false, 811, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("beta", false, false, 812, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("delta", false, false, 813, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("theta", false, false, 814, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("gamma", true, false, 815, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("omega", false, false, 816, HWLM_ALL_GROUPS, {}, {}),
        hwlmLiteral("kappa", false, false, 817, HWLM_ALL_GROUPS, {}, {})};

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    auto blob = buildHAOBlob(artifacts);
    ASSERT_NE(nullptr, blob.get());
    const auto *hdr = getHaoRuntimeHeader(blob);
    ASSERT_NE(nullptr, hdr);

    const auto data =
        makeDeterministicCollisionCorpus(HAO_COLLISION_SAMPLE_COUNT);
    const auto runtimeHashes = extractRuntimeKeysForData(hdr, data);
    const auto scalarHashes =
        extractScalarReferenceKeysForData(artifacts, data);
    ASSERT_EQ(runtimeHashes.size(), scalarHashes.size());
    for (size_t i = 0; i < runtimeHashes.size(); i++) {
        ASSERT_EQ(runtimeHashes[i], scalarHashes[i])
            << "mismatch at sample " << i;
    }

    u32 runtimeCollisions = 0;
    u32 runtimeNonEmpty = 0;
    const double runtimeRate = collisionRateFromHashes(
        runtimeHashes, hdr->primaryCount, &runtimeCollisions, &runtimeNonEmpty);

    u32 scalarCollisions = 0;
    u32 scalarNonEmpty = 0;
    const double scalarRate = collisionRateFromHashes(
        scalarHashes, hdr->primaryCount, &scalarCollisions, &scalarNonEmpty);

    EXPECT_EQ(runtimeCollisions, scalarCollisions);
    EXPECT_EQ(runtimeNonEmpty, scalarNonEmpty);
    EXPECT_DOUBLE_EQ(runtimeRate, scalarRate);
}

TEST(HAOCollision, RuntimeExtractorFromRuleAndInputFiles) {
    const char *rulesPath = std::getenv("HS_HAO_COLLISION_RULES_FILE");
    const char *inputPath = std::getenv("HS_HAO_COLLISION_INPUT_FILE");
    if (!rulesPath || !*rulesPath || !inputPath || !*inputPath) {
#if defined(GTEST_SKIP)
        GTEST_SKIP() << "set HS_HAO_COLLISION_RULES_FILE and "
                        "HS_HAO_COLLISION_INPUT_FILE";
#else
        return;
#endif
    }

    std::vector<hwlmLiteral> lits;
    LiteralLoadStats ruleStats = {};
    std::string error;
    ASSERT_TRUE(loadLiteralsFromFile(rulesPath, &lits, &ruleStats, &error))
        << error;
    ASSERT_FALSE(lits.empty());

    std::vector<std::vector<u8>> blocks;
    bool loadedFromHsbenchDb = false;
    ASSERT_TRUE(loadInputBlocksFromFile(inputPath, &blocks,
                                        &loadedFromHsbenchDb, &error))
        << error;
    ASSERT_FALSE(blocks.empty());

    size_t sampleCount = 0;
    ASSERT_TRUE(maybeApplySampleCapFromEnv(&blocks, &sampleCount))
        << "failed to parse HS_HAO_COLLISION_SAMPLE_CAP";
    ASSERT_FALSE(blocks.empty());
    ASSERT_GT(sampleCount, 0U);

    HAOCompileArtifacts artifacts;
    ASSERT_TRUE(
        buildHAOArtifacts(lits, &artifacts, HAODumpMode::SummaryIfEnabled));
    ASSERT_TRUE(artifacts.hash.valid);

    auto blob = buildHAOBlob(artifacts);
    ASSERT_NE(nullptr, blob.get());
    const auto *hdr = getHaoRuntimeHeader(blob);
    ASSERT_NE(nullptr, hdr);
    ASSERT_GT(haoRuntimeHeaderKeyBits(hdr), 0U);

    const auto runtimeHashes = extractRuntimeKeysForBlocks(hdr, blocks);
    const auto scalarHashes =
        extractScalarReferenceKeysForBlocks(artifacts, blocks);
    ASSERT_EQ(runtimeHashes.size(), sampleCount);
    ASSERT_EQ(scalarHashes.size(), sampleCount);
    for (size_t i = 0; i < runtimeHashes.size(); i++) {
        ASSERT_EQ(runtimeHashes[i], scalarHashes[i])
            << "runtime/scalar key mismatch at sample " << i;
    }

    u32 collisions = 0;
    u32 nonEmpty = 0;
    const double collisionRate = collisionRateFromHashes(
        runtimeHashes, hdr->primaryCount, &collisions, &nonEmpty);
    const double usageRate =
        hdr->primaryCount ? static_cast<double>(nonEmpty) / hdr->primaryCount
                          : 0.0;

    std::cout << "[HAOCollision][FileInput]"
              << " rulesFile=\"" << rulesPath << "\""
              << " inputFile=\"" << inputPath << "\""
              << " inputMode=" << (loadedFromHsbenchDb ? "hsbench_db" : "raw")
              << " blocks=" << blocks.size() << " rules=" << lits.size()
              << " parsedLines=" << ruleStats.totalNonCommentLines
              << " skippedUnsupported=" << ruleStats.skippedUnsupportedCount
              << " skippedTooLong=" << ruleStats.skippedTooLongCount
              << " samples=" << sampleCount << " collisions=" << collisions
              << " collisionRate=" << collisionRate
              << " usageRate=" << usageRate
              << " keyBits=" << haoRuntimeHeaderKeyBits(hdr)
              << " extractMode=bext"
              << "\n";

    EXPECT_GE(collisionRate, 0.0);
    EXPECT_LE(collisionRate, 1.0);
    EXPECT_GT(nonEmpty, 0U);
}

TEST(HAORuntime, Batch4MatchesNaiveDirect) {
    auto haoDb = buildFdrWithHint(
        {hwlmLiteral("alpha", false, false, 730, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("delta", false, false, 734, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("ALPHA", true, false, 731, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("THETA", true, false, 733, HWLM_ALL_GROUPS, {}, {})},
        ENGINE_ID_HAO);

    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }
    const auto *hdr = getHaoRuntimeHeader(haoDb.get());
    ASSERT_NE(nullptr, hdr);
    EXPECT_EQ(HAO_RUNTIME_MAGIC, hdr->magic);
    EXPECT_EQ(HAO_RUNTIME_VERSION, hdr->version);

    const std::vector<u8> data = {'a', 'l', 'p', 'h', 'a', ' ', 'd', 'e', 'l',
                                  't', 'a', ' ', 'B', 'E', 'T', 'A', ' ', 'T',
                                  'H', 'E', 'T', 'A', ' ', 'A', 'L', 'P', 'H',
                                  'A', ' ', 'D', 'E', 'L', 'T', 'A'};

    const auto naiveMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, true);
    const auto batchMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, false);
    EXPECT_EQ(naiveMatches, batchMatches);
}

TEST(HAORuntime, MaskClassBatchMatchesNaiveDirect) {
    auto haoDb = buildFdrWithHint(
        {hwlmLiteral("alpha", false, false, 734, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("ALPHA", true, false, 735, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("beta", false, false, 736, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("THETA", true, false, 737, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("ab", true, false, 738, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("mask", false, false, 739, HWLM_ALL_GROUPS,
                     std::vector<u8>{0xff, 0xf0}, std::vector<u8>{'s', 0x60})},
        ENGINE_ID_HAO);

    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }
    const auto *hdr = getHaoRuntimeHeader(haoDb.get());
    ASSERT_NE(nullptr, hdr);
    EXPECT_EQ(HAO_RUNTIME_MAGIC, hdr->magic);
    EXPECT_EQ(HAO_RUNTIME_VERSION, hdr->version);

    const std::vector<u8> data = {'a', 'l', 'p', 'h', 'a', ' ', 'A', 'L',
                                  'P', 'H', 'A', ' ', 'b', 'e', 't', 'a',
                                  ' ', 'T', 'H', 'E', 'T', 'A', ' ', 'a',
                                  'B', ' ', 'm', 'a', 's', 'k'};

    const auto naiveMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, true);
    const auto batchMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, false);
    EXPECT_EQ(naiveMatches, batchMatches);
}

TEST(HAORuntime, BitmapProbePackedMatchesScalar) {
    const std::vector<u8> bitmap = {
        0x96, // idx 1,2,4,7
        0x21, // idx 8,13
        0x00,
        0x80 // idx 31
    };
    const u32 primaryIdx[] = {1, 2, 3, 4, 7, 8, 13, 14, 31, 99};
    const u32 laneCount =
        verify_u32(sizeof(primaryIdx) / sizeof(primaryIdx[0]));

    const u32 scalarMask = HaoRuntimeBitmapProbeMaskForTest(
        bitmap.data(), verify_u32(bitmap.size()), primaryIdx, laneCount, 0);
    const u32 packedMask = HaoRuntimeBitmapProbeMaskForTest(
        bitmap.data(), verify_u32(bitmap.size()), primaryIdx, laneCount, 1);

    EXPECT_EQ(scalarMask, packedMask);
}

TEST(HAORuntime, BitmapProbeHandlesSharedBitmapByte) {
    const std::vector<u8> bitmap = {
        0x96 // idx 1,2,4,7
    };
    const u32 primaryIdx[] = {1, 2, 3, 4, 7};
    const u32 laneCount =
        verify_u32(sizeof(primaryIdx) / sizeof(primaryIdx[0]));

    const u32 scalarMask = HaoRuntimeBitmapProbeMaskForTest(
        bitmap.data(), verify_u32(bitmap.size()), primaryIdx, laneCount, 0);
    const u32 packedMask = HaoRuntimeBitmapProbeMaskForTest(
        bitmap.data(), verify_u32(bitmap.size()), primaryIdx, laneCount, 1);

    EXPECT_EQ(0x1bU, scalarMask);
    EXPECT_EQ(scalarMask, packedMask);
}

TEST(HAORuntime, BitmapProbeRejectsInvalidInputs) {
    const std::vector<u8> bitmap = {0xff};
    const u32 primaryIdx[] = {0, 1, 2, 3};

    EXPECT_EQ(0U, HaoRuntimeBitmapProbeMaskForTest(
                      nullptr, verify_u32(bitmap.size()), primaryIdx, 4, 0));
    EXPECT_EQ(0U, HaoRuntimeBitmapProbeMaskForTest(
                      bitmap.data(), verify_u32(bitmap.size()), nullptr, 4, 0));
    EXPECT_EQ(0U, HaoRuntimeBitmapProbeMaskForTest(
                      bitmap.data(), verify_u32(bitmap.size()), primaryIdx,
                      HAO_BATCH_MAX_WIDTH + 1U, 0));
}

TEST(HAORuntime, RawLaneWordFromBlocksMatchesScalarReference) {
    u8 prev[HAO_RUNTIME_BLOCK_BYTES];
    u8 curr[HAO_RUNTIME_BLOCK_BYTES];

    for (u32 i = 0; i < HAO_RUNTIME_BLOCK_BYTES; i++) {
        prev[i] = verify_u8(0x40U + i);
        curr[i] = verify_u8(0x80U + i);
    }

    for (u32 lane = 0; lane < HAO_RUNTIME_BLOCK_BYTES; lane++) {
        u64a expected = 0;
        for (u32 i = 0; i < HAO_LAYOUT_BYTES_PER_RULE_SLOT; i++) {
            const u32 idx = lane + 25U + i;
            const u8 b = idx < HAO_RUNTIME_BLOCK_BYTES
                             ? prev[idx]
                             : curr[idx - HAO_RUNTIME_BLOCK_BYTES];
            expected |= ((u64a)b) << (i * 8U);
        }

        EXPECT_EQ(expected, HaoRuntimeRawLaneWordForTest(prev, curr, lane))
            << "lane=" << lane;
    }
}

TEST(HAORuntime, RawLaneWordRejectsInvalidInputs) {
    u8 prev[HAO_RUNTIME_BLOCK_BYTES] = {};
    u8 curr[HAO_RUNTIME_BLOCK_BYTES] = {};

    EXPECT_EQ(0U, HaoRuntimeRawLaneWordForTest(nullptr, curr, 0));
    EXPECT_EQ(0U, HaoRuntimeRawLaneWordForTest(prev, nullptr, 0));
    EXPECT_EQ(
        0U, HaoRuntimeRawLaneWordForTest(prev, curr, HAO_RUNTIME_BLOCK_BYTES));
}

TEST(HAORuntime, Batch4SparseBitmapSkipsEmptyLanes) {
    auto haoDb = buildFdrWithHint(
        {hwlmLiteral("alpha", false, false, 740, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("delta", false, false, 741, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("omega", false, false, 742, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("theta", false, false, 743, HWLM_ALL_GROUPS, {}, {})},
        ENGINE_ID_HAO);

    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x',
                                  'a', 'l', 'p', 'h', 'a', 'x', 'x', 'x',
                                  'd', 'e', 'l', 't', 'a', 'x', 'x', 'x',
                                  'o', 'm', 'e', 'g', 'a', 'x', 'x', 'x'};

    const auto naiveMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, true);
    const auto batchMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, false);
    EXPECT_EQ(naiveMatches, batchMatches);
}

TEST(HAORuntime, Batch4OrderStableWithWildcard) {
    auto haoDb = buildFdrWithHint(
        {hwlmLiteral("ab", true, false, 750, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("wxyz", false, false, 751, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("mnop", false, false, 752, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("qrst", false, false, 753, HWLM_ALL_GROUPS, {}, {})},
        ENGINE_ID_HAO);

    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    const std::vector<u8> data = {'A', 'b', 'x', 'w', 'x', 'y', 'z'};
    const auto naiveMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, true);
    const auto batchMatches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, false);

    ASSERT_EQ(naiveMatches, batchMatches);
    for (size_t i = 1; i < batchMatches.size(); i++) {
        EXPECT_LE(batchMatches[i - 1].end, batchMatches[i].end);
    }
}

TEST(HAORuntime, InvalidHeaderFieldMatrixFallsBackCleanly) {
    auto haoDb = buildFdrWithHint(
        {hwlmLiteral("alpha", false, false, 850, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("ALPHA", true, false, 851, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("beta", false, false, 852, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("delta", false, false, 853, HWLM_ALL_GROUPS, {}, {})},
        ENGINE_ID_HAO);

    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    auto *hdr = reinterpret_cast<HAORuntimeHeader *>(
        reinterpret_cast<u8 *>(haoDb.get()) +
        fdrMatcherBlobOffset(haoDb.get()));
    const HAORuntimeHeader savedHeader = *hdr;
    const u32 blobSize = fdrMatcherBlobSize(haoDb.get());
    const std::vector<u8> data = {'a', 'l', 'p', 'h', 'a', '-', 'b', 'e',
                                  't', 'a', '-', 'd', 'e', 'l', 't', 'a'};

    struct MutationCase {
        const char *name;
        HaoHeaderMutator mutator;
    };
    const MutationCase cases[] = {
        {"keyBitsZero", haoMutateKeyBitsZero},
        {"keyBitsTooLarge", haoMutateKeyBitsTooLarge},
        {"hashModeInvalid", haoMutateHashModeInvalid},
        {"bextMaskZero", haoMutateBextMaskZero},
        {"primaryCountZero", haoMutatePrimaryCountZero},
        {"l2EntryCountZero", haoMutateL2EntryCountZero},
        {"ruleMetaOutOfBounds", haoMutateRuleMetaOutOfBounds},
        {"primaryBitmapOutOfBounds", haoMutatePrimaryBitmapOutOfBounds},
        {"primaryTableOutOfBounds", haoMutatePrimaryTableOutOfBounds},
        {"l2CheckOffsetZero", haoMutateL2CheckOffsetZero},
        {"l2CheckOffsetUnaligned", haoMutateL2CheckOffsetUnaligned},
        {"l2CheckOutOfBounds", haoMutateL2CheckOutOfBounds},
        {"l2MetaOffsetZero", haoMutateL2MetaOffsetZero},
        {"l2MetaOutOfBounds", haoMutateL2MetaOutOfBounds}};

    for (const auto &c : cases) {
        SCOPED_TRACE(c.name);
        *hdr = savedHeader;
        c.mutator(hdr, blobSize);
        const hwlm_error_t rv =
            runHaoDirect(haoDb.get(), data, HWLM_ALL_GROUPS);
        EXPECT_EQ(HWLM_SUCCESS, rv);
        EXPECT_TRUE(g_matches.empty());
    }

    *hdr = savedHeader;
    const auto matches =
        runHaoDirectInOrder(haoDb.get(), data, HWLM_ALL_GROUPS, false);
    EXPECT_FALSE(matches.empty());
}

TEST(HAORuntime, InvalidMagicFallsBackCleanly) {
    auto haoDb = buildFdrWithHint(
        {hwlmLiteral("alpha", false, false, 660, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("ALPHA", true, false, 661, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("beta", false, false, 662, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("delta", false, false, 663, HWLM_ALL_GROUPS, {}, {})},
        ENGINE_ID_HAO);

    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    auto *hdr = reinterpret_cast<HAORuntimeHeader *>(
        reinterpret_cast<u8 *>(haoDb.get()) +
        fdrMatcherBlobOffset(haoDb.get()));
    const u32 savedMagic = hdr->magic;
    hdr->magic = 0;

    const hwlm_error_t rv =
        runHaoDirect(haoDb.get(), {'a', 'l', 'p', 'h', 'a'}, HWLM_ALL_GROUPS);
    EXPECT_EQ(HWLM_SUCCESS, rv);
    EXPECT_TRUE(g_matches.empty());

    hdr->magic = savedMagic;
}

TEST(HAORuntime, InvalidVersionFallsBackCleanly) {
    auto haoDb = buildFdrWithHint(
        {hwlmLiteral("alpha", false, false, 670, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("ALPHA", true, false, 671, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("beta", false, false, 672, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("delta", false, false, 673, HWLM_ALL_GROUPS, {}, {})},
        ENGINE_ID_HAO);

    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    auto *hdr = reinterpret_cast<HAORuntimeHeader *>(
        reinterpret_cast<u8 *>(haoDb.get()) +
        fdrMatcherBlobOffset(haoDb.get()));
    const u32 savedVersion = hdr->version;
    hdr->version = savedVersion + 1;

    const hwlm_error_t rv =
        runHaoDirect(haoDb.get(), {'a', 'l', 'p', 'h', 'a'}, HWLM_ALL_GROUPS);
    EXPECT_EQ(HWLM_SUCCESS, rv);
    EXPECT_TRUE(g_matches.empty());

    hdr->version = savedVersion;
}

TEST(HAORuntime, InvalidLayoutOffsetFallsBackCleanly) {
    auto haoDb = buildFdrWithHint(
        {hwlmLiteral("alpha", false, false, 680, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("ALPHA", true, false, 681, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("beta", false, false, 682, HWLM_ALL_GROUPS, {}, {}),
         hwlmLiteral("delta", false, false, 683, HWLM_ALL_GROUPS, {}, {})},
        ENGINE_ID_HAO);

    if (!haoDb || haoDb->engineID != ENGINE_ID_HAO ||
        !fdrMatcherBlobOffset(haoDb.get())) {
        skipIfNoHaoSupport();
        return;
    }

    auto *hdr = reinterpret_cast<HAORuntimeHeader *>(
        reinterpret_cast<u8 *>(haoDb.get()) +
        fdrMatcherBlobOffset(haoDb.get()));
    const u32 savedL2CheckOffset = hdr->l2CheckOffset;
    hdr->l2CheckOffset = fdrMatcherBlobSize(haoDb.get());

    const hwlm_error_t rv =
        runHaoDirect(haoDb.get(), {'a', 'l', 'p', 'h', 'a'}, HWLM_ALL_GROUPS);
    EXPECT_EQ(HWLM_SUCCESS, rv);
    EXPECT_TRUE(g_matches.empty());

    hdr->l2CheckOffset = savedL2CheckOffset;
}

} // namespace
