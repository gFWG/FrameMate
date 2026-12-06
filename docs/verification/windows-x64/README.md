# MyASR Windows 11 x64 交付验证

2026-12-06 在 Windows 11 x64 26H2（26300.9974）生成并验证 Release 目录包。生产与打包源码提交为 `6bab14c1f02297f3b67630e3ccab71277b3eaee6`。本机启动、资源校验和下列回放已通过；干净机、系统切换和真实云账户的待测条件见文末。

| 项目 | 实测 |
| --- | --- |
| 构建工具 | Visual Studio 2022 Build Tools，MSVC v143／19.44.35230.0，Windows SDK 10.0.26100.0，CMake 3.31.6-msvc6，Qt 6.8.3.0。应用本地 x64 CRT 来自 Redist 14.44.35112，`vcruntime140.dll` 文件版本 14.44.35211.0。 |
| 目录包 | `out/stage/MyASR.exe` 为 936,448 字节，SHA-256 `d50898d4e9bf0e8ccd0248672c1dd83e0c685778d378e7a8b2184d8965091ebd`。目录共 1,384 个文件、352,620,305 字节。包含原生 MeCab、完整运行时词典、CSV、Silero 及两个 CPU 后端。所用 Windows SDK 的 D3D 编译器为 10.0.26100.9457，DXC/DXIL 为 1.9.2602.17。重复安装后逐文件 SHA-256 全部一致。清单 `out/final-stage-manifest.csv` 使用包内相对路径，SHA-256 为 `7045d1579d193ebff992813fcf455938156a93a3edc8a504620d080aec37731b`。 |
| Debug 非包测试 | 102/102 个 CTest 通过，失败 0、跳过 0。97 个常规测试耗时 72.41 s，覆盖三个识别路线、设置／模型事务、字幕与队列、资源和桌面回放。5 个本机 WinHTTP 回环及临时目录联接用例耗时 0.65 s。 |
| Release 包测试 | 3/3 个 CTest 通过，失败 0、跳过 0，4.23 s。校验固定资源及插件，并用系统 PATH 和全新临时配置启动同一个发布 exe，实际观察托盘图标、浮窗与设置各自的 Qt 首帧、可用的下载按钮、`networklistmanager` 加载、真实 UniDic 查「猫」得到「ネコ／cat」，以及 512 个样本的一次 Silero 推理。Direct3D11 与 Qt 软件渲染均通过。 |
| Release 全集 | 105/105 个 CTest 通过，失败 0、跳过 0。其中常规 97 项、本机回环与目录联接 5 项、发布包 3 项。真实 detector 和本地识别后端处理离线短答、重复句、带背景音的雨天样例和末句。模型事务验证暂停、端点等待及切换配置后的删除保护。文件协议回放验证锁定前收到的 TLS 证书错误和完整 429 额度响应在解锁后仍需显式重试。 |
| 只读程序目录 | 将完整包复制到含「测试」与空格的本机 NTFS 路径，只对新副本加当前用户的拒写规则。程序根和 resources 子目录实际创建文件均获拒，删除预先创建的资源探针也获拒，在限制下重复上述两个渲染后端冒烟均通过。从同一副本移开 Haswell 模块，再以仅 SSE4.2 的后端完成应用及检测推理。已恢复原 ACL 并清理副本。 |
| 部署工具提示 | 官方 `windeployqt --no-translations` 提示本地 Qt 依赖目录没有翻译目录索引，包中未安装 Qt 附带的翻译语言包。程序自带中文界面在两种后端通过上述检查。 |

## 构建与复核

在安装 Visual Studio Build Tools 2022 的 x64 Native Tools 命令环境中执行。Qt 使用官方 6.8.3 MSVC x64 的 Qt Base、Declarative、SVG、部署工具和 SPDX 清单。准备固定版本的 MeCab、UniDic 后设置下列路径。能够访问固定源码归档时可省略 `FETCHCONTENT_SOURCE_DIR_WHISPER`。使用本地源码覆盖时，先核对原归档摘要。[依赖版本、许可及校验值](../../../resources/THIRD_PARTY.md)

```powershell
$env:CMAKE_PREFIX_PATH = 'C:/deps/Qt/6.8.3/msvc2022_64'
$env:Path = "$env:CMAKE_PREFIX_PATH/bin;$env:Path"
cmake --preset win-x64 -DMYASR_MECAB_ROOT=C:/deps/mecab-0.996.15-msvc-x64 -DMYASR_UNIDIC_DIRECTORY=C:/deps/unidic-lite-1.0.8/unidic_lite/dicdir -DFETCHCONTENT_SOURCE_DIR_WHISPER=C:/deps/whisper.cpp-1.9.6
cmake --build --preset win-debug -- /m:1
ctest --test-dir out/build/win-x64 -C Debug -LE '^package$' --output-on-failure --no-tests=error
cmake --build --preset win-release -- /m:1
cmake --install out/build/win-x64 --config Release --prefix out/stage
ctest --test-dir out/build/win-x64 -C Release -L '^package$' --output-on-failure --no-tests=error
./tests/package/ReadOnlyStage.ps1 -Stage out/stage -CMake (Get-Command cmake).Source
```

原生模型和合成语料夹具分别通过 `MYASR_BASE_MODEL`、`MYASR_AUDIO_FIXTURES`、`MYASR_QUALITY_WAV` 提供；普通 CTest 不播放音频。使用空发布目录。MSVC 安装位置无法自动发现时，通过 `MYASR_MSVC_CRT_DIRECTORY` 指向 x64 Release 的 `Microsoft.VC143.CRT`。Qt 部署工具在已安装 exe 上扫描工程 QML；Qt 与 CRT 均从包内载入。程序目录保存只读资源、许可及插件，设置、日志和识别权重使用当前用户的数据目录。

## 同一语料的四种断句方式

输入为一条 27.22 s、16 kHz 单声道 PCM16 合成日语音轨，435,520 个源帧，WAV SHA-256 为 `a51da102ba90daee0359ab4b3b300ed4962f96d7789e70f4163ef88df4ab0b0c`。按源顺序依次为「はい」、两次间隔的同句、轻音乐伴奏的雨天例句、长对白和停播前末句。识别模型为多语 `base-q5_1`，59,707,625 字节，SHA-256 `422f1ae452ade6f30a004d7e5c6a43195e4433bc370bf23fac9cc591f01a8898`。CPU 为 AMD Ryzen 9 8940HX。[标注及样本区间](quality.json)

| 本地路线 | 定稿／Gap | 3 个短答中识别数 | 字错率 | 源段尾到首个定稿帧 p50／p95（ms） | 进程 CPU（ms） | 峰值采样工作集（字节） | 本地队列峰值（条／字节） |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Silero VAD | 12／0 | 3 | 5.21% | 577.089／619.339 | 27,359.4 | 364,535,808 | 1／199,424 |
| 固定 2 s | 14／0 | 2 | 20.83% | 573.634／589.467 | 31,437.5 | 338,440,192 | 1／128,000 |
| 固定 4 s | 7／0 | 2 | 10.42% | 596.490／625.224 | 16,171.9 | 337,448,960 | 1／256,000 |
| 固定 6 s | 5／0 | 3 | 7.29% | 615.836／662.985 | 12,140.6 | 336,834,560 | 1／384,000 |

时延、CPU、队列和工作集来自提交 `5017163` 的 `quality-fixture/frames-5017163/paced-frame-summary.csv`。四次独立进程按 QPC 每 20 ms 喂入同一音轨，经生产 AppRuntime、真实本地模型和可见 Qt Quick 窗口，在首个呈现该定稿的 `frameSwapped` 取时；起点为该段所对应的源尾。四组队列最老项驻留指标均为 0 ms，峰值条数均为 1。CPU 是整进程累计执行时间。每种模式只跑一次，p50/p95 来自该次的各定稿，不含录音设备采集、物理屏幕扫描或云服务往返。[四路线原始汇总](paced-frame-summary.csv)

字错率来自提交 `0287780` 上分别运行的离线译码：同一输入和权重，按顺序拼接输出，规整宽度、间距和标点后，以 96 个参考字符计算编辑距离。VAD 三个短答分别成句；2 s 第三个短答位置输出「アシ」，末句拆成两段；4 s 第一段只识别两个「はい」；6 s 把三个「はい」合成一段。4 s 和 6 s 都将带伴奏的例句和后续长对白跨段拼接。长对白中四种方式都出现词错。VAD 的重复词数符合三个有标注的源短答。各模式按源时间与逐段译文可复核。[编辑距离明细](local-0287780-summary.csv) · [VAD](local-0287780-0.tsv) · [2 s](local-0287780-2000.tsv) · [4 s](local-0287780-4000.tsv) · [6 s](local-0287780-6000.tsv)

同一信号经 MFT 后，VAD／2／4／6 s 输出各为完全相同的 653,279 个 24 kHz PCM16 样本，各自提交 13／14／7／5 个切点并只封尾一次。T13 的实时协议回放对 VAD 与 2 s 还核对到实际已编码发送的 PCM 摘要 `0589c4580c3ccd45ae5c2f57ed26d03f6c1e6aaf9cde5f9f51447bbee62acf5e`。这是本地内存传输。源信号末尾到下次切点的时差受采样窗影响，首个短答依次为 330.25／1,242.25／3,242.25／5,242.25 ms。[逐模式输出与切点](segmentation-0287780.csv) · [标注语音末尾至切点](cut-alignment-0287780.csv)

T13 在同一主机另两次将 2.02 s 合成日语末句送入真实默认播放设备，经过 48 kHz 双声道 WASAPI 回环、MFT、Silero、Whisper 和浮窗。两版从估计源尾到匹配的 Qt 帧交换分别为 **599.196 ms** 和 **605.735 ms**，各版本各一条样本。三项路径数据各有自己的输入、起点和样本数；没有可报告的物理采集 p95。首版规格未为准确率或时延规定硬阈值。

## Windows 与账户条件

| 场景 | 结果与适用范围 |
| --- | --- |
| 离线模型安装 | 之前的真实 WinHTTP／ModelStore 下载已核对公开 tiny 的 32,152,673 字节、摘要、用户目录发布及验证租约。本地质量与 T13 物理回环使用已安装的 base 模型。未在全新来宾执行「从本包下载后断网识别」的连续操作。 |
| 混合 DPI／非激活 | T12 在该机 150% 主屏、100% 副屏用真正 Qt 浮窗和 QPA 合成指针验证字命中、长句和滚动。非激活／前台 HWND／导航另有 desktop 回放。手持鼠标跨屏、拔屏及人工托盘键盘操作未实测。 |
| 锁屏、双用户切换／Explorer／媒体组件 | 替身和进程内通知回放覆盖初始锁定、离开与恢复、失效回执、媒体接口缺失。未在本机执行 Win+L、切换系统用户、重启 Explorer、卸载或屏蔽系统媒体组件，也未做真实默认设备切换或网络中断。 |
| 无开发工具的 Windows 11 干净机 | 主机安装了 Qt 与开发工具；无可用的 Windows Sandbox、Hyper-V、VMware、VirtualBox 或 QEMU 来宾。干净操作系统验收仍待进行。 |
| 云端三个模型与云时延 | `gpt-transcribe`、`gpt-live-transcribe`、`gpt-realtime-whisper` 均无账户实测。上传到云端的音频为 0 s，未取得真实语言字段回显、极短尾轮结果、鉴权/额度响应或首草稿/定稿延迟。文件／实时自动回放使用协议夹具。 |
| CPU 兼容性 | ggml 仅从 exe 目录尝试 Haswell、SSE4.2，核验后端 CPUID 评分和 ggml 注册 ABI。过期 Haswell 夹具报告正评分、ABI 2，在回归测试中被卸载，随后仅注册真实 SSE4.2 CPU 设备（预期 ABI 3）。仅保留 Haswell 或仅保留 SSE4.2 的两个发布包副本均完成真实 VAD 推理。固定上游 v1.9.6 的独立 Haswell 实验以 6.90 s 完成 12 段 VAD 全语料并复现原译文；强制 SSE4.2 后端的单独短答为 7.33 s。这些为不按实时节奏等待的本地译码墙钟。未取得无 AVX2 的物理 CPU；SSE4.2 在本机的短答开销表明慢核上可能来不及跟上实时输入。[两次后端实验原始指标](local-variant-metrics.txt) |
