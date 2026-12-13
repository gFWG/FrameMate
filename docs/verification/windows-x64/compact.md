# Windows x64 精简发布包验证

2026-12-13 在 Windows 11 x64、Ryzen 9 8940HX（32 个逻辑处理器）、MSVC 2022、Qt 6.8.3 上验证。旧版采用本次改动前的 `out/verify-wb-main/stage`，新版采用全新构建目录 `out/build/compact-x64` 和空安装目录 `out/stage-compact`。以下 MB 指 1,000,000 字节，MiB 指 1,048,576 字节。统计所有发布文件的逻辑长度，包含词典、OCR 权重、VAD、两套 CPU 插件、Qt 及许可。两版都不含用户自行下载的 Whisper 权重、设置与日志。

## 体积和交付

完整发布目录 **297,362,955 → 142,030,846 字节**，减少 155,332,109 字节（52.24%）。文件数从 1,154 降至 1,115。按 150 MB 上限仍有 7.97 MB 余量。

| 组件 | 旧版 MiB | 新版 MiB | 节省 MiB | 新版占比 |
|---|---:|---:|---:|---:|
| MeCab、UniDic、默认词表 | 112.944 | 20.483 | 92.461 | 15.12% |
| OCR 引擎、OpenCV、ORT、模型与配置 | 104.595 | 55.133 | 49.462 | 40.70% |
| Qt、QML、插件、D3D 编译器及 qt.conf | 52.657 | 51.502 | 1.155 | 38.02% |
| 许可、说明与摘要 | 5.761 | 0.701 | 5.061 | 0.52% |
| Whisper、ggml、VAD | 3.708 | 3.708 | 0 | 2.74% |
| MyASR.exe | 2.162 | 2.164 | −0.002 | 1.60% |
| MSVC CRT | 1.760 | 1.760 | 0 | 1.30% |
| **合计** | **283.587** | **135.451** | **148.136** | **100%** |

两版按相同 ZIP Deflate 级别 9 统计，119,628,327 → 80,468,590 字节（114.09 → 76.74 MiB，减少 32.73%）。新版 `out/MyASR-compact-win-x64.zip` 的 SHA-256 为 `3f78e9c1277183fa9d73ac65daf7f42536a24359bdc312bc9061cfe6c8a3647b`。通过 ZIP CRC 检查，重新解压后的所有文件相对路径、字节数及 SHA-256 逐项匹配安装目录。归档根目录为程序目录，升级请解压到空目录，避免遗留旧 DLL 和未压缩词典。

### 第一阶段的依赖与部署

- 从固定的 OpenCV 4.12.0 源码构建 core、imgproc、photo 和 world，保留 CPU 指令分发，关闭 IPP、OpenCL 及未使用的媒体等组件。`opencv_world4120.dll` 从 61.24 降至 11.78 MiB。OCR 的两个 ONNX 文件、配置、ONNX Runtime 与旧包逐字节相同。
- 移除 22 个 Qt 开发工具用的 `.qmltypes`。将三个 Qt SPDX 原文件放入 `resources/licenses/qt-6.8.3-spdx.zip` 并校验每个条目。OpenCV 许可随新构建的组件集合更新。保留 D3D11、软件渲染、网络和两套 CPU 路径。
- 本机构建的两份 DLL 与两份词典压缩流摘要记录在 `resources/build.sha256`。重新构建时编译器、平台和生成时间可能影响二进制摘要。依赖来源见[第三方组件说明](../../../resources/THIRD_PARTY.md)。

### 第二阶段的词典处理

- 沿用旧版 756,264 条系统词典记录和查词所用字段。`sys.dic` 从 41.29 MiB 压缩至 9.24 MiB。默认 CSV 的 19,066 条词汇及文件字节保持不变。
- 对原 5,981 × 5,981 连接矩阵仅合并完全相同的行列。保留原始上下文 ID 和 16 位成本，打包时逐项比对 35,772,361 个值。含映射表的矩阵从 68.23 降至 40.45 MiB，压缩后 7.80 MiB。和直接解压原矩阵相比，运行期少分配 27.78 MiB。
- 按 8 MiB 分块使用 Windows LZMS，无损压缩后回读比对。MeCab 在工作线程中加载，单份资源最多四路解压，校验长度及固定的解压内容 SHA-256。压缩文件存在而损坏时拒绝加载。运行期不写解压缓存。
- 日语语音进入待定稿状态或 OCR 新对白到达时，后台排队预热。分析与预热共用一个分词器。没有先行信号时，首条分析会等待加载。闲置约两分钟后释放分词器及解压数据，保留词表索引和已生成的标注。再次使用可能重新付出加载开销。

## 查词延迟与内存

各轮启动独立的 Release 进程，新旧版交替顺序各五轮，表中取各轮指标的中位数。两份发布副本使用相同的 [lexicon_measure](../../../tests/lexicon/MeasureTokenizer.cpp) 和各自的 DLL 与资源。未清空操作系统文件缓存，首次使用代表进程内首次加载。词表在分词器前单独加载，首句为「猫が窓の外を見ています。」。

| 测量项 | 旧版 | 新版 |
|---|---:|---:|
| CSV 词表索引构建 | 34.60 ms | 36.30 ms |
| 分词器初始化及自检 | 2.03 ms | 222.50 ms |
| 初始化后首句分析 | 0.210 ms | 0.047 ms |
| 无预热的初始化加首句分析，逐轮求和 | 2.24 ms | 222.54 ms |
| 随后 2,000 句分析 P50 / P95 | 0.0264 / 0.0574 ms | 0.0238 / 0.0432 ms |
| 60,179 句全量回放，含标注摘要计算 | 1,428.29 ms | 1,438.88 ms |
| 词表就绪时的私有提交量 / 工作集 | 13.87 / 20.45 MiB | 13.73 / 20.48 MiB |
| 首次查词后的私有提交量 / 工作集 | 14.30 / 22.27 MiB | 95.58 / 103.13 MiB |
| 截至首次查词的峰值工作集 | 22.27 MiB | 111.77 MiB |
| 全量回放后的私有提交量 / 工作集 | 49.57 / 123.53 MiB | 131.31 / 138.29 MiB |
| 销毁分词器后仍保留语料的私有提交量 / 工作集 | 49.36 / 56.04 MiB | 49.40 / 56.44 MiB |

旧版按需映射文件，访问过的文件页计入工作集。新版始终展开两份合计 81.74 MiB 的数据，首句后私有提交量比旧版多 81.28 MiB。全量回放后两者的工作集差值缩小，私有提交量差异依然存在。私有提交量与工作集有重叠，不能相加。

使用生产的 [LexiconWorker](../../../src/lexicon/LexiconWorker.cpp) 单独测量从提交分析到收到回调的等待时间，每种条件启动五个新进程。

| 预热提前量 | 等待中位数 | 五轮范围 |
|---|---:|---:|
| 0 ms | 220.12 ms | 219.75–225.90 ms |
| 250 ms | 0.21 ms | 0.14–0.32 ms |
| 350 ms | 0.27 ms | 0.15–0.35 ms |

提前量由测量工具控制，实际语音与 OCR 的可用时间受输入和机器负载影响。首句请求较早时仍需等待。以提前 250 ms 组为例，私有提交量在预热前、返回结果后、闲置释放后分别为 13.62、95.74、13.95 MiB，工作集为 20.30、103.37、21.61 MiB。测试将保留期缩短至 500 ms，回调后 800 ms 采样，验证了与生产相同的释放路径。

完整窗口测试另用两版各自的 `ocr_app_capture_test.exe --renderer d3d11`，按旧、新、新、旧顺序在发布副本运行。父测试进程包含 Qt、工作台、WGC、OCR、查词和叠加层，单独的模拟游戏进程不计入。每轮约 10 秒，轮询等待间隔 35 ms。两版均通过选区、识别、手动刷新、查词和六次翻页。

| 完整 OCR 窗口流程，MiB | 旧版两轮 | 新版两轮 |
|---|---:|---:|
| 第 4–8 秒的私有提交量中位数 | 455.37 / 455.51 | 536.88 / 539.34 |
| 第 4–8 秒的工作集中位数 | 425.62 / 427.39 | 502.50 / 502.94 |
| 进程峰值工作集 | 431.64 / 431.03 | 507.43 / 506.95 |

这组数值包含测试宿主开销。内存紧张的设备可能更容易发生换页。选择按需预热和闲置释放，以限制内存占用时长，同时避免生成用户磁盘缓存或更换词典。

## 识别与回归

- **日语查词**。两种配置的 `lexicon.corpus` 均直接对照原始 UniDic 和压缩版。60,179 条中 60,129 条有命中，591,477 个标注的 UTF-16 范围、顺序及词条 ID 逐个相同。新旧发行版各五轮的标注摘要均为 `7831da739f692bf829f55b7ce05138e68b50ac294d14c1572713735c5b86d9ff`。另覆盖缺失、截断、篡改、错误词典、预热中提交、闲置释放和重新加载。
- **图像识别**。同一 [OCR 回放工具](../../../tests/ocr/EngineReplay.cpp) 在两份发布副本各启动五次。8 张截图共 18 行，逐图对比识别文本、文字位置及修补层像素的三组 SHA-256，全部一致。未替换识别模型或降低图像分辨率。
- **语音识别**。使用两版各自的 `whisper_queue.exe real` 和同一份 `base-q5_1`。六段日语语音另加一段短答复重播，共 30.58 秒。两版各五轮，所有输出逐字一致。与人工参考文本严格比较，两版均为六段中一段完全相同，其他段落存在相同的标点、空格或识别差异。该测试支持样本内结果保持一致，不能推出任意输入的准确率。实时音频回放的固定切分与 VAD 路径均验证了 653,279 个 PCM16 样本。
- **整套回归**。Debug 125 项非原生加 8 项原生，共 133 项通过。Release 128 项非原生（含 3 项安装包测试）加 8 项原生，共 136 项通过。两组均无失败、无跳过。另通过工作台 QML 静态检查，以及解压包中文只读目录、D3D11、软件渲染、移除首选 CPU 插件后的 SSE4.2 VAD 回退测试。
- **验证范围**。在本机 Windows 11 的双显示器环境验证，云端使用项目回放及模拟服务。未进行真实付费云端请求、手动扬声器播放、Windows 10 或全新离线机器验收，也未在真实游戏上长时间运行。移除 IPP 等可选后端可能使其他 CPU 的图像处理性能有所不同。

| 独立进程五轮中位数 | 旧版 | 新版 |
|---|---:|---:|
| OCR 引擎加载 | 263.11 ms | 263.23 ms |
| 单图识别 P50 / P95 | 97.39 / 157.29 ms | 95.76 / 156.77 ms |
| OCR 八图整轮墙钟时间 | 1,413.57 ms | 1,411.16 ms |
| OCR 八图进程 CPU 时间 | 2,171.88 ms | 2,328.12 ms |
| OCR 回放峰值工作集，不含词典 | 240.20 MiB | 239.32 MiB |
| 七段语音累计解码 | 4.217 s | 4.177 s |
| 七段语音累计工作线程耗时 | 4.346 s | 4.305 s |

单图 P95 由每轮八张图计算，等于这一轮的最大值。OCR 进程 CPU 时间为各线程累计，旧版范围 1,766–2,500 ms，新版 1,969–2,969 ms，中位数增加约 7.2%。样本波动较大，整轮实际用时基本持平。测试未设定固定 CPU 频率，小差异不宜解释为稳定提速。

## 复测方法

先按 [Windows 构建指南](README.md) 准备三份依赖、原始 MeCab 测试包和 UniDic，在 x64 开发环境设置 Qt 路径、`MYASR_BASE_MODEL`、`MYASR_AUDIO_FIXTURES`、`MYASR_QUALITY_WAV`。以下 PowerShell 示例使用 `MYASR_DIALOGUE_CSV` 指向实际的 UTF-8 语料。选择空的构建与发布目录，原生交互测试期间保持桌面解锁。

```powershell
$b = 'out/build/compact-x64'
$s = 'out/stage-compact'
cmake --preset win-x64 -B $b -DMYASR_OCR_NATIVE_TESTS=ON `
    "-DMYASR_PACKAGE_STAGE=$PWD/$s" "-DMYASR_DIALOGUE_CSV=$env:MYASR_DIALOGUE_CSV" `
    -DMYASR_MECAB_ROOT=C:/deps/mecab-0.996.15-msvc-x64 `
    -DMYASR_UNIDIC_DIRECTORY=C:/deps/unidic-lite-1.0.8/unidic_lite/dicdir
cmake --build $b --config Debug
cmake --build $b --config Release --target ALL_BUILD lexicon_measure myasr_workbench_qmllint
cmake --install $b --config Release --prefix $s
ctest --test-dir $b -C Debug -V -LE '^(native|package)$'
ctest --test-dir $b -C Debug -V -L '^native$'
ctest --test-dir $b -C Release -V -LE '^native$'
ctest --test-dir $b -C Release -V -L '^native$'
./tests/package/ReadOnlyStage.ps1 -Stage $s -CMake (Get-Command cmake).Source
(Get-ChildItem -LiteralPath $s -File -Recurse -Force | Measure-Object Length -Sum).Sum
```

以下示例只在测量副本中放入测试工具。比较旧版时把 `$s` 改为保留的旧发布目录，继续用相同的查词和 OCR 回放程序。`whisper_queue.exe` 与 `ocr_app_capture_test.exe` 取自各自版本的 Release 构建。避免并行测量或同时运行构建和测试。

```powershell
$run = Join-Path $PWD "out/measure-$([guid]::NewGuid().ToString('N'))"
Copy-Item -LiteralPath $s -Destination $run -Recurse
Copy-Item -LiteralPath "$b/Release/lexicon_measure.exe", "$b/Release/ocr_engine_replay.exe" -Destination $run
$rows = @(Import-Csv -LiteralPath $env:MYASR_DIALOGUE_CSV -Encoding utf8)
$json = ConvertTo-Json -InputObject $rows -Depth 3 -Compress
[IO.File]::WriteAllText("$run/dialogue.json", $json, [Text.UTF8Encoding]::new($false))
$dic = "$run/resources/unidic"
$vocab = "$run/resources/vocabulary.csv"
& "$run/lexicon_measure.exe" $dic $vocab "$run/dialogue.json"
foreach ($lead in 0,250,350) {
    & "$run/lexicon_measure.exe" $dic $vocab --warm-up $lead
}
& "$run/ocr_engine_replay.exe"
```

原始日志、逐轮 JSON 和窗口测试采样为临时产物，汇总结果保存在本文。后续版本见[词典内存与延迟验证](dictionary-memory.md)。
