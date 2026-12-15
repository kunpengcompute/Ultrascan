# Release Notes

<!-- md-trans-meta sourceCommit=bce3c2d4de9f6dc6a52357475bf90ac773a74e24 translatedAt=2026-11-30T07:31:51.418Z pushedAt=2026-12-02T08:36:08.630Z nl=2 -->

## Change History

|Date|Description|
|--|--|
|2026-12-30|This is the fourth official release. Added filter logic check optimization in false-positive blocking and the Hao multi-pattern matching algorithm feature, based on the Kunpeng computing platform.|
|2026-09-30|This is the third official release. Added mcsheng algorithm optimization, feedback-driven optimization for regular expression matching, and Grey configuration optimization, based on the Kunpeng computing platform.|
|2026-06-30|This is the second official release. Added the universal bytecode function based on the new Kunpeng 920 processor model.|
|2026-03-30|This is the first official release. Optimized the Ultrascan short-byte (2–4 bytes) rule matching algorithm based on the new Kunpeng 920 processor model, and added the `KHSEL_BuildLilyForTeddy` and `KHSEL_LilyForTeddyRunExec` algorithms.|

## Version Mapping

### Product Version Information

|Item|Description|
|--|--|
|Product Name|Kunpeng BoostKit|
|Product Version|26.3.0|
|Software Name|Ultrascan|
|Software Version|5.9.0|

### OS, Compiler, and CPU

|OS|CPU|Compiler|
|--|--|--|
|openEuler 22.03 LTS SP4|New Kunpeng 920 processor model|GCC 10.3.1|
|openEuler 24.03 LTS SP3|New Kunpeng 920 processor model|GCC 12.3.1|

### Virus Scan Results

This feature is released in the form of source code and does not involve software packages. Therefore, virus scanning is not required.

## V5.9.0

### Change Description

This version adds filter logic check optimization in false-positive blocking and the Hao multi-pattern matching algorithm, and supports DOT/BEXT paths and universal bytecode runtime dispatch.

#### New Features

|Feature|Description|
|--|--|
|Filter logic check optimization in false-positive blocking|Added filter logic check optimization in false-positive blocking based on the new Kunpeng 920 processor model.|
|Hao multi-pattern matching algorithm|Added the AArch64 DOT/BEXT matching path, BEXT bit selection and automatic key width tuning, L2 bucket reuse, and diagnostic statistics. Hao is disabled by default. The Grey parameter `allowHao:1` can be set to allow the compiler to select Hao. The AArch64 part retains FDR fallback and Hao variants that are supported by the compilation host and were successfully built, and execution is dispatched in the order of BEXT, DOT, and FDR at runtime; the common code uses the Armv8-A+CRC baseline, and optional kernels are built separately.|

#### Modified Features

None

#### Removed Features

None

### Resolved Issues

None

### Known Issues

None

## V5.8.0

### Change Description

This version adds mcsheng algorithm optimization, feedback-driven optimization for regular expression matching, and Grey configuration optimization.

#### New Features

| Feature | Description                                     |
|--|------------------------------------------|
| mcsheng algorithm optimization | Added mcsheng algorithm optimization based on the new Kunpeng 920 processor model.  |
| Feedback-driven optimization for regular expression matching | Added a closed-loop process spanning runtime collection, feedback generation, and feedback-based compilation on the AArch64 platform, which is disabled by default and must be explicitly enabled at build time. |
| Grey configuration optimization | Optimized the Grey configuration method to support setting and resetting process-level Grey configuration through public APIs. |

#### Modified Features

None

#### Removed Features

None

### Resolved Issues

None

### Known Issues

None

## V5.7.0

### Change Description

This version adds the universal bytecode function, which allows rule-set bytecode to be deployed on x86 and Kunpeng computing platforms. The original Hyperscan is officially renamed Ultrascan, and Ultrascan 5.7.0 is released.

#### New Features

|Feature| Description                                     |
|--|------------------------------------------|
|Universal bytecode feature| Added the universal bytecode feature based on the new Kunpeng 920 processor model.  |

#### Modified Features

None

#### Removed Features

None

### Resolved Issues

None

### Known Issues

None

## V2.6.0

### Change Description

This version optimizes the Hyperscan short-byte (2–4 bytes) rule matching algorithm.

#### New Features

|Feature| Description                                     |
|--|------------------------------------------|
|Short-rule bypass technology|Optimized the Hyperscan short-byte (2–4 bytes) rule matching algorithm based on the new Kunpeng 920 processor model.|

#### Modified Features

None

#### Removed Features

None

### Resolved Issues

None

### Known Issues

None

## V2.5.3

### Change Description

This version optimizes the Hyperscan multi-pattern matching algorithm and the long string validation on the Rose interpreter backend, and adds a short-rule bypass algorithm switch.

#### New Features

None

#### Modified Features

|Feature|Description|
|--|--|
|KHSEL|Optimized the Hyperscan multi-pattern matching algorithm. Optimized the long string validation on the Rose interpreter backend. Added a configuration item for toggling the short-rule bypass algorithm.|

#### Removed Features

None

### Resolved Issues

None

### Known Issues

None

## V2.5.1

### Change Description

This version provides algorithm optimization for Flink's replaceAll function in C language, and optimizes the Hyperscan short-byte rule matching algorithm.

#### New Features

|Feature|Description|
|--|--|
|KHSEL|Optimized Flink's replaceAll function in C language, improving the performance by two times compared to the replaceAll function implemented in Java. Optimized the Hyperscan short-byte rule matching algorithm based on the new Kunpeng 920 processor model, achieving 20% higher performance.|

#### Modified Features

None

#### Removed Features

None

### Resolved Issues

None

### Known Issues

None

## V2.4.0

### Change Description

This version adds algorithm optimization based on the open-source Hyperscan.

#### New Features

|Feature|Description|
|--|--|
|KHSEL|Added algorithm optimization based on the open-source Hyperscan.|

#### Modified Features

None

#### Removed Features

None

### Resolved Issues

None

### Known Issues

None

## Related Documentation

### Documentation

|Document|Description|Delivery Method|
|--|--|--|
|Release Notes|Provides the version release information about Ultrascan.|Open-source repository|
|Quick Start|Provides a quick-start tutorial to help users quickly understand and use Ultrascan.|Open-source repository|
|Installation Guide|Provides guidance on how to install and deploy Ultrascan.|Open-source repository|
|User Guide|Provides guidance on how to use Ultrascan.|Open-source repository|
|Developer Guide|Provides guidance on how to develop Ultrascan.|Open-source repository|
|API Reference|Describes newly added public APIs of Ultrascan.|Open-source repository|

### Obtaining Documentation

Visit the [open-source repository](https://gitcode.com/boostkit/Ultrascan/tree/master) to view or download required documents.
