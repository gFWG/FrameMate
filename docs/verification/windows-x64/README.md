# Windows x64 构建与验证

## 环境和依赖

使用 Windows 11 x64、Visual Studio 2022 的 MSVC v143 x64 开发环境、Windows SDK、CMake 3.21 或更高版本和 Qt 6.8.3 MSVC x64。Qt 安装需包含 Base、Declarative、SVG、部署工具及对应 SPDX 清单。准备 MeCab v0.996.15 原生发布包和 unidic-lite 1.0.8 的编译词典。固定版本、来源、摘要及许可见[随包组件说明](../../../resources/THIRD_PARTY.md)。

`MYASR_MECAB_ROOT` 指向原生包的解包目录，测试使用其中的 `dic/ipadic` 验证不兼容词典会被拒绝。生产 DLL 由 [PrepareCompactMeCab.ps1](../../../tools/PrepareCompactMeCab.ps1) 从固定源码构建到 `out/compact-mecab`，可通过 `MYASR_COMPACT_MECAB_ROOT` 指定其他输出目录。`MYASR_UNIDIC_DIRECTORY` 指向原始 `unidic_lite/dicdir`，其中需要 `mecabrc`、`dicrc`、`char.bin`、`matrix.bin`、`sys.dic`、`unk.dic`、`BSD` 和 `AUTHORS`。构建先投影 UniDic 特征，验证 Trie、词条及词性约束后对它们无损编码。连接矩阵合并完全相同的行列，按 16×16 分块存储基准值、残差及例外值，逐项核对全部原始成本。两份数据均按 4 MiB 分块用 Windows LZMS 压缩并回读验证。发布包只携带压缩形式。读取层校验每块压缩数据和两份解压后内容的固定摘要。

OCR 使用 ONNX Runtime 1.23.2、OpenCV 4.12.0 和固定的 PP-OCRv6 Small 模型。`MYASR_OCR_EXPERIMENT_ROOT` 默认使用 `out/ocr-deps` 存放 ORT 和模型。`MYASR_COMPACT_OPENCV_ROOT` 默认使用 `out/ocr-compact/opencv/build`，其中的 OpenCV 由 Ninja Multi-Config 和 MSVC 构建，保留 core、imgproc、photo 和 CPU 指令分发。配置阶段核对模型、官方 ORT 固定摘要和本机构建的 OpenCV、MeCab 摘要。正常启动不加载 OCR 专用 DLL，切换到 OCR 时才按程序目录加载。

以下三个准备脚本在首次构建或依赖版本、补丁发生变更时运行。确保开发环境能找到 Ninja，中文 MSVC 可先设置 `$env:VSLANG='1033'`。首次下载需要联网，缓存已有归档时各脚本均可加 `-Offline`。请等待依赖构建全部完成后再配置项目。

在已加载 x64 开发环境的 PowerShell 中，从仓库根目录执行以下命令。依赖路径按本机安装位置调整。

```powershell
$env:CMAKE_PREFIX_PATH = 'C:/deps/Qt/6.8.3/msvc2022_64'
$env:Path = "$env:CMAKE_PREFIX_PATH/bin;$env:Path"
pwsh -NoProfile -File tools/PrepareOcrExperiment.ps1
pwsh -NoProfile -File tools/PrepareCompactOpenCV.ps1
pwsh -NoProfile -File tools/PrepareCompactMeCab.ps1
cmake --preset win-x64 -DMYASR_MECAB_ROOT=C:/deps/mecab-0.996.15-msvc-x64 -DMYASR_UNIDIC_DIRECTORY=C:/deps/unidic-lite-1.0.8/unidic_lite/dicdir
cmake --build --preset win-debug
cmake --build --preset win-debug --target myasr_workbench_qmllint
ctest --preset win-debug -LE '^package$'
```

CMake 默认下载并校验固定的 whisper.cpp 归档。若使用本地源码，可加 `-DFETCHCONTENT_SOURCE_DIR_WHISPER=C:/deps/whisper.cpp-1.9.6`，并先核对原归档摘要。源码覆盖绕过 CMake 的归档下载校验。

工作台使用 [静态 QML 模块](../../../cmake/Workbench.cmake)。构建时由 Qt 生成类型信息和 QML 缓存，`myasr_workbench_qmllint` 单独检查工作台。新增组件时同步更新模块文件列表。先创建截图目录并设置 `MYASR_UI_SCREENSHOTS` 为其绝对路径，再运行 `settings.transaction` 和 `models.transaction` 可留存界面截图。`integration.workbenchLifecycle` 检查按需创建、最小化、反复关闭及配置损坏后的修复入口。性能测量步骤和结果见[工作台验证记录](workbench.md)。

`ctest --preset win-debug -L core` 可单跑字幕测试，`-L session` 可单跑会话测试。设备、桌面或测试资源缺失时部分用例会跳过，检查 CTest 与 Qt Test 的跳过记录。完整运行 `local.cpu` 需要将环境变量 `MYASR_BASE_MODEL` 指向固定的 `base-q5_1` 权重，`MYASR_AUDIO_FIXTURES` 指向含六个指定 WAV 和 `reference.json` 的目录。集成测试中比较实时音频的用例还需 `MYASR_QUALITY_WAV` 指向下文同一份标注音轨。[本地夹具约定](../../../tests/local/WhisperQueue.cpp) · [集成回放](../../../tests/integration/AppScenarios.cpp)

在已解锁的桌面上，配置时加 `-DMYASR_OCR_NATIVE_TESTS=ON` 并重新编译，可用 `ctest --preset win-debug -L native -V` 运行交互测试。这些测试会移动鼠标、点击并切换前台窗口，运行期间请勿操作桌面。`settings.screen_picker` 在每块显示器上验证吸管取色。`ocr.capture.app.d3d11` 和 `ocr.capture.app.software` 使用 `resources/test_pic/5.png` 与 `6.png`，覆盖静止画面手动刷新、查词及连续翻页。完成后可用 `cmake --preset win-x64 -DMYASR_OCR_NATIVE_TESTS=OFF` 恢复默认测试范围。

配置时若 `resources/dialogue_2000.csv` 存在，或用 `-DMYASR_DIALOGUE_CSV=...` 指定其他 UTF-8 的 `id,text` 语料，可在构建后用 `ctest --preset win-release -R '^lexicon\.corpus$' -V` 回放整份语料。测试直接加载随包词表源文件 `resources/merged-vocabulary.csv`。构建与安装将它复制为程序目录中的 `resources/vocabulary.csv`。原版和精简版 UniDic 逐句使用同一词表，比对字幕中每个命中词条的 ID、顺序及 UTF-16 起止位置，同时比对 MeCab 最佳路径的节点、成本和查词字段。

## Release 目录包

迁移时使用空目录，避免混入旧版的 `MyASR.exe` 或原始词典。安装后 `resources/build.sha256` 记录两份本机构建 DLL 和两份 LZMS 数据的摘要。Qt 开发工具使用的 `.qmltypes` 不随包分发。Qt SPDX 清单归档为 `resources/licenses/qt-6.8.3-spdx.zip`，包测试逐项核对完整内容。最新测量见[词典内存与延迟验证](dictionary-memory.md)，初次精简包的历史对照见[精简包验证](compact.md)。

安装到空目录后运行包测试。包测试默认使用 `out/stage`，改变安装路径时需在配置时同时设置 `MYASR_PACKAGE_STAGE`。

```powershell
cmake --build --preset win-release
cmake --install out/build/win-x64 --config Release --prefix out/stage
ctest --preset win-release -L '^package$'
./out/stage/FrameMate.exe
```

安装调用 Qt 的 `windeployqt` 收集 QML 和插件。发布包保留 FluentWinUI3 → Fusion → Basic 样式依赖链和 D3D11 编译器，排除 DXC 及 Imagine、Material、Universal、Windows 四套可选样式。包测试在 D3D11 和软件渲染下检查工作台、颜色及词表文件对话框，并加载 OCR 模块执行自检。MSVC CRT 未能自动发现时，将 `MYASR_MSVC_CRT_DIRECTORY` 指向所选工具集 x64 Release 的 `Microsoft.VC143.CRT` 目录。程序目录包含应用、动态库、词典、VAD 和 OCR 权重及许可，设置、日志及下载的语音识别模型存放在当前用户的数据目录。

在已解锁的 Windows 桌面和 NTFS 文件系统上，可额外验证只读目录和 SSE4.2 回退。脚本创建临时包副本，修改副本 ACL 并在完成后清理。

```powershell
./tests/package/ReadOnlyStage.ps1 -Stage out/stage -CMake (Get-Command cmake).Source
```

## 2026-12-21 按行 OCR 稳定性改进与工作台日志页发布

改进窗口 OCR 为按行选择性识别与局部修补（标准轮廓掩码 DB 后处理、`box_thresh=0.45` 前置去噪、非链式同行合并、孤立残缺纯标点静默保留原画及跳过行掩码保护），修复 `OcrController` 待确认死锁、同文异位几何复用、引擎失败暂停与捕获恢复，并新增基于增量 `QAbstractListModel` + 虚拟化 `ListView` 的工作台独立「日志」页（不保存画面、窗口标题、屏幕坐标或对白原文）。同步精简了过时的开发期设计草稿与冗余 `SentenceGate::confirm()` 接口。

Windows x64 Debug 与 Release 构建通过，`myasr_workbench_qmllint` 静态检查通过。Debug 运行 `ctest --preset win-debug -L "^(ocr|desktop|settings|core)$"` 44/44 通过；Release 运行 `ctest --preset win-release -L "^(package|ocr|desktop|settings|core)$"` 47/47 通过（含 `package.contents`、`package.d3d11`、`package.software` 三项发布包检查及新增的 `ocr.controller.recovery`、`ocr.log_store.persistence`、`ocr.model.filtering`、`ocr.model.db_postprocess`）。另以 Release `myasr_ocr_engine.dll` 复测四张 Aokana 问题截图（含 `003329` 25 组偏移与 `154650`/`154703` 共 324 组选区网格）零空页、零孤立引号残留且 `inkReliable` 全部通过，仓库既有 8 张实机截图 8/8 行数精确匹配。未在真实游戏窗口上重跑交互式 WGC 捕获测试。

Release 安装于空目录 `out/stage`。`out/FrameMate-win-x64.zip` 与安装目录 1,115 个文件的路径、大小和 SHA-256 逐项一致。解压后共 142,984,338 字节，ZIP 为 82,645,187 字节，SHA-256 为 `BD354CDABC274D99074E8D1515D9D2E85B61672E35C50791E2972302D5416155`。确认新包全部校验通过后，清理了 `out/build/win-x64` 中的 Debug 产物及临时测试目录（释放约 3.17 GiB）。当次清理时旧版 `out/stage-ocr-stable` 仍被运行中的程序占用，清理探测期间移除的两个插件已从 `out/FrameMate-win-x64-ocr-stable.zip` 完整恢复（共 1,115 个文件），因此暂保留旧目录及对应 ZIP，待退出旧程序后可安全删除。

## 2026-12-16 动态背景 OCR 合并发布

主分支合并提交 `b8ea18b` 保留了 `c0e0e38` 的深浅配色、描边和词卡改动，并合入 `d800dfa` 的动态背景处理。合并前的视频对照见[动态背景回放](../../ocr-overlay/motion.md)。本次在 main 重新配置 win-x64、构建 win-release 并安装到空目录 `out/stage-motion`。

`ctest --preset win-release -L "^(ocr|package)$"` 通过 15/15，包括动态调度、逐行撤字、贴片合成、自定义描边、模型回放、发布文件、D3D11 和软件渲染。单独执行桌面、工作台生命周期、设置和词典回归，11 项通过，2 项因前台激活跳过。使用普通可见窗口分别执行 Release 的 `desktop_replay.exe foregroundClick` 和 `desktop_replay.exe menuWorkbenchForeground`，两项均通过。未重跑交互式 WGC 测试和视频计时。

`out/FrameMate-win-x64-motion.zip` 与安装目录 1,115 个文件的路径、大小和 SHA-256 逐项一致。解压后共 142,885,946 字节，ZIP 为 82,608,649 字节，SHA-256 为 `86DB2A5E64A3151AD5E415E9A4BC9884CA9FA44204BCC3D114881273E5C99520`。

## 2026-12-13 深浅配色统一

语音与 OCR 共用词卡。回归打开词卡后切换深浅主题，分别核对珊瑚粉词面标记、金黄读音区、橙色 JLPT 标识、暖色背景和释义文字，同时检查长释义滚动。工作台与语音浮窗回归检查菜单及按钮颜色，OCR 原生回归检查深浅两套菜单及按钮，并继续覆盖选窗、框选、查词和输入释放。

Windows x64 Debug 和 Release 编译通过，工作台 QML 静态检查通过。主机执行 `ctest --preset win-debug -LE '^(native|package)$' --parallel 3`，125 项全部通过，耗时 124.71 秒。`ctest --preset win-release --parallel 3` 的 136 项全部通过，耗时 119.58 秒，包含 8 项原生测试和 3 项发布包检查。

Release 安装于 `out/stage-palette`。`out/FrameMate-win-x64-palette.zip` 与安装目录逐项核对了路径、大小和 SHA-256。目录共 1,115 个文件、142,875,194 字节。ZIP 为 82,604,475 字节，SHA-256 为 `52CBB0A9A68BE65EE8DF64D2C2BAD66EC5795EA95A9F322C06DE638E07D295FD`。打包校验完成后确认此前两个暂存目录未被使用，清理了这两个目录和对应 ZIP。

## 2026-12-13 描边颜色与词卡主题

构建 Windows x64 Debug 和 Release，工作台 QML 静态检查通过。设置回归覆盖旧配置自动描边、两种模式独立持久化、取色时取消及恢复自动颜色。字幕回归确认保存后重绘描边。OCR 排版回归确认改色只重绘，保留已锁定的字号和查词命中位置。查词回归在词卡打开时切换深浅主题，并检查长释义滚动。

在 Windows 主机上运行 `ctest --preset win-release --parallel 3`，136 项全部通过，耗时 122.55 秒。包含 8 项原生交互及捕获测试和 3 项发布包检查。目录联接、桌面输入和窗口捕获使用主机环境验证。最终 Debug 构建的 `settings.transaction`、`lexicon.replay` 和 `ocr.render.font_sizing` 也全部通过。

Release 安装于 `out/stage-outline`。`out/FrameMate-win-x64-outline.zip` 与安装目录的 1,115 个文件逐项核对了路径、大小和 SHA-256，展开大小 142,858,298 字节。ZIP 大小为 82,599,111 字节，SHA-256 为 `469092C2E34CD4F98E71BB7F589C7FB3799D5472DC9A1E57896BD9DAE24C5DA9`。

当次清理时，`out/stage-ocr-font` 中的旧版仍在运行。清理期间移除的两个插件已从对应 ZIP 恢复，整个旧目录重新通过逐文件核对，因此当时保留该目录及其 ZIP。

## 2026-12-13 窗口 OCR 字号锁定

在 `6077ccd` 基础上增量构建 Windows x64 Debug 和 Release。使用固定 base-q5_1、六段音频及 quality.wav。两种配置分别运行 `ctest --preset win-debug -LE '^(native|package)$'` 和 `ctest --preset win-release -LE '^(native|package)$'`，均为 125/125 通过，分别耗时 180.72 秒和 128.58 秒。Release 的 OCR 原生测试 `ctest --preset win-release -L '^native$' -R ocr -V` 经修正测试窗口 DPI 感知后 7/7 通过。实际截图、纠偏阈值、跨屏检查及已知限制见[字号实测](../../ocr-overlay/font-sizing.md)。

当次验证时旧版 `out/stage/FrameMate.exe` 正在运行，因此保留该目录及对应 ZIP。字号锁定版安装在 `out/stage-ocr-font`，当时的 `MYASR_PACKAGE_STAGE` 指向该目录，`MYASR_OCR_NATIVE_TESTS` 恢复默认的 `OFF`。临时安装目录与最终目录分别通过文件、D3D11、软件渲染三项包检查。字号锁定版 1,115 个文件共 142,839,866 字节，与 `out/FrameMate-win-x64-ocr-font.zip` 的逐文件路径、大小和 SHA-256 一致。ZIP 为 82,590,635 字节，SHA-256 为 `9DC6A39043D6564F57C2FB3F33395059C871A28B9FE9B5DDC8FC9C2CB27D3DA0`。

## 历史验证基线

2026-12-13 从 `6077ccd` 清洁重编 Windows x64 Release，工作台 QML 静态检查通过。首轮常规测试中 `models.transaction` 失败，CTest 未记录具体断言。相同 Qt Test 用例连续独立通过 4 次，随后常规测试完整复跑 127/127 通过，另行启用的原生交互测试 8/8 通过。使用固定 base-q5_1、六段日语音频及 quality.wav。只读中文路径两种渲染、SSE4.2 回退推理均通过。切换到 `out/stage` 后再次通过文件、D3D11 和软件渲染 3 项包检查。

目录共 1,115 个文件、142,834,234 字节。切换前后逐项核对 ZIP 路径、大小和 SHA-256 均一致。`FrameMate-win-x64.zip` 为 82,587,762 字节，SHA-256 为 `6D9E8769B9E8F1049963D83554EAD53F7356B07177B42CBF1CE34CC63411FFC7`。

2026-12-13 FrameMate Windows x64 Release 使用 MSVC 19.44 和 Qt 6.8.3 构建并安装到 `out/stage`。首次运行 `ctest --preset win-release` 时，模型删除按钮测试在切换识别方式后失败。测试改为等待下一帧并断言收到一次点击，原有删除断言保留。该项连续通过三次，随后完整复测 127/127 通过（128.60 秒）。使用固定 base-q5_1、六段日语音频及 quality.wav，未开启可选的原生桌面交互测试。

包内容、D3D11 与软件渲染启动、只读中文路径和 SSE4.2 回退推理均通过。FrameMate.exe 内含全部 10 种尺寸的图标。发布目录共 1,115 个文件、142,817,338 字节。逐文件比对 ZIP 的路径、大小与 SHA-256 均一致。`FrameMate-win-x64.zip` 大小 82,583,978 字节，SHA-256 为 `1F815537F0E8E16610D6A3AF4F999E884B5659AE853665473D56FBFDD111FD9E`。

2026-12-08 使用原词表的发布包从 335.56 MiB 缩小至 176.44 MiB，随后换用合并词表的发布包为 177.92 MiB（均按未压缩文件字节数统计）。`sys.dic` 的 756,264 条记录共用 214,681 组查词字段，文件为 43,296,244 字节。使用上述 19,066 条词汇回放 60,179 条字幕，原版与精简版均有 60,129 条字幕命中，591,477 个词条 ID 和高亮范围逐一相同。

2026-12-06 在 Windows 11 x64 26H2（26300.9974）、MSVC 19.44.35230、Windows SDK 10.0.26100、Qt 6.8.3 上，对生产和打包源码提交 `6bab14c` 进行了验证。Debug 非包测试 102/102、Release 全集 105/105 通过，无跳过。发布包的 D3D11 与软件渲染启动、资源校验、UniDic 查词和 Silero 推理通过。含空格及中文路径的只读副本通过了两种渲染检查，另在只加载 SSE4.2 后端时完成了推理。

同日质量试验使用 Ryzen 9 8940HX、`base-q5_1` 多语模型，以及一条 27.22 秒、16 kHz 单声道合成日语音轨，含三个短答、背景音乐句、长对白和末句。音轨 SHA-256 为 `a51da102ba90daee0359ab4b3b300ed4962f96d7789e70f4163ef88df4ab0b0c`，模型 SHA-256 为 `422f1ae452ade6f30a004d7e5c6a43195e4433bc370bf23fac9cc591f01a8898`。音轨不在仓库中。标注见 [quality.json](quality.json)。

| 断句 | 字错率 | 三个短答中识别数 | 源段尾至首个定稿帧 p50 / p95 |
| --- | ---: | ---: | ---: |
| Silero VAD | 5.21% | 3 | 577 / 619 ms |
| 固定 2 秒 | 20.83% | 2 | 574 / 589 ms |
| 固定 4 秒 | 10.42% | 2 | 596 / 625 ms |
| 固定 6 秒 | 7.29% | 3 | 616 / 663 ms |

字错率来自提交 `0287780` 的离线译码，规整文本后按 96 个参考字符计算编辑距离。时延来自提交 `5017163` 的单次实时节奏回放，每 20 ms 喂入音轨，在首个包含定稿的 Qt `frameSwapped` 取时。每种模式仅运行一次，分位数来自该次各定稿，未包含物理音频采集、屏幕扫描和云服务往返。

同一信号经 Media Foundation 重采样后，四种断句均生成相同的 653,279 个 24 kHz PCM16 样本。另有两次真实默认播放设备回环，各播放一条末句，估计源尾至匹配 Qt 帧分别为 599.196 ms 和 605.735 ms。

提交 `1fd4233` 保留了实验原始汇总、逐段转录、切点和后端指标。以下命令可离线列出原始文件并查看字错率汇总。

```powershell
git ls-tree --name-only 1fd4233 docs/verification/windows-x64/
git show 1fd4233:docs/verification/windows-x64/local-0287780-summary.csv
```

