# User Guide

<!-- md-trans-meta sourceCommit=6400f5a14a110374b98507d977632f9ea6a4744d translatedAt=2026-11-30T07:31:39.011Z pushedAt=2026-12-02T09:50:52.254Z nl=2 -->

This document introduces how to set Grey compilation parameters and use feedback-driven optimization for regular expression matching and universal bytecode of Ultrascan, including compilation parameter override and reset, feedback-based optimization process, and cross-platform bytecode deployment. It is intended for users who compile and scan rule sets on AArch64 and x86 platforms.

## Prerequisites

You have installed and compiled Ultrascan by following instructions in [Installation Guide](./installation_guide.md). If feedback-driven optimization for regular expression matching is required, the corresponding build option must be explicitly enabled on the AArch64 platform.

## Grey Compilation Parameter Settings

Ultrascan no longer reads `config.txt` from the repository root directory, the executable file directory, or its parent directory. When you need to adjust Grey compilation parameters, call `hs_set_grey_overrides()` before compiling the database; after compilation is complete, you can call `hs_reset_grey_overrides()` to restore the default values.

The commonly used configuration items are as follows:

- `allowLily`: Enables or disables the short-byte optimization feature. The value can be `1` (enable) or `0` (disable).
- `allowNeoFdr`: Enables or disables the false-positive blocking feature. The value can be `1` (enable) or `0` (disable). This configuration item is not used for enabling feedback-driven optimization for regular expression matching introduced in V5.8.0.
- `allowHao`: Enables or disables the Hao multi-pattern matching algorithm. The default value `0` indicates that the algorithm is disabled; the value `1` indicates that the compiler can select Hao. For specific conditions, see below.

Usage example:

```c
hs_error_t err = hs_set_grey_overrides(
    "allowLily:1;allowNeoFdr:1;");
if (err != HS_SUCCESS) {
    /* The override string is invalid, and the original configuration remains unchanged. */
}

/* Call hs_compile_*() to compile the database. */

hs_reset_grey_overrides();
```

The Grey override string format is `key:value;key:value;...`. Passing `NULL` or an empty string also restores the default values. The configuration is shared at the process level. It is recommended that the settings be complete before compilation, and that concurrent modification be avoided during compilation.

For the complete configuration format, error handling, example program parameters, and API definitions, see [Grey Configuration APIs](./api_reference.md#grey-configuration-apis).

## Hao Multi-Pattern Matching Algorithm

Hao is a multi-pattern matching algorithm for the AArch64 platform. It reduces candidate matching overhead through bitmap and L1 hash table filtering, along with L2 SVE parallel verification. It operates on the literals or fragments extracted by the compiler; full rule matching and reporting are still performed downstream by Ultrascan. Therefore, the original regular expression syntax and scanning APIs remain unchanged.

### Enablement and Applicable Scope

Hao is disabled by default. Call `hs_set_grey_overrides("allowHao:1;")` before compiling the database, or pass `-G "allowHao:1;"` in `hsdump` or `hsbench` to enable the use of Hao, without separately calling the internal engine interface. After it is enabled, the following conditions must still be satisfied:

- Compilation must reach the FDR engine-selection stage; engines such as Noodle and Teddy may still take precedence for literal sets that suit them.
- Hao is selected based on the literal set of each internal matcher. If the set contains fewer than 1,000 literals, Hao is not selected. If it contains between 1,000 and 3,999 literals, the average literal length must be at least 7.5 bytes. If it contains 4,000 or more literals, the set passes the scale filter. These thresholds apply to internal literals or fragments, not to the number or length of the input regular expressions.
- The DOT candidate path additionally requires at least 4,000 internal literals. This check applies to automatic selection, to an explicit `haoHashMode:2` setting, and to DOT variants in universal bytecode, and must be followed by the feasibility and collision-bucket checks. `haoHashMode` only selects the hash path and does not bypass admission. The scale conditions for BEXT remain unchanged.
- The compiler must be able to completely cover the set, including case-insensitivity and additional mask/cmp constraints. When there are unsupported literals, mask conflicts, the expansion limit being exceeded, or insufficient table capacity, other matching engines continue to be used.
- After candidate construction, collision buckets must not exceed 5% of the non-empty L1 table buckets (exactly 5% is allowed). Above this threshold, normal automatic compilation falls back to FDR; universal-bytecode compilation checks DOT/BEXT respectively and does not retain unqualified variants. This ratio is a rule table-building statistic and cannot guarantee that throughput under a real corpus is necessarily higher than FDR; a performance comparison under identical conditions should still be performed before deployment.
- The build artifact includes the required kernel, and the runtime platform satisfies the requirements in the following table.

| Path | Instruction Set Requirement | Runtime SVE Vector Length |
| --- | --- | --- |
| DOT | SVE | At least 256 bits |
| BEXT | SVE, SVE2, SVE2 BitPerm | At least 256 bits |

Normal compilation and `hsbench -e` use single-path selection: with `haoHashMode:0`, BEXT is preferred when available; otherwise DOT is attempted. If BEXT is explicitly specified but the platform does not support it, the Hao build is not adopted and DOT is not automatically selected instead. If the runtime vector length is insufficient, the reserved FDR path is used. Hao's performance benefit depends on the rule set and corpus; you are advised to compare hit counts, throughput, and database size according to [Quick Start](./quick_start.md#hao-algorithm-verification-and-tuning).

### Grey Parameters

All Hao parameters are set through Grey override strings; the legacy Hao environment variables and `config.txt` are no longer read.

| Parameter | Default Value | Description |
| --- | ---: | --- |
| allowHao | 0 | `1` allows Hao to be selected, while `0` disables it. This does not skip the scale and feasibility checks. |
| haoHashMode | 0 | For single-path compilation: `0` indicates automatic, `1` specifies BEXT, and `2` specifies DOT. The multi-variant compilation behavior in universal bytecode is described in the next section. |
| haoKeyBits | 0 | Target key width for BEXT's automatic selector search. The default value `0` indicates 18–22 bits. 12–22 bits can be used for manual tuning. The final key width also depends on the number of available bits. |
| haoSelectorMode | 0 | Bit selection policy for BEXT: `0` indicates automatic, `1` indicates default, `2` indicates dynamic expansion, `3` indicates hash optimization, and `4` indicates high-bit alignment. The automatic policy compares the default, dynamic expansion, and high-bit alignment candidates by default. |
| haoDebug | 0 | Bit mask: `1` outputs engine selection information to stderr, `2` outputs compilation statistics, and `4` enables runtime statistics. Bits can be combined. For example, `3` outputs selection information and compilation statistics. Runtime statistics also require a dedicated build; see [Developer Guide](./developer_guide.md#diagnostics-and-verification). |
| haoDebugAuto | 0 | Effective only in builds with `DUMP_SUPPORT`: a non-zero value outputs candidate statistics for the BEXT automatic search; a valid value less than 18 will also extend the search range downward. For example, `16` expands the search to 16–22 bits. |

`haoKeyBits` and `haoDebugAuto` are used for the BEXT automatic search with `haoSelectorMode:0`; an explicit selector policy uses a 22-bit target key width. DOT uses a 22-bit key space and does not use the BEXT key width and selector tuning parameters. You are advised to keep the automatic configuration and first confirm via `haoDebug:3` whether Hao is actually generated.

`haoDebug:1` will also output `[HAO][Admission]`, which includes the path, the number of literals, the collision bucket ratio, the 5% threshold, and the `ACCEPT` or `REJECT_COLLISION` decision. After BEXT is rejected in universal bytecode, DOT may still be selected if it passes admission and is executable; FDR is used as a fallback only when no usable Hao variant remains. The new admission conditions apply at compile time, and existing databases must be recompiled for them to take effect.

### Hao in Universal Bytecode

The public `fat_hs_*` compilation APIs and `hsdump -U`, when Hao is allowed and the filtering is passed, retain the FDR fallback table for the AArch64 part of the bytecode and attach the DOT/BEXT variants that are supported by the compilation host and were successfully built. Hao is disabled for the x86 part. Multi-variant compilation attempts DOT and BEXT separately, and `haoHashMode` is not used to restrict the output to a single variant. Capabilities absent on the compilation host cannot produce a corresponding variant; for example, universal bytecode generated on an x86 host carries no Hao variants.

After loading, execution follows the priority of BEXT, DOT, and FDR based on the variants carried by the database, the kernels compiled into the runtime library, the CPU/OS capabilities, and the current SVE vector length. In this way, the same universal bytecode can run on platforms that satisfy the basic deployment requirements but differ in SVE capabilities.

`hsbench -e` is used to compare the single path specified by Grey; although it uses the universal bytecode container, it does not generate the multi-variant combination described above. When verifying an actual deployment file, use `hsdump -U` to generate the file, and then load it via `hsbench -U FILE`. During the loading of an existing database, `-G` will not rebuild or change the hash path within it.

## Feedback-driven Optimization for Regular Expression Matching

Feedback-driven optimization for regular expression matching is a new feature introduced in V5.8.0. It is applicable to service corpora where a small number of front-end fragments are triggered frequently but rule reporting is rarely produced. Its usage flow is as follows:

1. Use a normal compilation API to generate a baseline database.
2. Use the scanning API with a collector to collect service corpora.
3. Filter high-waste fragments by threshold and generate feedback.
4. Recompile the same rule set using the feedback.
5. After verifying the matching results, switch to the new database and continue observing performance.

Note the following when using it:

- Currently, only AArch64 is supported, and `-DHS_ENABLE_FP_FEEDBACK=ON` must be explicitly set at build time.
- A collector is bound to a specific database object that creates it and borrows that object's lifetime.
- A collector does not support concurrent writes from multiple threads. Each scanning thread should use an independent collector, and the collectors are merged after writing stops.
- Baseline compilation and feedback-based compilation must use the same expressions, IDs, flags, extended parameters, modes, and key Grey configurations.
- Before and after feedback-based compilation, the final matching results should be verified with service corpora; performance sampling must not be used as a substitute for correctness verification.
- As the public stream close/reset APIs do not carry a collector, the corresponding EOD stage is not within the sampling scope.
- Builds with this capability disabled still export the relevant public symbols, but functional calls return `HS_ARCH_ERROR`; common service paths should continue to call the original compilation and scanning APIs.

For a first-time experience, it is recommended that you follow the [hspgo tool workflow](./quick_start.md#hspgo-feedback-driven-optimization-tool-for-regular-expression-matching). For application integration, refer to [Feedback-driven Optimization APIs for Regular Expression Matching](./api_reference.md#feedback-driven-optimization-apis-for-regular-expression-matching).

## Universal Bytecode

When you need to deploy the same rule set bytecode to both x86 and Kunpeng computing platforms, you can use `hsdump` to generate universal bytecode, or call the `fat_hs_*` public APIs to complete compilation, serialization, and deserialization.

For tool operations, see [Quick Start](./quick_start.md#hsdump-universal-bytecode-generation-tool). For function definitions, see [Universal Bytecode APIs](./api_reference.md#universal-bytecode-apis).

## Change History

| Version | Date | Description |
| --- | --- | --- |
| 01 | 2026-12-30 | This is the first official release. |
