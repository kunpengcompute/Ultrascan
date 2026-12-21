# Installation Guide

<!-- md-trans-meta sourceCommit=bce3c2d4de9f6dc6a52357475bf90ac773a74e24 translatedAt=2026-11-30T07:26:34.234Z pushedAt=2026-12-01T08:53:36.939Z nl=2 -->

This document is the Ultrascan installation guide. It provides complete guidance for image deployment, environment configuration, and source code compilation based on the new Kunpeng 920 processor model and the openEuler OS, and is intended for Kunpeng computing platform users.

## Overview

This document describes how to install and compile Ultrascan based on new Kunpeng 920 processor models and openEuler.

Ultrascan is a high-performance regular expression matching library. It is developed based on Perl Compatible Regular Expressions (PCRE) and is open-source under the Berkeley Software Distribution (BSD) license. It follows the regular expression syntax of the libpcre library but has its own C-language interfaces. Based on the official Ultrascan release and Kunpeng microarchitecture, the implementation mechanism of core interfaces is redesigned, the development and performance optimization are performed, and the software package suitable for the Kunpeng computing platform is released. Users of the Kunpeng computing platform can download this software package based on their business requirements to improve the stability and performance of services on the Kunpeng platform.

The following functions are added to the Ultrascan version dedicated to the Kunpeng computing platform:

- The Kunpeng computing platform branch fully compatible with Armv8-A is added. In addition, its use on the x86 platform is not affected.
- NEON instructions, inline assembly, data alignment, instruction alignment, memory data prefetch, static branch prediction, code restructuring, and other techniques are used to improve the performance on the Kunpeng computing platform.
- The Kunpeng Hyperscan Enhanced Library (KHSEL) is released. It includes a hybrid model with a short-rule bypass and a false-positive blocking model.
  - KHSEL optimizes the large-scale rule set matching algorithm FDR and the small-scale fast matching algorithm Shufti, enhances
    the scan performance of Ultrascan for datasets such as snort_literal and snort_pcre, and is optimized for long-rule verification scenarios.
  - The hybrid model with a short-rule bypass significantly improves the matching performance for rule sets containing short rules.
  - The false-positive blocking model greatly improves the matching performance for rule sets containing bad string fragments.
    Bad strings refer to a small number of rules with special fragments, causing excessive false positives in multi-pattern matching. This triggers a large number of interpreter calls and inefficient long-rule verification, but yields zero true matches. These unnecessary interpreter calls become computing hotspots, undermining the pre-filtering capability of multi-pattern matching.
- The universal bytecode function is added. Users can use the hsdump tool to compile rule sets into universal bytecode that can run on both x86 and Kunpeng computing platforms.
- The Hao multi-pattern matching algorithm is added, which supports the DOT path based on SVE and the BEXT path based on SVE2 BitPerm, and can retain the FDR fallback in universal bytecode.
- Feedback-driven optimization for regular expression matching is added. On the AArch64 platform, feedback is collected based on the real scanning data, and the rule database is recompiled using the feedback.

For more information about Ultrascan, visit the [Ultrascan code repository](https://gitcode.com/boostkit/Ultrascan).

## Environment Requirements

### Verified Environments

Ultrascan can function properly on new Kunpeng 920 processor models running openEuler 22.03 LTS SP4/openEuler 24.03 LTS SP3. If you encounter any problem with Ultrascan, confirm that your environment is a verified environment.

### Software Requirements

Before installing and compiling software, obtain the software packages by referring to the links provided in this section.

[**Table 1**](#software-requirements-table) describes the software requirements.

**Table 1** Software requirements<a id="software-requirements-table"></a>

|Software Name|Version|Description|How to Obtain|
|--|--|--|--|
|Git|Provided by the system software repository|Mandatory for obtaining the Ultrascan source code.|Install it using Yum.|
|GCC|10.3 or later|Mandatory.|-|
|CMake|2.8.11 or later|Mandatory.|-|
|Ragel|6.9 or later|Mandatory. The compilation depends on Ragel.|[Ragel 6.10 source code package](http://www.colm.net/files/ragel/ragel-6.10.tar.gz)|
|Boost|1.57 or later|Mandatory. The compilation depends on the Boost header files.|[Boost 1.87.0 source code package](https://archives.boost.io/release/1.87.0/source/boost_1_87_0.tar.gz)|
|PCRE|8.41 or later|Optional. The compilation of the Ultrascan verification tool hscollider depends on PCRE 8.41 or above.|[PCRE 8.43 source code package](https://sourceforge.net/projects/pcre/files/pcre/8.43/pcre-8.43.tar.gz)|
|SQLite|SQLite 3|Optional. The compilation of the Ultrascan test tools hsbench and hspgo depends on SQLite 3.|Install it using Yum.|
|Ultrascan|master|Mandatory. Software to be compiled.|[Ultrascan source code master branch](https://gitcode.com/boostkit/Ultrascan/tree/master)|

## Image-based Deployment

Ultrascan provides a pre-built container image based on openEuler 22.03 LTS SP4 (AArch64). The image already contains all the compilation and test dependencies required by Ultrascan. You can use the image to quickly set up a compilation environment without manually installing dependent software. There are two methods to obtain the image.

- Method 1: Pull the pre-built image from the Huawei Cloud image repository (recommended).
- Method 2: Build an image from the Dockerfile.

### Method 1: Pulling the Pre-built Image

1. Pull the image.

    ```bash
    docker pull swr.cn-north-4.myhuaweicloud.com/cloud_boostkit/openeuler22.03_lts_sp4:Ultrascan_26.3.0.01
    ```

2. Create and start a container. `/opt/Ultrascan` is the Ultrascan source code directory on the host. Replace it with the actual path.

    ```bash
    docker run -itd --name ultrascan_container -v /opt/Ultrascan:/workspace swr.cn-north-4.myhuaweicloud.com/cloud_boostkit/openeuler22.03_lts_sp4:Ultrascan_26.3.0.01
    ```

3. Access the container.

    ```bash
    docker exec -it ultrascan_container bash
    ```

### Method 2: Building an Image from the Dockerfile

The image can be quickly built via a Dockerfile. The [Dockerfile](../../.gitcode/dockerfiles/Dockerfile) is located in the `.gitcode/dockerfiles` directory of the code repository. You can modify the path parameters in the Dockerfile according to actual requirements.

1. Pull the Ultrascan source code.

    ```bash
    git clone https://gitcode.com/boostkit/Ultrascan.git
    ```

2. Go to the source code directory and build the image.

    ```bash
    cd Ultrascan
    docker build -f .gitcode/dockerfiles/Dockerfile -t your_image_name:your_image_tag .
    ```

3. Create and access the container.

    ```bash
    docker run -itd --name ultrascan_container -v /opt/Ultrascan:/workspace your_image_name:your_image_tag
    docker exec -it ultrascan_container bash
    ```

>![NOTE](public_sys-resources/icon-note.gif) **NOTE:**
>
>- Compilation dependencies such as GCC, CMake, Ragel 6.10, Boost 1.87.0, and SQLite 3, as well as the PCRE 8.45 source code, have been pre-installed in the image.
>- The working directory of the container is `/workspace`. When the container starts, the entrypoint script automatically copies the PCRE source code to the `/workspace/pcre` directory. This is equivalent to the "Add the PCRE dependency library" step in [Compiling Ultrascan](#compiling-ultrascan).
>- The CMake version in the container is 3.0 or later. Therefore, you do not need to comment out line 77 in the `pcre/CMakeLists.txt` file as described in [Compiling Ultrascan](#compiling-ultrascan).
>- After entering the container, compile Ultrascan in the `/workspace` directory by referring to [Compiling Ultrascan](#compiling-ultrascan).

## Configuring the Compilation Environment

### Obtaining Project Code

1. Install Git. If Git is already installed, skip this step.

    ```bash
    yum install -y git
    ```

2. Clone the Ultrascan source code from the GitCode repository to `/opt/Ultrascan`.

    ```bash
    cd /opt
    git clone https://gitcode.com/boostkit/Ultrascan.git /opt/Ultrascan
    ```

    >![NOTE](public_sys-resources/icon-note.gif) **NOTE:**
    >Before cloning, ensure that the file system where `/opt` is located has at least 2 GB of available space, and that the target path
    >`/opt/Ultrascan` does not exist or is empty. If a complete Ultrascan
    >Git repository already exists in this path, do not clone it again. In this case, you can skip this step directly.

### Configuring the Working Directory

This document places the Ultrascan source code and related files under `/opt/Ultrascan`. The directory layout is as follows:

```text
/opt/Ultrascan/
├── build/           # Default static library build directory
├── build-debug/     # Debug build directory
├── build-shared/    # Dynamic library build directory
├── build-feedback/  # Feedback-driven optimization build directory
└── deps/            # Third-party dependencies
```

Create the default build directory and dependency directory upon the first use.

```bash
mkdir -p /opt/Ultrascan/build \
         /opt/Ultrascan/deps
```

The `/opt` directory usually requires administrator permissions for creation. Ensure that the user who performs download, compilation, and testing has read and write permissions on the above directories.

Before compilation, run the following command to confirm that the file system where `/opt/Ultrascan` is located has sufficient available space:

```bash
df -h /opt/Ultrascan
```

Reserve at least 2 GB of available space when obtaining the source code. Third-party dependencies and multiple build configurations also occupy space. Reserve several GB of space according to actual requirements. If the space is insufficient, configure a file system with sufficient capacity for `/opt/Ultrascan` before proceeding to the subsequent steps.

### (Optional) Configuring the Local Repository

>![NOTE](public_sys-resources/icon-note.gif) **NOTE:** For an offline environment, configure the local repository. For an online environment, skip this step.

Configure a Yum repository properly for subsequent installation of the required software and dependencies.

1. Mount the system image. This document uses openEuler as an example.

    ```bash
    mount YOUR_OS.iso /mnt -o loop
    ```

    >![NOTE](public_sys-resources/icon-note.gif) **NOTE:**
    >`YOUR_OS.iso` indicates the image file of the OS in the current environment.

2. Configure a local Yum repository.
    1. Create and open the `/etc/yum.repos.d/openEuler.repo` file.

        ```bash
        vim /etc/yum.repos.d/openEuler.repo
        ```

        >![NOTE](public_sys-resources/icon-note.gif) **NOTE:**
        >The `openEuler.repo` file needs to be manually created. You are advised to back up original `.repo` files.

    2. Press `i` to enter the insert mode and add the following content to the `openEuler.repo` file:

        ```bash
        [openEuler]
        name=openEuler
        baseurl=file:///mnt
        enabled=1
        gpgcheck=0
        ```

    3. Press `Esc`, type `:wq!`, and press `Enter` to save the file and exit.

3. Make the Yum repository configuration take effect.

    ```bash
    yum clean all
    yum makecache
    ```

### Installing Ragel

Ultrascan compilation depends on Ragel. In this document, Ragel 6.10 is used in the compilation environment.

1. Obtain the Ragel 6.10 source package.

    ```bash
    wget -P /opt/Ultrascan/deps \
        http://www.colm.net/files/ragel/ragel-6.10.tar.gz
    ```

    >![NOTE](public_sys-resources/icon-note.gif) **NOTE:**
    >If the server cannot connect to the Internet, you can download the software package to the local PC and then upload it to the server. For details about the software package download address, see [Software Requirements](#software-requirements).

2. Decompress the source package.

    ```bash
    tar -C /opt/Ultrascan/deps -xzf \
        /opt/Ultrascan/deps/ragel-6.10.tar.gz
    ```

3. Access the Ragel source code directory.

    ```bash
    cd /opt/Ultrascan/deps/ragel-6.10
    ```

4. Compile and install Ragel.

    ```bash
    ./configure
    make
    make install
    ```

5. Check the Ragel version to verify whether Ragel is successfully installed.

    ```bash
    ragel -v
    ```

    If `Ragel State Machine Compiler version 6.10 March 2017` is displayed, the installation is successful.

### Configuring Boost

Ultrascan compilation requires Boost 1.57 or later. In this document, Boost 1.87 is used. The following are two methods for configuring Boost. Select one as required.

- Method 1: Download the Boost software package and create a symbolic link. This method does not require Boost installation.
- Method 2: Download the Boost software package and install it on the server. This method does not require symbolic link creation.

The detailed configuration steps are as follows.

#### Method 1: Downloading the Software Package and Creating a Symbolic Link

1. Obtain the Boost 1.87 source package.

    ```bash
    wget -P /opt/Ultrascan/deps \
        https://archives.boost.io/release/1.87.0/source/boost_1_87_0.tar.gz
    ```

2. Decompress the source code.

    ```bash
    tar -C /opt/Ultrascan/deps -zxf \
        /opt/Ultrascan/deps/boost_1_87_0.tar.gz
    ```

3. Create a symbolic link.

    ```bash
    ln -s /opt/Ultrascan/deps/boost_1_87_0/boost \
        /opt/Ultrascan/include/boost
    ```

    >![NOTE](public_sys-resources/icon-note.gif) **NOTE:**
    >The compilation depends on the Boost header files. The above command links the `boost` header file directory in the extracted directory to the Ultrascan source tree.

#### Method 2: Downloading and Installing the Software Package

1. Obtain the software package.

    ```bash
    wget -P /opt/Ultrascan/deps \
        https://archives.boost.io/release/1.87.0/source/boost_1_87_0.tar.gz
    ```

2. Decompress the software package.

    ```bash
    tar -C /opt/Ultrascan/deps -zxf \
        /opt/Ultrascan/deps/boost_1_87_0.tar.gz
    ```

3. Go to the directory generated after the decompression.

    ```bash
    cd /opt/Ultrascan/deps/boost_1_87_0
    ```

4. Run the `bootstrap.sh` script and set related parameters.

    ```bash
    ./bootstrap.sh --with-libraries=all --with-toolset=gcc
    ```

5. Perform compilation.

    ```bash
    ./b2 toolset=gcc
    ```

6. Install Boost.

    This step writes files to the system directory `/usr`, and the next step `ldconfig` updates the system dynamic link library cache. Both require the `root` permission. Run them as the `root` user. If a regular user has obtained `sudo` permission, run `sudo ./b2 install --prefix=/usr` and `sudo ldconfig`, respectively.

    ```bash
    ./b2 install --prefix=/usr
    ```

    If information similar to the following is displayed, the installation is successful.

    ![Boost installation success prompt](figures/en-us_image_0000002518785776.png)

7. Update the dynamic link libraries in the system.

    ```bash
    ldconfig
    ```

### Downloading PCRE

The compilation of the Ultrascan tool hscollider depends on PCRE 8.41 or later. This document uses PCRE 8.43.

1. Obtain the PCRE 8.43 source package.

    ```bash
    wget -O /opt/Ultrascan/deps/pcre-8.43.tar.gz \
        https://sourceforge.net/projects/pcre/files/pcre/8.43/pcre-8.43.tar.gz/download
    ```

    >![NOTE](public_sys-resources/icon-note.gif) **NOTE:**
    >If the server cannot connect to the Internet, download the source package from the link in [Software Requirements](#software-requirements), 
    >and then upload it to `/opt/Ultrascan/deps/pcre-8.43.tar.gz`.

2. Decompress the source code.

    ```bash
    tar -C /opt/Ultrascan/deps -zxf \
        /opt/Ultrascan/deps/pcre-8.43.tar.gz
    ```

### Installing SQLite

The compilation of the Ultrascan tools hsbench and hspgo depends on SQLite 3. Run the `yum` command to install SQLite and the SQLite development suite. After the installation is complete, check the SQLite version.

1. Install SQLite and the SQLite development suite.

    ```bash
    yum install -y sqlite sqlite-devel
    ```

2. After the installation is complete, run the following command to check whether the development suite is properly configured:

    ```bash
    pkg-config --libs sqlite3
    ```

    - If yes, the following information is displayed.

        ```output
        -lsqlite3
        ```

    - If not, perform the following steps:
        1. Open the `/usr/lib64/pkgconfig/sqlite3.pc` file.

            ```bash
            vim /usr/lib64/pkgconfig/sqlite3.pc
            ```

        2. Press `i` to enter the insert mode and add the following content to the `/usr/lib64/pkgconfig/sqlite3.pc` file:

            ```bash
            # Package Information for pkg-config

            prefix=/usr
            exec_prefix=/usr
            libdir=/usr/lib64
            includedir=/usr/include

            Name: SQLite
            Description: SQL database engine
            Version: 3.37.2
            Libs: -L${libdir} -lsqlite3
            Libs.private: -lm -lz
            Cflags: -I${includedir}
            ```

            >![NOTE](public_sys-resources/icon-note.gif) **NOTE:**
            >Replace `libdir` and `includedir` with the actual installation paths.

        3. Press `Esc`, type `:wq!`, and press `Enter` to save the file and exit.

## Compiling Ultrascan

In the Ultrascan source code directory, add the PCRE dependency library, and compile the source code in static library, dynamic library, or debug mode.

1. Confirm that the Ultrascan source code has been placed in `/opt/Ultrascan`.

2. Add the PCRE dependency library.

    The compilation of the hscollider tool source code depends on the PCRE tool.

    1. Go to the PCRE 8.43 download directory, extract and copy the `pcre-8.43` folder to the Ultrascan source code directory, and rename the folder as `pcre`.

        ```bash
        cp -rf /opt/Ultrascan/deps/pcre-8.43 \
            /opt/Ultrascan/pcre
        ```

    2. Open the `pcre/CMakeLists.txt` file.

        ```bash
        vim /opt/Ultrascan/pcre/CMakeLists.txt
        ```

    3. Press `i` to enter the insert mode, and comment out `CMAKE_POLICY(SET CMP0026 OLD)` in the copied `pcre/CMakeLists.txt` file
       as follows:

        ```bash
        CMAKE_MINIMUM_REQUIRED(VERSION 2.8.0)
        #CMAKE_POLICY(SET CMP0026 OLD)
        ```

        The new version of CMake has removed the `OLD` behavior of the `CMP0026` policy, so this command needs to be commented out. This does not affect the PCRE function required by Ultrascan.

    4. Press `Esc`, type `:wq!`, and press `Enter` to save the file and exit.

3. Compile the source code.

    The compilation supports release-mode, debug-mode, dynamic library, and feedback-driven optimization configurations. Select them as needed.
    If multiple build results need to be retained simultaneously, use separate build directories to avoid options in the CMake cache affecting each other.

    - Compile the static libraries in release mode (without adding compilation options).

        ```bash
        mkdir -p /opt/Ultrascan/build
        cd /opt/Ultrascan/build
        cmake ..
        make -j
        ```

        The release-mode configuration does not generate `hsdump`.
        To generate universal bytecode as described in [Quick Start](./quick_start.md), use the debug mode below to complete the build.

    - (Optional) Compile the static libraries in debug mode.

        Run the following commands on the Kunpeng computing platform:

        ```bash
        mkdir -p /opt/Ultrascan/build-debug
        cd /opt/Ultrascan/build-debug
        cmake .. -DCMAKE_BUILD_TYPE=DEBUG
        make -j
        ```

        The debug mode generates `/opt/Ultrascan/build-debug/bin/hsdump`.

        Run the following commands on the x86 platform:

        ```bash
        mkdir -p /opt/Ultrascan/build-debug
        cd /opt/Ultrascan/build-debug
        cmake .. -DCMAKE_BUILD_TYPE=DEBUG \
            -DCMAKE_C_FLAGS="-D__X86_64__" \
            -DCMAKE_CXX_FLAGS="-D__X86_64__"
        make -j
        ```

        After the compilation, the following static libraries and test programs of Ultrascan are generated by default:

        ![Static libraries and test programs generated after completion](figures/en-us_image_0000002550305603.png)

        Generated test programs:

        ![Test programs generated after compilation](figures/1.png)

        If the debug mode is enabled, the following test programs are generated:

        ![Test programs generated in debug mode](figures/6.png)

        Generated static libraries:

        ![Echo of the static library files generated after Ultrascan compilation, showing the library file name and size information](figures/2.png)

    - Compile dynamic libraries.

        ```bash
        mkdir -p /opt/Ultrascan/build-shared
        cd /opt/Ultrascan/build-shared
        cmake .. -DBUILD_SHARED_LIBS=ON
        make -j
        ```

        Generated dynamic libraries:

        ![Generated dynamic libraries](figures/3.png)

    - (Optional) Use the compilation option for feedback-driven optimization for regular expression matching. This technology currently supports only AArch64 and is disabled by default.

        ```bash
        mkdir -p /opt/Ultrascan/build-feedback
        cd /opt/Ultrascan/build-feedback
        cmake .. -DHS_ENABLE_FP_FEEDBACK=ON
        make -j
        ```

        This option can be used together with existing options such as `CMAKE_BUILD_TYPE` and `BUILD_SHARED_LIBS`. Note the following when using it:

        - Setting `HS_ENABLE_FP_FEEDBACK=ON` on non-AArch64 platforms such as x86 causes an error during the CMake configuration phase.
        - When this option is not set, the libraries still export feedback-related public symbols, but function calls return `HS_ARCH_ERROR`.
        - `hspgo` depends on SQLite 3. When SQLite is installed and the feedback capability is enabled,
          `/opt/Ultrascan/build-feedback/bin/hspgo` is generated. When SQLite is missing, the libraries can still be built,
          but this tool is not generated.
        - When applications integrate this technology via APIs, refer to [Feedback-driven Optimization APIs for Regular Expression Matching](./api_reference.md#feedback-driven-optimization-apis-for-regular-expression-matching).

    - AArch64 common code and Hao kernel build.

        When the CMake target processor is `aarch64` or `AARCH64`, the common code is fixed to use
        `-march=armv8-a+crc`, which requires the deployment machine to support Armv8-A and the CRC32 extension.
        The default value of `HS_ARM_MARCH` is `PORTABLE`. The `AUTO`, `native`, or explicit architecture values in the old cache can still be read, but they no longer change the common code baseline, and CMake outputs a prompt.

        Usage example:

        ```bash
        mkdir -p /opt/Ultrascan/build-portable
        cd /opt/Ultrascan/build-portable
        cmake .. -DHS_ARM_MARCH=PORTABLE
        make -j
        ```

        The optional Hao kernels are detected and compiled separately according to the compiler capability. The build host is not required to have the corresponding CPU extensions, and the `-march` of the entire project does not need to be raised to the SVE/SVE2 baseline.

        | Kernel | Toolchain Requirement | Runtime Condition |
        | --- | --- | --- |
        | DOT | Can compile SVE intrinsics | The CPU/OS supports SVE, and the current vector length is at least 256 bits. |
        | BEXT | Can compile SVE2 BitPerm intrinsics; the SVE kernel can be built | The CPU/OS supports SVE, SVE2, and SVE2 BitPerm, and the current vector length is at least 256 bits. |

        - `HS_BUILD_HAVE_SVE` and `HS_BUILD_HAVE_SVEBITPERM` are toolchain detection results,
          and do not indicate that the runtime machine necessarily has the corresponding capabilities. At runtime, the CPU/OS capability and vector length are checked.
        - When the optional kernel is not built or the runtime conditions are insufficient, other available paths are used. The
          Hao multi-variant layout of universal bytecode retains the FDR fallback. Its variant generation is also limited by the host capability during database compilation.
          For details, see [User Guide](./user_guide.md#hao-in-universal-bytecode).
        - Hao is disabled by default. When using it, set the Grey parameter `allowHao:1` before compiling the database.
          This algorithm does not depend on the `HS_ENABLE_FP_FEEDBACK` option.
        - During cross-compilation, the toolchain file should set `CMAKE_SYSTEM_PROCESSOR` to `aarch64`.
        - The `AARCH64 single-ISA build mode/flags` in the configuration phase shows the common code baseline.
          `ARM toolchain can/cannot compile SVE code paths` and
          `ARM toolchain can/cannot compile SVE2 BitPerm code paths` show the optional kernel build capability. The `sve=FALSE` in the common code does not indicate that the optional Hao kernel cannot be built.

## Change History

| Version | Date | Description |
| --- | --- | --- |
| 01 | 2026-12-30 | This is the first official release. |
