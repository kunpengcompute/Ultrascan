# 安装指南

本文档是Ultrascan安装指南，提供基于鲲鹏920新型号处理器和openEuler操作系统的镜像部署、环境配置与源码编译完整指导，适用于使用鲲鹏计算平台的用户。

## 简介

本文基于鲲鹏920新型号处理器和openEuler操作系统，提供Ultrascan的安装和编译指导。

Ultrascan是一款高性能的正则表达式匹配库，它是以PCRE（Perl Compatible Regular Expressions，Perl兼容正则表达式）为原型开发，并以BSD（Berkeley Software Distribution，伯克利软件发行版）许可证开源，
遵循libpcre库通用的正则表达式语法，拥有独立的C语言接口。在Ultrascan正式发布版本的基础上，参考鲲鹏微架构特征，重新设计核心接口的实现机制，并完成了开发和性能优化，推出适合鲲鹏计算平台的软件包。使用鲲鹏计算平台的用户可以根据自己业务需求下载本软件包，提升业务在鲲鹏平台上的稳定性和性能。

Ultrascan鲲鹏计算平台软件版本主要增加了以下功能：

- 增加鲲鹏计算平台分支，且完全兼容Armv8-A，同时确保x86平台使用不受影响。
- 通过使用NEON指令、内联汇编、数据对齐、指令对齐、内存数据预取、静态分支预测、代码结构优化等方法，实现在鲲鹏计算平台的性能提升。
- 发布KHSEL（Kunpeng Hyperscan Enhanced Library，鲲鹏Hyperscan增强库）软件增强包，包括短规则旁路混合模型和假阳性阻断模型。
  - KHSEL优化了大规模规则集匹配算法FDR，小规模快速匹配算法Shufti，增强了
    Ultrascan处理snort_literals、snort_pcres等数据集的scan性能，并且针对长规则校验的场景进行了优化。
  - 提供短规则旁路混合模型，用于减少含短规则场景中的冗余匹配操作，实际收益取决于规则集和语料。
  - 提供假阳性阻断模型，用于减少频繁假阳性引发的无效解释器调用。
    其中的“坏字符串”指少量含特殊片段的规则，其导致多模匹配算法报告的假阳性过多，触发大量的解释器调用和低效的长规则校验，而最终无一真实匹配。大量无谓的解释器调用成为热点，多模匹配失去了应有的预过滤能力。
- 增加通用字节码功能，用户可以通过hsdump工具将规则集编译为通用字节码，该字节码支持在x86和鲲鹏计算平台运行。
- 增加Hao多模匹配算法，支持基于SVE的DOT路径和基于SVE2 BitPerm的BEXT路径，并可在通用字节码中保留FDR回退。
- 增加正则匹配反馈优化技术，在AArch64平台根据真实扫描语料采集反馈，并使用反馈重新编译规则数据库。

更多关于Ultrascan的信息，请参见[Ultrascan代码仓](https://gitcode.com/boostkit/Ultrascan)。

## 环境要求

### 已验证环境

本版本的安装与编译配套环境如下，具体请参见《[版本说明书](./release_notes.md#与操作系统编译器和cpu配套说明)》。

| 操作系统 | CPU类型 | 编译器 |
| --- | --- | --- |
| openEuler 22.03 LTS SP4 | 鲲鹏920新型号处理器 | GCC 10.3.1 |
| openEuler 24.03 LTS SP3 | 鲲鹏920新型号处理器 | GCC 12.3.1 |

内存和磁盘需求随规则集规模、语料、线程数和构建配置变化。源码空间与额外构建空间的准备方法见“配置工作目录”，本文不设与业务规模无关的统一内存下限。若您在使用过程中遇到问题，请先检查使用的环境是否在已验证的环境范围内。

### 软件要求

安装编译前，请参见本章节提供的相关链接获取对应的软件包。

软件要求如[**表 1** 软件要求](#软件要求)所示。

**表 1** 软件要求

|软件名称|版本|说明|获取方式|
|--|--|--|--|
|Git|系统软件源提供的版本|必选：获取Ultrascan源码。|使用Yum工具安装。|
|基础工具|系统软件源提供的版本|必选：make用于构建，wget、tar用于下载和解压，pkg-config用于查询依赖；解压快速入门的ZIP样例还需unzip。|使用Yum工具安装make、wget、tar、pkgconfig、unzip。|
|GCC|10.3及以上|必选。|-|
|CMake|2.8.11及以上|必选。|-|
|Ragel|6.9及以上|必选：编译依赖Ragel。|[Ragel 6.10源码包](http://www.colm.net/files/ragel/ragel-6.10.tar.gz)|
|Boost|1.57及以上|必选：编译依赖Boost头文件。|[Boost 1.87.0源码包](https://archives.boost.io/release/1.87.0/source/boost_1_87_0.tar.gz)|
|PCRE|8.41及以上|可选：构建正确性验证工具hscollider或Chimera时需要。|[PCRE 8.43源码包](https://sourceforge.net/projects/pcre/files/pcre/8.43/pcre-8.43.tar.gz)|
|SQLite|SQLite 3|可选：Ultrascan tools测试工具hsbench和hspgo编译依赖SQLite 3。|使用Yum工具安装。|
|Ultrascan|master|必选：待编译软件。|[Ultrascan源码master分支](https://gitcode.com/boostkit/Ultrascan/tree/master)|

## 镜像方式部署

Ultrascan提供基于openEuler 22.03 LTS SP4（AArch64）的预构建容器镜像，镜像内已包含Ultrascan所需的全部编译和测试依赖，用户可以使用镜像快速搭建编译环境，无需手动安装依赖软件。获取镜像有以下两种方式：

宿主机须已安装可用的Docker环境，能够运行AArch64镜像，并可访问镜像仓库。先执行以下命令，确认Docker客户端能够连接服务端；如当前用户无权限访问Docker服务，应先由管理员配置使用权限。

```bash
docker version
```

- 方式一：从华为云镜像仓库拉取预构建镜像（推荐）。
- 方式二：从Dockerfile构建镜像。

### 方式一：拉取预构建镜像

1. 拉取镜像。

    ```bash
    docker pull swr.cn-north-4.myhuaweicloud.com/cloud_boostkit/openeuler22.03_lts_sp4:Ultrascan_26.3.0.01
    ```

2. 创建并启动容器。其中“/opt/Ultrascan”为宿主机上Ultrascan源码目录，请根据实际路径替换。

    ```bash
    docker run -itd --name ultrascan_container -v /opt/Ultrascan:/workspace swr.cn-north-4.myhuaweicloud.com/cloud_boostkit/openeuler22.03_lts_sp4:Ultrascan_26.3.0.01
    ```

3. 进入容器。

    ```bash
    docker exec -it ultrascan_container bash
    ```

### 方式二：从Dockerfile构建镜像

通过Dockerfile可快速构建镜像。[Dockerfile](../../.gitcode/dockerfiles/Dockerfile)位于代码仓“.gitcode/dockerfiles”目录，用户可根据实际需求修改Dockerfile中的路径参数。

1. 拉取Ultrascan源码。

    ```bash
    git clone https://gitcode.com/boostkit/Ultrascan.git
    ```

2. 进入源码目录，构建镜像。

    ```bash
    cd Ultrascan
    docker build -f .gitcode/dockerfiles/Dockerfile -t your_image_name:your_image_tag .
    ```

3. 创建并进入容器。

    ```bash
    docker run -itd --name ultrascan_container -v /opt/Ultrascan:/workspace your_image_name:your_image_tag
    docker exec -it ultrascan_container bash
    ```

>![说明](public_sys-resources/icon-note.gif) **说明：**
>
>- 镜像内已预装GCC、CMake、Ragel 6.10、Boost 1.87.0、SQLite 3等编译依赖，并预置PCRE 8.45源码。
>- 容器工作目录为“/workspace”，容器启动时入口脚本会自动将PCRE源码拷贝到“/workspace/pcre”目录，相当于完成[编译Ultrascan](#编译ultrascan)章节中“添加PCRE依赖库”的步骤。
>- 容器内CMake版本为3.0及以上，无需执行[编译Ultrascan](#编译ultrascan)章节中注释“pcre/CMakeLists.txt”文件第77行的操作。
>- 进入容器后，请参考[编译Ultrascan](#编译ultrascan)章节，在“/workspace”目录下完成Ultrascan的编译。

## 配置编译环境

### 获取项目代码

本节的系统软件包安装需要root或sudo权限；下载、编译及测试可使用对工作目录具有读写权限的普通用户。

1. 安装Git和基础工具。系统已安装的工具可跳过。

    ```bash
    yum install -y git make wget tar pkgconfig unzip
    ```

2. 从GitCode代码仓克隆Ultrascan源码到`/opt/Ultrascan`。

    ```bash
    cd /opt
    git clone https://gitcode.com/boostkit/Ultrascan.git /opt/Ultrascan
    ```

    >![说明](public_sys-resources/icon-note.gif) **说明：**
    >执行克隆前，请确保`/opt`所在文件系统至少具有2GB可用空间，并且目标路径
    >`/opt/Ultrascan`不存在或为空。如果该路径中已经存在完整的Ultrascan
    >Git仓库，请不要重复克隆，可直接跳过本步骤。

### 配置工作目录

本文统一将Ultrascan源码及相关文件放置在`/opt/Ultrascan`下，目录布局如下：

```text
/opt/Ultrascan/
├── build/           # 默认静态库构建目录
├── build-debug/     # Debug构建目录
├── build-shared/    # 动态库构建目录
├── build-feedback/  # 反馈优化构建目录
└── deps/            # 第三方依赖
```

首次使用时创建默认构建目录和依赖目录：

```bash
mkdir -p /opt/Ultrascan/build \
         /opt/Ultrascan/deps
```

`/opt`目录通常需要管理员权限创建。请确保执行下载、编译和测试的用户对上述目录具有读写权限。

执行编译前，使用以下命令确认`/opt/Ultrascan`所在文件系统具有足够的可用空间：

```bash
df -h /opt/Ultrascan
```

获取源码时至少预留2GB可用空间，第三方依赖及多个构建配置还会占用额外空间，请按实际需求预留数GB容量。若空间不足，请先为`/opt/Ultrascan`配置容量足够的文件系统，再继续后续步骤。

### （可选）配置本地源

>![说明](public_sys-resources/icon-note.gif) **说明：** 离线环境配置本地源，在线环境可以跳过这一步。

正确配置Yum源，以便于后续能够正常安装所需依赖包和软件。

挂载系统镜像、编辑`/etc/yum.repos.d`下的配置以及更新软件源缓存需要root或sudo权限。以下命令以root账户执行为例。

1. 挂载系统镜像，本文以openEuler为例。

    ```bash
    mount YOUR_OS.iso /mnt -o loop
    ```

    >![说明](public_sys-resources/icon-note.gif) **说明：**
    >**YOUR\_OS.iso**表示读者当前环境操作系统的镜像文件。

2. 配置Yum本地源。
    1. 创建并打开`/etc/yum.repos.d/openEuler.repo`文件。

        ```bash
        vim /etc/yum.repos.d/openEuler.repo
        ```

        >![说明](public_sys-resources/icon-note.gif) **说明：**
        >openEuler.repo文件需要自行创建，建议备份原有repo文件。

    2. 按`i`键进入编辑模式，在openEuler.repo文件中添加如下内容：

        ```ini
        [openEuler]
        name=openEuler
        baseurl=file:///mnt
        enabled=1
        gpgcheck=0
        ```

    3. 按`Esc`键，输入`:wq!`并按`Enter`键保存并退出编辑。

3. 使Yum源配置生效。

    ```bash
    yum clean all
    yum makecache
    ```

### 安装Ragel

Ragel是状态机代码生成工具，Ultrascan构建时使用它生成解析器代码。本文中编译环境采用Ragel 6.10版本。

1. 获取Ragel 6.10源码包。

    ```bash
    wget -P /opt/Ultrascan/deps \
        http://www.colm.net/files/ragel/ragel-6.10.tar.gz
    ```

    >![说明](public_sys-resources/icon-note.gif) **说明：**
    >对于服务器无法连接外网的情况，可以将软件包下载到本地再上传到服务器。软件包下载地址请参见[软件要求](#软件要求)。

2. 解压源码包。

    ```bash
    tar -C /opt/Ultrascan/deps -xzf \
        /opt/Ultrascan/deps/ragel-6.10.tar.gz
    ```

3. 进入Ragel源码目录。

    ```bash
    cd /opt/Ultrascan/deps/ragel-6.10
    ```

4. 编译并安装Ragel。

    默认安装位置为系统目录，`make install`需使用root或sudo权限执行。

    ```bash
    ./configure
    make
    make install
    ```

5. 通过检查Ragel版本验证Ragel是否安装成功。

    ```bash
    ragel -v
    ```

    显示“Ragel State Machine Compiler version 6.10 March 2017”则安装成功。

### 配置Boost

编译Ultrascan依赖于1.57及以上版本的Boost，本文编译环境采用的是Boost 1.87版本。编译所需的是Boost头文件，不要求编译全部Boost库。提供以下两种配置方法：

- 第一种：下载软件包并建立软链接（推荐用于单项目或无系统安装权限的环境）。创建Boost头文件软链接即可，不需要编译或安装Boost库。
- 第二种：下载软件包并安装（适用于需要系统级共享Boost的环境）。将Boost软件包安装到服务器中，该方法需要系统目录写权限，不需要建立软链接。

以下是两种配置方法的具体步骤：

#### 方法一：下载软件包并建立软链接

1. 获取Boost 1.87源码包。

    ```bash
    wget -P /opt/Ultrascan/deps \
        https://archives.boost.io/release/1.87.0/source/boost_1_87_0.tar.gz
    ```

2. 解压源码。

    ```bash
    tar -C /opt/Ultrascan/deps -zxf \
        /opt/Ultrascan/deps/boost_1_87_0.tar.gz
    ```

3. 建立软链接。

    ```bash
    ln -s /opt/Ultrascan/deps/boost_1_87_0/boost \
        /opt/Ultrascan/include/boost
    ```

    >![说明](public_sys-resources/icon-note.gif) **说明：**
    >编译依赖Boost头文件。以上命令将解压目录中的`boost`头文件目录链接到Ultrascan源码树。

#### 方法二：下载软件包并安装

1. 获取软件包。

    ```bash
    wget -P /opt/Ultrascan/deps \
        https://archives.boost.io/release/1.87.0/source/boost_1_87_0.tar.gz
    ```

2. 解压软件包。

    ```bash
    tar -C /opt/Ultrascan/deps -zxf \
        /opt/Ultrascan/deps/boost_1_87_0.tar.gz
    ```

3. 进入解压缩后的目录。

    ```bash
    cd /opt/Ultrascan/deps/boost_1_87_0
    ```

4. 运行bootstrap.sh脚本并设置相关参数。

    ```bash
    ./bootstrap.sh --with-libraries=all --with-toolset=gcc
    ```

5. 执行编译。

    ```bash
    ./b2 toolset=gcc
    ```

6. 安装Boost。

    本步骤向系统目录`/usr`写入文件，下一步的`ldconfig`更新系统动态链接库缓存，均需要root权限。请使用root账户执行；普通用户如已获sudo权限，可分别执行`sudo ./b2 install --prefix=/usr`和`sudo ldconfig`。

    ```bash
    ./b2 install --prefix=/usr
    ```

    安装完成后，有类似如下提示则表示安装成功。

    ![安装Boost成功提示](figures/zh-cn_image_0000002518785776.png)

7. 更新系统的动态链接库。

    ```bash
    ldconfig
    ```

### （可选）下载PCRE

构建正确性验证工具hscollider或Chimera时，需要PCRE 8.41及以上版本，本文采用PCRE 8.43版本。不需要这些组件时可跳过本节。使用本文镜像时，PCRE源码已预置，不必重复下载。

1. 获取PCRE 8.43源码包。

    ```bash
    wget -O /opt/Ultrascan/deps/pcre-8.43.tar.gz \
        https://sourceforge.net/projects/pcre/files/pcre/8.43/pcre-8.43.tar.gz/download
    ```

    >![说明](public_sys-resources/icon-note.gif) **说明：**
    >对于服务器无法连接外网的情况，可以通过[软件要求](#软件要求)中的链接下载源码包，
    >再将其上传到`/opt/Ultrascan/deps/pcre-8.43.tar.gz`。

2. 解压源码。

    ```bash
    tar -C /opt/Ultrascan/deps -zxf \
        /opt/Ultrascan/deps/pcre-8.43.tar.gz
    ```

### 安装SQLite

Ultrascan tools工具hsbench和hspgo编译依赖SQLite 3，使用Yum命令安装SQLite
及SQLite开发套件，安装完成后进行版本验证。

1. 安装SQLite及开发套件。

    ```bash
    yum install -y sqlite sqlite-devel
    ```

2. 安装完成后使用以下命令验证开发套件是否配置成功。

    ```bash
    pkg-config --libs sqlite3
    ```

    - 如果执行成功，则回显内容如下所示。

        ```output
        -lsqlite3
        ```

    - 如果执行失败，则需要按以下步骤操作。
        1. 打开`/usr/lib64/pkgconfig/sqlite3.pc`文件。

            ```bash
            vim /usr/lib64/pkgconfig/sqlite3.pc
            ```

        2. 按`i`键进入编辑模式，在`/usr/lib64/pkgconfig/sqlite3.pc`文件中添加如下内容。

            ```pkgconfig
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

            >![说明](public_sys-resources/icon-note.gif) **说明：**
            >其中libdir、includedir等以实际安装路径进行设置。

        3. 按`Esc`键，输入`:wq!`并按`Enter`键保存并退出编辑。

## 编译Ultrascan

确认源码位于`/opt/Ultrascan`后，根据需要准备可选的PCRE依赖，再选择构建配置。
编译支持Release、Debug、动态库和反馈优化等配置。以下方式按需选择；
需要同时保留多种构建结果时，使用各自独立的构建目录，避免CMake缓存中的选项相互影响。

### （可选）添加PCRE依赖库

需要构建hscollider或Chimera时执行本节；否则可跳过。使用本文镜像时，入口脚本已将PCRE源码复制到`/workspace/pcre`，不必重复复制。

1. 将解压后的pcre-8.43文件夹复制到Ultrascan源码目录并重命名为pcre。

    ```bash
    cp -rf /opt/Ultrascan/deps/pcre-8.43 \
        /opt/Ultrascan/pcre
    ```

2. 打开`pcre/CMakeLists.txt`文件。

    ```bash
    vim /opt/Ultrascan/pcre/CMakeLists.txt
    ```

3. 按`i`键进入编辑模式，在复制后的`pcre/CMakeLists.txt`文件中找到
   `CMAKE_POLICY(SET CMP0026 OLD)`并将其注释掉，如下所示。

    ```cmake
    CMAKE_MINIMUM_REQUIRED(VERSION 2.8.0)
    #CMAKE_POLICY(SET CMP0026 OLD)
    ```

    新版本CMake已移除`CMP0026`策略的`OLD`行为，因此需要将该命令注释掉；它不影响Ultrascan所需的PCRE功能。

4. 按`Esc`键，输入`:wq!`并按`Enter`键保存并退出编辑。

### 默认Release静态库

```bash
mkdir -p /opt/Ultrascan/build
cd /opt/Ultrascan/build
cmake ..
make -j
```

默认Release配置不生成`hsdump`。如需按照《[快速入门](./quick_start.md)》
生成通用字节码，请使用下面的Debug模式完成构建。

### （可选）Debug模式

在鲲鹏计算平台执行：

```bash
mkdir -p /opt/Ultrascan/build-debug
cd /opt/Ultrascan/build-debug
cmake .. -DCMAKE_BUILD_TYPE=DEBUG
make -j
```

Debug模式会生成`/opt/Ultrascan/build-debug/bin/hsdump`。

在x86平台执行：

本项目的CPU能力检测代码使用`__X86_64__`条件宏选择x86分支，因此下面的Debug命令显式添加该宏；它与编译器预定义的`__x86_64__`名称不同。

```bash
mkdir -p /opt/Ultrascan/build-debug
cd /opt/Ultrascan/build-debug
cmake .. -DCMAKE_BUILD_TYPE=DEBUG \
    -DCMAKE_C_FLAGS="-D__X86_64__" \
    -DCMAKE_CXX_FLAGS="-D__X86_64__"
make -j
```

编译完成后，默认生成Ultrascan的静态库和测试程序：

![编译完成生成的静态库和测试程序](figures/zh-cn_image_0000002550305603.png)

编译完成生成的测试程序：

![编译生成的测试程序](figures/1.png)

如果开启Debug模式，则产生的测试程序如下：

![Debug模式生成的测试程序](figures/6.png)

生成的静态库：

![Ultrascan编译后生成的静态库文件回显，可见库文件名与大小信息](figures/2.png)

### 动态库

```bash
mkdir -p /opt/Ultrascan/build-shared
cd /opt/Ultrascan/build-shared
cmake .. -DBUILD_SHARED_LIBS=ON
make -j
```

生成的动态库：

![生成的动态库](figures/3.png)

### （可选）正则匹配反馈优化技术

该技术当前仅支持AArch64且默认关闭。

```bash
mkdir -p /opt/Ultrascan/build-feedback
cd /opt/Ultrascan/build-feedback
cmake .. -DHS_ENABLE_FP_FEEDBACK=ON
make -j
```

该选项可与`CMAKE_BUILD_TYPE`、`BUILD_SHARED_LIBS`等现有选项组合使用。使用时注意：

- 在x86等非AArch64平台设置`HS_ENABLE_FP_FEEDBACK=ON`会在CMake配置阶段报错。
- 不设置该选项时，库仍导出反馈相关公共符号，但功能调用返回`HS_ARCH_ERROR`。
- `hspgo`依赖SQLite 3。已安装SQLite且反馈能力开启时，会生成
  `/opt/Ultrascan/build-feedback/bin/hspgo`；缺少SQLite时库仍可构建，
  但不会生成该工具。
- 应用通过API集成时，请参考[正则匹配反馈优化技术API](./api_reference.md#正则匹配反馈优化技术api)。

### AArch64公共代码与Hao内核构建

当CMake目标处理器为`aarch64`或`AARCH64`时，公共代码固定使用
`-march=armv8-a+crc`，要求部署机支持Armv8-A和CRC32扩展。
`HS_ARM_MARCH`默认值为`PORTABLE`；旧缓存中的`AUTO`、`native`或显式架构值仍可被读取，但不再改变公共代码基线，CMake会输出提示。

使用示例：

```bash
mkdir -p /opt/Ultrascan/build-portable
cd /opt/Ultrascan/build-portable
cmake .. -DHS_ARM_MARCH=PORTABLE
make -j
```

Hao的可选内核根据编译器能力单独探测并编译，不要求构建主机本身具备相应CPU扩展，也无需将整个工程的`-march`提升为SVE/SVE2基线：

| 内核 | 工具链要求 | 运行条件 |
| --- | --- | --- |
| DOT | 能编译SVE intrinsic | CPU/操作系统支持SVE，当前向量长度至少256位。 |
| BEXT | 能编译SVE2 BitPerm intrinsic，且SVE内核可构建 | CPU/操作系统支持SVE、SVE2和SVE2 BitPerm，当前向量长度至少256位。 |

- `HS_BUILD_HAVE_SVE`、`HS_BUILD_HAVE_SVEBITPERM`是工具链探测结果，
  不代表运行机一定具备对应能力。运行时会检查CPU/操作系统能力和向量长度。
- 未构建可选内核或运行条件不足时，使用可用的其他路径；通用字节码的
  Hao多变体布局保留FDR回退。其变体生成还受编译数据库时主机能力限制，
  详见《[用户指南](./user_guide.md#通用字节码中的hao)》。
- Hao默认关闭。在编译数据库前调用`hs_set_grey_overrides("allowHao:1;")`，或向`hsbench`、`hsdump`传入`-G "allowHao:1;"`，可设置进程级Grey编译参数。`allowHao:1`仅允许编译器选择Hao，`0`禁止选择；能否采用仍取决于规则集准入与平台能力。设置方法见《[用户指南](./user_guide.md#启用与适用范围)》。
  该算法不依赖`HS_ENABLE_FP_FEEDBACK`选项。
- 交叉编译时，工具链文件应将`CMAKE_SYSTEM_PROCESSOR`设置为`aarch64`。
- 配置阶段的`AARCH64 single-ISA build mode/flags`显示公共代码基线；
  `ARM toolchain can/cannot compile SVE code paths`和
  `ARM toolchain can/cannot compile SVE2 BitPerm code paths`显示可选内核构建能力。公共代码的`sve=FALSE`不表示可选Hao内核无法构建。

## 修订记录

| 文档版本 | 发布日期 | 修改说明 |
| --- | --- | --- |
| 01 | 2026-12-30 | 第一次正式发布 |
