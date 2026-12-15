# Developer Guide

<!-- md-trans-meta sourceCommit=6400f5a14a110374b98507d977632f9ea6a4744d translatedAt=2026-11-30T07:27:10.598Z pushedAt=2026-12-02T07:37:02.769Z nl=2 -->

This document is intended for developers and maintainers of the internal Ultrascan implementation. It describes the functions, parameters, and return values of the KHSEL internal functions, as well as the compilation process, data layout, runtime path selection, and diagnostic methods of the Hao algorithm.

The function definitions, parameters, return values, lifecycles, and minimal usage examples of the newly added public APIs in Ultrascan are detailed in [API Reference](./api_reference.md). This developer guide does not maintain the item-by-item definitions of these public APIs; the public header files and the API reference prevail.

## KHSEL Internal Function Description

>![NOTICE](public_sys-resources/icon-notice.gif) **NOTICE:**
>The functions in KHSEL (`KHSEL_xxx`) are internal Ultrascan APIs, and applications do not need to call them explicitly.

The optimized functions in KHSEL are as follows:

|Function|Description|
|--|--|
| KHSEL_BuildLily | Compilation function for short-rule (single byte) matching. |
| KHSEL_LilyRunExec | Execution function for short-rule (single byte) matching. |
| KHSEL_BuildLilyForTeddy | Compilation function for short-rule (2–4 bytes) matching. |
| KHSEL_LilyForTeddyRunExec | Execution function for short-rule (2–4 bytes) matching. |

The KHSEL source code has been integrated into the `src/kunpeng-enhanced` directory of the Ultrascan repository. Therefore, you do not need to install the KHSEL software package separately.

### `KHSEL_BuildLily`

Function description: Compiles single-byte rules in the rule set and outputs a mask after compilation.

```c++
std::vector<u8> KHSEL_BuildLily(
    std::map<char, lilyReport> &lily,
    std::vector<u32> &reportVec,
    std::vector<u32> &ekeyVec,
    u8 &flagsQuiet);
```

| Parameter | Description | Input/Output |
| --- | --- | --- |
| lily | Single-byte rule set. | Input |
| reportVec | Report IDs corresponding to the single-byte rules. | Output |
| ekeyVec | ekeys corresponding to the single-byte rules. | Output |
| flagsQuiet | Quiet-mode bitmask of the single-byte rules, with each bit corresponding to one rule. | Output |

A mask is returned after rule compilation.

### `KHSEL_LilyRunExec`

Function description: Matches the runtime input data based on the single-byte rule mask output from compilation.

```c
hs_error_t KHSEL_LilyRunExec(const struct RoseEngine *rose,
                             hs_scratch_t *scratch);
```

| Parameter | Description | Input/Output |
| --- | --- | --- |
| rose | RoseEngine object that stores the compile-time output. It must be non-empty. | Input |
| scratch | Temporary memory space used for the current scan. It must be non-empty. | Input |

Return value description:

| Return Value | Description |
| --- | --- |
| `0` (`KHSEL_MATCHING_SUCCESS`) | Matching is completed normally. |
| `1` (`KHSEL_MATCHING_TERMINATED`) | Matching is terminated prematurely, for example, when the user callback function requests to stop matching. |

### `KHSEL_BuildLilyForTeddy`

Function description: Compiles 2-to-4-byte rules in the rule set and outputs the lilyTeddy bytecode after compilation.

```c++
ue2::bytecode_ptr<lilyTeddy> KHSEL_BuildLilyForTeddy(
    std::map<std::string, lilyReport> &lilyForTeddy,
    std::priority_queue<LilyForTeddyPair,
                        std::vector<LilyForTeddyPair>,
                        CompareStringLength> &lilyForTeddyPQ,
    std::vector<u32> &reportVec,
    std::vector<u32> &ekeyVec,
    std::vector<u32> &lenVec);
```

| Parameter | Description | Input/Output |
| --- | --- | --- |
| lilyForTeddy | 2-to-4-byte rule set. | Input |
| lilyForTeddyPQ | Priority queue sorted by rule length. | Input |
| reportVec | Report IDs corresponding to the rules. | Output |
| ekeyVec | ekeys corresponding to the rules. | Output |
| lenVec | Lengths corresponding to the rules. | Output |

The lilyTeddy bytecode after rule compilation is returned.

### `KHSEL_LilyForTeddyRunExec`

Function description: Matches the runtime input data based on the mask output from compilation.

```c
hs_error_t KHSEL_LilyForTeddyRunExec(const struct RoseEngine *rose,
                                     hs_scratch_t *scratch);
```

| Parameter | Description | Input/Output |
| --- | --- | --- |
| rose | RoseEngine object that stores the compile-time output. It must be non-empty. | Input |
| scratch | Temporary memory space used for the current scan. It must be non-empty. | Input |

Return value description:

| Return Value | Description |
| --- | --- |
| `0` (`KHSEL_MATCHING_SUCCESS`) | Matching is completed normally. |
| `1` (`KHSEL_MATCHING_TERMINATED`) | Matching is terminated prematurely, for example, when the user callback function requests to stop matching. |

## Hao Algorithm Implementation

Hao is located at `src/fdr/` and is used to match the string fragments (literals) extracted by the compiler. The internal matching engine is responsible for scanning these fragments, after which the Rose interpreter completes the rule matching.

For the enabling method, selection thresholds, and platform requirements, see [User Guide](./user_guide.md#hao-multi-pattern-matching-algorithm). The following functions are all internal interfaces called by the engine; applications continue to use the original public APIs.

### Compilation and Table Layout

| Stage | Main Entry | Function |
| --- | --- | --- |
| Selection | fdrBuildProtoInternal | Normal selection considers Teddy first, and then Hao as a candidate. |
| Check | analyzeHAOFeasibility | Checks the target capabilities, the support status of all literals and their mask constraints, and the table capacity. |
| Admission | tryBuildHaoProto | Requires at least 4000 literals for the DOT candidate path; the collision-bucket ratio must not exceed 5%. |
| Serialization | buildHAOBlob / buildHAOVariants | Outputs single-path or multi-variant bytecode. |

The collision bucket ratio is calculated as `collisionBuckets/nonEmptyPrimary`. Multi-variant compilation checks DOT and BEXT separately. The DOT candidate path requires at least 4000 internal literals; automatic selection, explicit `haoHashMode:2` setting, and universal variants all enforce this threshold. The above conditions are used for heuristic selection and do not guarantee that measured performance is better than FDR; after a candidate is rejected, selection continues with other engines.

| Path | Hashing Method | Default Key Width |
| --- | --- | --- |
| DOT | Computes the dot product of 16-bit elements and a coefficient vector. | 22 bits |
| BEXT | Extracts the hash key from selected bits. | 18 to 22 bits (automatic search) |

| Data Structure | Purpose |
| --- | --- |
| Bitmap | Marks hash keys that have candidate rules. |
| L1 hash table | Saves the L2 start offsets and entry counts. |
| L2 table | Saves 4 groups of rule values and check masks in each entry. |
| Metadata | Saves rule indexes, boundaries, report IDs, and group information. |

Each verification slot saves at most 8 bytes of internal fragments and does not limit the user regular expression length. The compiler merges case-insensitivity and additional mask constraints; if a rule cannot be fully covered, the scheme is rejected. The same L2 range can be reused, and report metadata follows the FDR bucket order.

### Multi-Variant and Runtime Dispatch

`CompileContext::haoVariants` distinguishes the compilation intent. When Hao is selected and successfully built, the layout is as follows:

| Compilation Entry | Hao Layout |
| --- | --- |
| Normal `hs_compile` series APIs, `hsbench -e` | Selects a single DOT or BEXT layout according to `haoHashMode`. |
| Public `fat_hs_*` compilation APIs, `hsdump` | Retains the FDR fallback and adds the DOT/BEXT variants supported by the host. |

The universal bytecode contains only the Hao variants that the compilation host supports and were successfully built; the x86 part does not enable Hao. The FDR fallback table is saved in the parent object, and `HAOVariants` records the variant offsets and the fallback engine ID.

At runtime, the database must contain the corresponding variant, the database must have the corresponding kernel built, and the CPU/OS must support the required instructions. When the conditions are met, selection follows the order in the table below:

| Priority | Path | Instruction and Vector-Length Requirement |
| --- | --- | --- |
| 1 | BEXT | SVE, SVE2, SVE2 BitPerm; at least 32 bytes. |
| 2 | DOT | SVE; at least 32 bytes. |
| 3 | FDR | Fallback when Hao execution conditions are insufficient. |

DOT/BEXT instantiate the shared `hao_engine.c` via `hao_dot.c` and `hao_bext.c`, respectively, and the public dispatch code maintains the Armv8-A+CRC baseline. The scan completes hash computation, bitmap filtering, L1 lookup, L2 verification, and callback reporting in sequence, and handles stream history and trailing boundaries.

### Key Internal Interfaces

Compile-time functions are located in the `ue2` namespace and declared in `src/fdr/hao_compile.h`; runtime functions are declared in `src/fdr/hao_runtime.h`.

#### `analyzeHAOFeasibility`

Function description: Checks the feasibility of the Hao build and optionally outputs intermediate compilation results.

```c++
bool analyzeHAOFeasibility(
    const target_t &target,
    const std::vector<hwlmLiteral> &lits,
    const Grey &grey,
    HAOFeasibilityResult *result,
    HAOCompileArtifacts *artifacts,
    const std::vector<u32> *reportOrder = nullptr);
```

| Parameter | Description | Input/Output |
| --- | --- | --- |
| target | Target platform capability. | Input |
| lits | Internal literal set. | Input |
| grey | Compilation configuration. | Input |
| result | Feasibility result and reason, which can be empty. | Output |
| artifacts | Intermediate compilation result, which can be empty. | Output |
| reportOrder | Optional report order. | Input |

`true` indicates that the build is feasible and `false` indicates that the build is not feasible. The additional DOT scale threshold and the 5% collision-bucket limit are checked separately by the caller `tryBuildHaoProto()`.

#### `buildHAOBlob`

Function description: Serializes a single DOT or BEXT compilation result.

```c++
bytecode_ptr<u8> buildHAOBlob(const HAOCompileArtifacts &artifacts);
```

| Parameter | Description | Input/Output |
| --- | --- | --- |
| artifacts | Built Hao compilation result. | Input |

`bytecode_ptr<u8>` that owns the bytecode is returned. A null pointer is returned if the input is invalid.

#### `buildHAOVariants`

Function description: Encapsulates the available DOT/BEXT layouts and the FDR fallback engine ID.

```c++
bytecode_ptr<u8> buildHAOVariants(
    const HAOCompileArtifacts *dot,
    const HAOCompileArtifacts *bext,
    u32 fallback);
```

| Parameter | Description | Input/Output |
| --- | --- | --- |
| dot | DOT compilation result, which can be empty. | Input |
| bext | BEXT compilation result, which can be empty. | Input |
| fallback | Fallback engine ID in the parent object. | Input |

The `HAOVariants` bytecode is returned. At least one variant must be valid. A null pointer is returned if the parameters are invalid or sub-layout building fails. The FDR table is not copied into the variant bytecode.

#### `haoSelectPath`

Function description: Selects the execution path without performing a scan.

```c
u32 haoSelectPath(const struct HAOVariants *variants,
                  u64a features, u64a kernels, u32 vl);
```

| Parameter | Description | Input/Output |
| --- | --- | --- |
| variants | Validated variant description. | Input |
| features | Available CPU/OS capability bits. | Input |
| kernels | Kernel capability bits built in the database. | Input |
| vl | Current SVE vector length, in bytes. | Input |

`HAO_PATH_BEXT`, `HAO_PATH_DOT`, or `HAO_PATH_FDR` can be returned. `HAO_PATH_FDR` is returned if `variants` is empty or `vl` is less than 32.

#### `HaoEngineExec` and `HaoVariantsExec`

Function description: Execute single-path and multi-variant layouts, respectively; FDR fallback is performed if Hao conditions are not met.

```c
hwlm_error_t HaoEngineExec(const struct FDR *fdr,
                           const struct FDR_Runtime_Args *a,
                           hwlm_group_t control);

hwlm_error_t HaoVariantsExec(const struct FDR *fdr,
                             const struct FDR_Runtime_Args *a,
                             hwlm_group_t control);
```

| Parameter | Description | Input/Output |
| --- | --- | --- |
| fdr | Parent object that saves the Hao layout and fallback table. | Input |
| a | Scan parameters such as input data, history data, and callback. | Input |
| control | Bitmask of rule groups enabled for the current scan. | Input |

With valid input, the underlying scan status is returned. `HWLM_SUCCESS` indicates scan completion and `HWLM_TERMINATED` indicates termination. When the input or layout is invalid, `HaoVariantsExec()` returns `HWLM_TERMINATED`, while `HaoEngineExec()` retains the existing behavior of returning `HWLM_SUCCESS`; corrupted databases should be rejected at load time via `haoValidateDatabase()`.

#### `HaoDotExec` and `HaoBextExec`

Function description: Execute the DOT and BEXT scan kernels, respectively.

```c
hwlm_error_t HaoDotExec(const struct HAORuntimeHeader *hdr,
                        const struct FDR_Runtime_Args *a,
                        hwlm_group_t control);

hwlm_error_t HaoBextExec(const struct HAORuntimeHeader *hdr,
                         const struct FDR_Runtime_Args *a,
                         hwlm_group_t control);
```

| Parameter | Description | Input/Output |
| --- | --- | --- |
| hdr | Validated single-path Hao layout. | Input |
| a | Current scan parameter. | Input |
| control | Bitmask of the enabled rule groups. | Input |

An internal scan status such as `HWLM_SUCCESS` or `HWLM_TERMINATED` is returned. Instruction capability and vector length checks must be completed before the call; the two entries are controlled by the `HS_BUILD_HAVE_SVE` and `HS_BUILD_HAVE_SVEBITPERM` build macros, respectively.

### Diagnostics and Verification

| Parameter | Purpose | Condition |
| --- | --- | --- |
| haoDebug:1 | Outputs selection and collision-bucket admission results. | Set when compiling the database. |
| haoDebug:2 | Outputs coverage, bucket distribution, and L2 reuse statistics. | Set when compiling the database. |
| haoDebugAuto | Outputs BEXT auto-search candidates. | Requires `DUMP_SUPPORT`. |
| haoDebug:4 | Outputs scan, L1/L2 hit, and hotspot statistics. | Requires `HAO_ENABLE_RUNTIME_STATS=1`. |

`haoDebugAuto:16` can extend the default 18-to-22-bit search to 16-to-22 bits. When `DUMP_SUPPORT` is supported and `Grey::DUMP_HAO` is enabled, `hsdump` outputs `hao_compile_stats_<matcher>.txt` and `hao_l2map_<matcher>.txt`; multi-variant file names carry normalized DOT/BEXT markers.

`HAO_ENABLE_RUNTIME_STATS` defaults to `0` and is not a standalone CMake option. The diagnostic build command is as follows:

```bash
mkdir -p /opt/Ultrascan/build-hao-stats
cd /opt/Ultrascan/build-hao-stats
cmake .. -DCMAKE_BUILD_TYPE=DEBUG \
    -DCMAKE_C_FLAGS="-DHAO_ENABLE_RUNTIME_STATS=1" \
    -DCMAKE_CXX_FLAGS="-DHAO_ENABLE_RUNTIME_STATS=1"
make -j
```

At runtime, pass `-G "allowHao:1;haoDebug:4;"`. The English half-width double quotes prevent the shell from splitting the semicolons. This switch is read at the first Hao scan and must be retained until the first scan; statistics are output to stderr when the process exits. Statistics use process-level counters and tables, so single-threaded diagnostics are recommended; formal throughput tests should disable statistics.

After completing the AArch64 build, run `./bin/unit-internal --gtest_filter='HAO*.*'` to verify the related functions. For the single-path and deployment file verification methods of business rule sets, see the "Hao Algorithm Verification and Tuning" section in [Quick Start](./quick_start.md#hao-algorithm-verification-and-tuning).

## Change History

|Version|Date|Description|
|--|--|--|
| 01 | 2026-12-30 | This is the first official release. |
