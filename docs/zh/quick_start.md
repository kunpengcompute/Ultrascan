# 快速入门

本文档介绍Ultrascan的快速入门流程，包括安装前提条件、hsdump通用字节码生成、hsbench通用字节码性能测试与hspgo正则匹配反馈优化技术工具的使用方法，适用于需要在鲲鹏计算平台和x86计算平台上部署规则集字节码的用户。

## 前提条件

请参考《[安装指南](./installation_guide.md)》完成Ultrascan的安装和编译。

## hsdump通用字节码生成工具

对于需要编译一套规则集字节码，将该字节码同时部署到鲲鹏计算平台和x86计算平台上的场景，使用hsdump进行字节码的编译并生成编译后文件（下文称通用字节码）。
hsdump是Ultrascan提供的调试工具，用于转储模式编译过程中的内部信息。
通过hsdump可以编译出支持跨平台部署的字节码。

1. 准备规则文件。在`/opt/Ultrascan/build-debug/patterns.txt`中写入正则表达式，格式如下：

    ```text
    1:/hatstand.*teakettle/s
    2:/(hatstand|teakettle)/iH
    ```

2. 运行hsdump，生成通用字节码调试信息。

    ```bash
    cd /opt/Ultrascan/build-debug
    ./bin/hsdump -e ./patterns.txt -o ./dump_output -U -X -N
    ```

    参数说明：

    - `-e PATH`：本例必选，指定规则文件路径；也支持规则目录。
    - `-o PATH`：指定输出目录（默认为当前目录）。
    - `-U, --dump_db`：转储最终数据库（通用字节码格式）。
    - `-N, --block`：使用块模式编译（默认为流模式）。
    - `-X, --no_intermediate`：不转储中间数据。
    - `-G OVERRIDES`：设置本进程的Grey覆盖字符串。Grey是编译优化参数集合，例如`-G "allowLily:1;"`；配置格式见[Grey配置API](./api_reference.md#grey配置api)，Hao参数见[用户指南](./user_guide.md#grey参数)。

3. 查看输出结果。

    hsdump会生成通用字节码文件`/opt/Ultrascan/build-debug/dump_output/dump/db.raw`。

## hsbench通用字节码性能测试

hsbench是Ultrascan提供的Benchmark性能测试工具，可用于观察指定规则集和语料上的匹配吞吐、命中数和数据库资源开销。

1. 获取[hsbench规则集](https://cdrdv2.intel.com/v1/dl/getContent/739375)，并解压到
   `/opt/Ultrascan/hsbench-samples`目录。该目录由用户准备，不属于Ultrascan构建产物。

    ```bash
    cd /opt/Ultrascan/
    wget -O hsbench-samples.zip https://cdrdv2.intel.com/v1/dl/getContent/739375
    unzip hsbench-samples.zip
    mv '[Hyperscan] hsbench-samples'  hsbench-samples
    ```

2. 运行hsbench。

    从规则集编译后测试：

    ```bash
    cd /opt/Ultrascan/build
    ./bin/hsbench \
        -e ../hsbench-samples/pcre/snort_literals \
        -c ../hsbench-samples/corpora/alexa200.db -N -n 1
    ```

    加载已有通用字节码测试：

    ```bash
    ./bin/hsbench \
        -U /opt/Ultrascan/build-debug/dump_output/dump/db.raw \
        -c ../hsbench-samples/corpora/alexa200.db \
        -N -n 1
    ```

    参数说明：

    - `-e PATH`：从规则编译的示例必选，指定规则文件路径。
    - `-U FILE`：加载已有数据库时必选，指定`hsdump -U`生成的序列化数据库文件；与`hsdump`中不带文件参数的`-U`含义不同。
    - `-c, --corpus`：必选，指定SQLite测试语料库路径。
    - `-N, --block`：使用块模式编译（默认为流模式）。
    - `-n, --num_iterations`：指定测试迭代次数（默认为20）。
    - `-G OVERRIDES`：编译规则时设置Grey参数；加载已生成的数据库时应保证其编译配置符合预期。

    本节两种用法二选一。`-e`与`-U`不能同时指定，否则工具报错`Cannot specify both -e and -U.`，不会按优先级选择其中一个。

    运行结果（使用规则集）：

    ![运行结果（使用规则集）](figures/zh-cn_image_0000002550013885.png)

    运行结果（使用通用字节码）：
    ![运行结果（使用通用字节码）](figures/5.png)

    运行结果参数说明如下：

    - Time spent scanning：使用目标规则集扫描目标数据库，扫描所用的时间。
    - Matches per iteration：每次迭代，按规则集匹配命中的数量。
    - Mean throughput \(overall\)：平均吞吐量（Mbit/s）。
    - Max throughput \(per core\)：各扫描线程中最快一次扫描对应的吞吐量（Mbit/s）。
    - 由于db是通过序列化结果直接加载，所以无需编译，因此Compile time和Peak heap usage为0。

## Hao算法验证与调优

Hao是AArch64平台的多模匹配算法引擎，通过准入后用于前端过滤和候选校验，详见[Hao多模匹配算法](./user_guide.md#hao多模匹配算法)。

在AArch64平台完成构建，并准备好上文的hsbench规则集和SQLite语料库。Hao默认关闭；
下面以块模式对比同一规则集和语料。

1. 对比关闭Hao与自动选择Hao的结果。

    ```bash
    cd /opt/Ultrascan/build
    ./bin/hsbench \
        -e ../hsbench-samples/pcre/teakettle_2500 \
        -c ../hsbench-samples/corpora/gutenberg.db -N -n 20 \
        -G "allowHao:0;"
    ./bin/hsbench \
        -e ../hsbench-samples/pcre/teakettle_2500 \
        -c ../hsbench-samples/corpora/gutenberg.db -N -n 20 \
        -G "allowHao:1;haoDebug:3;"
    ```

    先核对`Matches per iteration`，再比较吞吐、编译时间和数据库大小。
    `haoDebug:1`输出`[HAO][EngSel]`及`SCALE_ACCEPT`、`MID_LEN_ACCEPT`、
    `REJECT_LEN`或`REJECT_SMALL`决策，以及`[HAO][Admission]`的DOT规模和5%碰撞桶准入结果；
    `REJECT_DOT_SCALE`表示DOT候选不足4000条内部literal，继续其他引擎选型；显式设置`haoHashMode:2`也执行这一检查。
    `haoDebug:2`输出已生成Hao的编译统计。
    `haoDebug`为位掩码，`3=1|2`，因此示例中的`haoDebug:3`同时输出选型信息和编译统计。
    规模筛选通过后仍需通过完整可行性检查，不能仅凭`allowHao:1`或接受决策判断已经采用Hao。具体筛选条件见《[用户指南](./user_guide.md#启用与适用范围)》。

2. 按需比较DOT与BEXT单一路径。

    DOT使用点积计算哈希键，BEXT按选定位提取哈希键；FDR是既有的字面量匹配引擎，用于回退。下面仍使用teakettle_2500规则集和gutenberg.db语料，对比时先核对编译日志中的实际路径。

    ```bash
    ./bin/hsbench \
        -e ../hsbench-samples/pcre/teakettle_2500 \
        -c ../hsbench-samples/corpora/gutenberg.db -N -n 20 \
        -G "allowHao:1;haoHashMode:2;haoDebug:3;"
    ./bin/hsbench \
        -e ../hsbench-samples/pcre/teakettle_2500 \
        -c ../hsbench-samples/corpora/gutenberg.db -N -n 20 \
        -G "allowHao:1;haoHashMode:1;haoDebug:3;"
    ```

    DOT要求SVE，BEXT额外要求SVE2 BitPerm，且两者均要求当前SVE向量长度至少256位。`haoHashMode`指定Hao内部哈希路径，不绕过引擎筛选；
    不满足条件时可能继续使用其他匹配引擎。BEXT键宽与selector调优参数见
    [Grey参数](./user_guide.md#grey参数)。

3. 生成并验证实际部署用的通用字节码。

    使用Debug构建中的`hsdump`，在具备所需SVE能力的AArch64主机执行：

    ```bash
    cd /opt/Ultrascan/build-debug
    ./bin/hsdump \
        -e ../hsbench-samples/pcre/teakettle_2500 \
        -o ./dump_hao -U -X -N -G "allowHao:1;haoDebug:3;"
    ./bin/hsbench -U ./dump_hao/dump/db.raw \
        -c ../hsbench-samples/corpora/gutenberg.db -N -n 20
    ```

    生成的AArch64部分保留FDR回退，并附加主机支持且成功构建的DOT/BEXT
    变体。`hsdump`还会为生成的Hao matcher输出`hao_compile_stats_*.txt`
    和`hao_l2map_*.txt`，位于本例的`dump_hao/dump/`目录。未采用Hao的
    matcher不会生成这些文件。

    `hsbench -e`只比较Grey选择的单一路径，`hsbench -U FILE`则运行文件中已有的部署布局。多变体布局在运行时优先选择BEXT，其次DOT，条件不足时回退到FDR。加载文件时再传入`haoHashMode`不会改写已有布局。

## hspgo正则匹配反馈优化技术工具

`hspgo`用于演示和评估正则匹配反馈优化技术的完整闭环：编译baseline数据库、采集语料、筛选反馈、重新编译数据库，并在新数据库生效后测量吞吐。

### 使用前提

- 在AArch64平台以`-DHS_ENABLE_FP_FEEDBACK=ON`构建Ultrascan。
- 构建环境已安装SQLite 3，否则不会生成`hspgo`。
- 准备hsbench格式的规则文件或目录，以及SQLite语料库。

具体构建命令见《[安装指南](./installation_guide.md)》中的“编译Ultrascan”步骤。

### 采集并反馈编译

以下命令使用块模式并显式指定 `-b 1 -n 5`（两者默认值均为20，与hsbench `-n`
默认值一致），先运行1轮普通baseline对照，随后执行工具内置的反馈采集，并在切换到反馈编译数据库后测量5轮。示例把筛选阈值降低到1，便于在小语料上观察流程；
生产环境应先使用默认阈值，再根据dump结果调优。

```bash
cd /opt/Ultrascan/build-feedback
./bin/hspgo \
    -e /opt/Ultrascan/hsbench-samples/pcre/teakettle_2500 \
    -c /opt/Ultrascan/hsbench-samples/corpora/gutenberg.db \
    -N -b 1 -n 5 \
    -m 1 -p 1 -q 0 -s 0 -k 3 \
    -o ./hspgo-output \
    -O ./hspgo-feedback \
    -G "allowLily:1;allowNeoFdr:0"
```

主要参数：

fragment是编译器提取、用于前端匹配的内部片段。一次trigger指前端片段命中并触发后续检查的事件，不等于一次最终规则匹配；false-positive trigger指未直接产生最终规则上报的触发。工具把满足筛选阈值并入选反馈的片段称为“坏fragment”，并不表示规则语义错误。

| 参数 | 说明 |
| --- | --- |
| -e PATH | 必选，规则文件或目录。 |
| -c FILE | 必选，hsbench SQLite语料库。 |
| -N/-V | 分别选择块模式（block）/向量模式（vectored）；不指定时使用流模式（streaming）。 |
| -b N | baseline普通扫描轮数，默认20（与hsbench -n 默认值一致）。 |
| -n N | 切换到反馈编译数据库后的测量轮数，默认20（与hsbench -n 默认值一致）。 |
| -m N | 最小trigger数，接受非负64位整数，默认1000；0不限制该阈值，负数或溢出报错。 |
| -p N | 最小false-positive trigger数，接受非负64位整数，默认1000；0不限制该阈值，负数或溢出报错。 |
| -q RATIO | 最小false-positive比例，范围0~1，默认0.99。 |
| -s RATIO | 最小全局浪费占比，范围0~1，默认0.05。 |
| -k N | 最多保留的坏fragment数；默认不限制。 |
| -v | 输出汇总、诊断及排名靠前的fragment。 |
| -o DIR | 输出report和feedback CSV。 |
| -O DIR | 输出可复用的feedback二进制文件。 |
| -I DIR | 导入已生成的feedback二进制文件，跳过采集阶段。 |
| -G OVERRIDES | 设置本轮baseline和反馈编译共用的Grey参数；allowNeoFdr 传非零值会被强制置0并输出warning。 |

工具只统计反馈数据库切换完成后的优化吞吐；baseline轮数不会混入优化测量结果。执行示例如下。

```text
[root@localhost build-feedback]# ./bin/hspgo \
    -e /opt/Ultrascan/hsbench-samples/pcre/teakettle_2500 \
    -c /opt/Ultrascan/hsbench-samples/corpora/gutenberg.db \
    -N -b 1 -n 5 \
    -m 1 -p 1 -q 0 -s 0 -k 3 \
    -o ./hspgo-output \
    -O ./hspgo-feedback \
    -G "allowLily:1;allowNeoFdr:0"
hspgo feedback demo

HSPGO feedback configuration:
Scan mode:                  block
Threads:                    1
Baseline rounds:            1
Measurement rounds:         5
Source fingerprint:         0xb0834f6dac8a4b93
Feedback source:            collector
Feedback thresholds:        trigger>=1; false>=1; fp_rate>=0; fp_share>=0; topk=3
CSV output dir:             ./hspgo-output
Feedback output dir:        ./hspgo-feedback
Grey overrides:             allowLily:1;allowNeoFdr:0

Baseline database:
Signatures:                 /opt/Ultrascan/hsbench-samples/pcre/teakettle_2500
Ultrascan info:             Version: 5.9.0 Mode: BLOCK
Expression count:           2,500
Bytecode size:              3,256,880 bytes
Database CRC:               0x5f920441
Scratch size:               387,084 bytes
Compile time:               1.304 seconds
Peak heap usage:            35,565,568 bytes

Baseline scan:
Time spent scanning:        0.017 seconds
Corpus size:                6,701,044 bytes (3,280 blocks)
Matches per iteration:      3,771 (0.576 matches/kilobyte)
Overall block rate:         189,390.77 blocks/sec
Mean throughput (overall):  3,095.40 Mbit/sec
Max throughput (per core):  3,130.23 Mbit/sec

Feedback database:
Signatures:                 /opt/Ultrascan/hsbench-samples/pcre/teakettle_2500
Ultrascan info:             Version: 5.9.0 Mode: BLOCK
Expression count:           2,500
Bytecode size:              3,269,424 bytes
Database CRC:               0xca27a5d9
Scratch size:               387,807 bytes
Compile time:               1.376 seconds
Peak heap usage:            42,967,040 bytes

Hot switch: active database replaced by feedback-compiled DB.

Optimized measurement:
Time spent scanning:        0.082 seconds
Corpus size:                6,701,044 bytes (3,280 blocks)
Matches per iteration:      3,771 (0.576 matches/kilobyte)
Overall block rate:         201,131.02 blocks/sec
Mean throughput (overall):  3,287.29 Mbit/sec
Max throughput (per core):  3,291.47 Mbit/sec
Optimized/Baseline:         106.20%
```

### 复用feedback

使用`-I`导入先前由同版本`hspgo`导出的feedback，并跳过重新采集：

```bash
cd /opt/Ultrascan/build-feedback
./bin/hspgo \
    -e /opt/Ultrascan/hsbench-samples/pcre/teakettle_2500 \
    -c /opt/Ultrascan/hsbench-samples/corpora/gutenberg.db \
    -N -I ./hspgo-feedback -n 5 \
    -G "allowLily:1;allowNeoFdr:0"
```

导入时，扫描模式、规则集和Grey覆盖字符串必须与导出时一致。`hspgo`会校验工具层
fingerprint；公开`hs_fp_feedback_t`本身不携带此指纹，因此业务直接集成API时必须自行保证配置一致。

需要把闭环集成到应用时，请参考[正则匹配反馈优化技术API](./api_reference.md#正则匹配反馈优化技术api)。

## 修订记录

| 文档版本 | 发布日期 | 修改说明 |
| --- | --- | --- |
| 01 | 2026-12-30 | 第一次正式发布 |
