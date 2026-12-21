# 运行时架构与关键契约

一段声音的路径是 WASAPI 回环采集 → 下混和重采样 → 所选识别路线 → 字幕归并 → Qt Quick 浮窗。日语查词在定稿进入历史后异步执行。安装与操作见[使用指南](../README.md)。

[日语对白 OCR 浮窗](ocr-overlay/README.md) 与语音模式互斥。生产入口在读取设置前关闭语音准入，确认模式后再启动对应会话。切换模式时等待原会话归还资源。OCR 通过 [GameCapture](../src/ocr/GameCapture.cpp) 捕获选定窗口，由 [OcrController](../src/desktop/OcrController.cpp) 等待整框稳定，再在工作线程调用本地模型和当前帧修补。OCR 和语音共用词表、分词器和词卡，OCR 结果不进入语音历史。详见[实现与验证](ocr-overlay/T3-T6.md)。

工作台页面导航独立于当前运行的识别方式。OCR 开始选窗时暂停语音，直接选窗并拖框，取消后保持 OCR 待选状态。恢复语音需要在「语音字幕」页点击「切换到语音」。两种模式分别保存文字样式，查词下划线、词卡字号及词表共享，语音字幕、窗口 OCR 与日语查词三页共用一份草稿；独立的「日志」页只展示与管理 OCR 诊断记录，不参与设置草稿提交。显式保存时一次提交所有页面的草稿和密钥操作。主题即时生效。主题、识别模式和浮窗位置的自动写入各自提交对应字段。

[工作台窗口](../src/desktop/WorkbenchWindow.cpp) 在首次打开、恢复 OCR 或需要修复配置时才创建。窗口用 `QQuickView::loadFromModule` 加载静态模块 `MyASR.Workbench`，通过必需属性注入 [WorkbenchViewModel](../src/desktop/WorkbenchViewModel.cpp)。[工作台](../src/desktop/qml/workbench/Workbench.qml) 只实例化当前页，折叠的样式编辑器按需加载。视图模型管理草稿、主题和命令，利用现有的设置、模型与识别控制器保存数据。语音状态单独通知，不向工作台传送逐句文本或历史列表。浮窗继续负责回看和查词。

最小化保留当前页和草稿，暂停常规状态刷新，恢复时重新同步。关闭时隐藏窗口，卸载页面，清理草稿及待提交密钥。重新打开时复用窗口和引擎，读取已提交设置。

## 入口与模块

- `src/desktop/main.cpp` 创建应用、用户数据目录和 WinHTTP 传输，`AppRuntime` 组合设置、模型、诊断、界面和识别路线。`AppComposition` 在 GUI 线程执行控制器产生的效果，协调后台工作者与界面。生产运行和离线集成回放共享组合层。[入口](../src/desktop/main.cpp) · [运行时组合](../src/desktop/AppRuntime.cpp) · [效果分发](../src/desktop/AppComposition.cpp)
- `src/audio/` 管理 WASAPI 回环采集、格式转换、分段和源时间线。`src/local/` 负责 Whisper CPU 推理，`src/cloud/` 负责文件与实时协议，`src/net/` 提供 WinHTTP 异步 HTTP、WebSocket 和下载传输。
- `src/core/` 管理识别会话、跨线程结果准入、字幕归并和历史。`src/desktop/qml/` 呈现浮窗及设置，`src/lexicon/` 为日语定稿异步提供查词标注，`src/resources/` 管理设置、模型文件及诊断。

## 会话和并发

`SessionController` 由 GUI 线程单写。它同时请求准备端点和识别路线，在端点给出源音频格式后才准备音频处理器。三者均就绪才启动采集。工作线程经 `ResultInbox` 发布结果及释放回执。旧资源全部报告 `Released` 后才准备下一代，避免设备和模型租约重叠。[会话控制器](../src/core/SessionController.cpp) · [事件与效果](../src/core/SessionEvents.h)

`RunKey` 包含配置会话号和运行代号，`TurnKey` 在代内增加顺序号。后台结果携带这些标识，撤销或重建后旧代结果不能进入当前字幕。采集、音频发送、推理开始和结果发布通过收件口准入，锁内回调只执行短暂、非阻塞的操作。采集线程检查运行代后在锁外启动设备或读取驱动，提交音频包时再次核对运行代。撤销立即关闭准入，采集线程等在途调用返回后停止并释放旧端点。[标识与事件](../src/core/Events.h) · [传输契约](../src/net/WinHttpTransport.h)

普通关闭浮窗会暂停识别。明确选择退出时，组合层关闭窗口和托盘图标，继续处理工作者释放与文件提交回执。所有资源归还后，主程序才结束 Qt 事件循环并释放单实例锁。[桌面组合层](../src/desktop/AppComposition.cpp) · [进程入口](../src/desktop/main.cpp)

保存成功后，若切换路线或改变当前路线使用的语言、模型、断句参数或密钥，正在启动或运行的会话会冻结旧输入。采集端发出 `CaptureEnd`，处理器消费到最后一个包并发出 `EndOfInput`，识别路线处理完后报告 `Drained`。旧结果的接纳期限为 2 秒，工作线程和原生调用按实际返回时刻释放。隐藏浮窗、桌面不可用或休眠则立即撤销旧代。暂停时保存只更新恢复目标，显示配置和未使用路线的变更可以保留当前采集。[收件口](../src/core/ResultInbox.cpp) · [音频结束标记](../src/audio/AudioTypes.h) · [桌面可用性](../src/desktop/DesktopAvailability.cpp)

端点故障独立恢复。云端网络与流故障共用最多 3 次连续自动重试，三次退避分别为 0.8–1、1.6–2 和 3.2–4 秒。服务端指定更长的 `Retry-After` 时，按服务端要求等待。云端分段收到有效定稿、实时连接连续就绪至少 30 秒，或显式重试后，会重置计数。达到上限后显示“重连已停止”，可在工作台点击“重试”，用已保存的配置重新连接。表单中尚未保存的更改会保留。鉴权、额度、证书和代理认证错误不自动重试，解锁桌面不会清除这些状态。[故障与恢复回放](../tests/core/SessionReplay.cpp) · [云分段协议回放](../tests/cloud/FileProtocol.cpp)

## 音频与识别

WASAPI 以共享模式采集默认 `eRender/eMultimedia` 端点。每段音频保留端点代号、源采样率、半开帧区间和可用的源时间，便于定位缺口、测量源段尾到显示的延迟。处理器下混为单声道，需要转换采样率时使用 Media Foundation。设备报告静音时保留真实帧数。有过输入后若连续约 1 秒没有新包，处理器结算剩余的真实样本。断流或队列溢出会报告缺口，防止把两侧的声音拼成一句。[回环采集](../src/audio/WasapiCapture.cpp) · [源时间线](../src/audio/AudioTypes.h) · [格式转换](../src/audio/AudioProcessor.cpp)

本地与云端分段共用 16 kHz 浮点音频。分段器跨采集包累积 512 样本的 Silero 检测窗，保留起音前的短暂音频，并将长语音切为最长 30 秒的段。关闭 VAD 后按固定时窗切分，跳过全零段。有效段先登记 `Open`，再交给所选路线。[分段实现](../src/audio/Segmenter.cpp) · [跨包与尾音回放](../tests/audio/SegmentReplay.cpp)

| 路线 | 对接约定 |
| --- | --- |
| 本地 | CPU 串行运行 Whisper，每段独立解码。等待队列超限或驻留过久时淘汰最老的未开始段，为其报告缺口。[推理工作者](../src/local/WhisperWorker.cpp) · [解码参数](../src/local/WhisperOptions.h) |
| 云端分段 | 将一段编码为内存中的 PCM16 WAV，以 multipart 向 `/v1/audio/transcriptions` 提交，语言字段为 `languages[]`。每段最多发起一次请求，正文发出后遇到断线也跳过该段，避免重复提交。[文件协议](../src/cloud/FileTranscriber.cpp) |
| 云端实时 | 通过 `/v1/realtime?intent=transcription` 建立 WebSocket，核对模型、语言、24 kHz 单声道 PCM 和客户端断句配置后才就绪。连续发送实际 PCM16，在切点处发完尾包再 commit。每次只等一个 commit 确认，按服务端条目关联草稿和定稿，确认或发送失步时重建运行代。[实时协议](../src/cloud/RealtimeTranscriber.cpp) · [条目关联](../src/cloud/RealtimeTurnMap.cpp) |

设置页与云协议共用模型能力表，其中还规定实时模型使用 `languages` 数组还是 `language` 字符串。带密钥的请求固定发往 OpenAI，模型下载使用独立的无认证 HTTPS 请求。[能力表](../src/cloud/CloudModelSpec.cpp) · [传输目标](../src/net/WinHttpTransport.cpp)

## 字幕和词库

分词器与解压后的系统词典、连接矩阵由 [LexiconWorker](../src/lexicon/LexiconWorker.cpp) 的后台线程持有。日语语音出现待定稿话轮或 OCR 有新对白帧时，预热请求与后续分析在同一线程排队。无预热时首次分析也会初始化。闲置两分钟后在该线程销毁分词器，已生成的标注只引用词条 ID 和原文范围。词表索引与分词器分别管理，切换 CSV 不必重新解压。加载过程中不写入应用目录或用户缓存。

定制的 MeCab 在一次分词器初始化中只读映射两份压缩流，共用最多四条解压线程（含调用线程）。解压后解除文件映射，分词器保留紧凑 Trie、词条、特征池和分块矩阵。当前句的候选节点特征按需重建，由 MeCab 的 lattice 分配器持有。分词器另有 1 MiB 连接成本缓存，随分词器释放。详见[词典内存与延迟验证](verification/windows-x64/dictionary-memory.md)。

`CaptionReducer` 根据 `TurnKey` 接收 `Open`、完整草稿修订、`Final` 和 `Gap`。定稿按源顺序释放，后继可先到达但须等待前驱终结，旧结果不能覆盖较新的实时字幕。空白定稿不会进入历史，相同文本的独立话轮仍各自保留。文本、未完成话轮和收件队列都有上限，协议错误或流中断由控制器处理。[归并器](../src/core/CaptionReducer.cpp) · [收件口](../src/core/ResultInbox.cpp)

`HistoryStore` 跨识别会话保留每条定稿的原文、语言和源区间，按历史 ID 记录回看位置。只为已入史的日语句子分词。MeCab 的 UTF-8 字节位置映射为原文的 UTF-16 区间，悬浮命中使用 Qt 实际排版的位置。基本形相同时，先按统一为平假名的读音查找。读音未命中时按基本形查找。每组候选按 N5 至 N1、无等级排序，同等级保留最早的记录。匹配使用 `pronBase`，词卡优先展示 `reading` 的平假名读音、词表提供的一级词性和可选等级。异步结果携带历史 ID 和词库版本，过期结果会被丢弃。[历史](../src/core/HistoryStore.cpp) · [分词定位](../src/lexicon/Tokenizer.cpp) · [词条选择](../src/lexicon/VocabularyIndex.cpp) · [排版命中](../src/desktop/WordHitTest.cpp)

## 设置与模型文件

设置文件 v2 分别保存本地、云端分段和云端实时的断句配置。加载 v1 时，将原来共享的参数复制到这三组，并在下一次成功写入时保存为 v2。会话只使用当前路线已启用的断句参数，所以保存其他路线或未启用时长的更改无需切换会话。

设置由一个后台写入者合并字段变更，用 `QSaveFile` 原子提交。词表须解析且保存成功后才发布新版本。提交清除密钥时立即撤销本次运行的发送许可，即便写盘失败也保持撤销，界面提示旧值可能仍在磁盘上。[设置事务](../src/resources/SettingsStore.cpp) · [回归用例](../tests/resources/SettingsTransaction.cpp)

模型清单固定下载修订、文件长度和 SHA-256。下载到独立安装目录并通过校验后，原子替换 `models/installed.json` 才发布。启动时逐条核对索引，单个型号过期仍可重新安装。新下载在写入权重前记录安装号和文件身份，异常退出后可据此回收未被索引引用的下载。加载模型时从同一个只读句柄重新校验并交给推理工作者。当前本地路线选定的模型在暂停或等待期间也受到删除保护。[模型清单](../src/resources/ModelCatalog.cpp) · [安装与租约](../src/resources/ModelStore.cpp)

## 排障与验证

字幕延迟或跳段时，查看用户数据目录的 `logs/diagnostics.jsonl`。每 5 秒的汇总包含输入帧数、各队列峰值和缺口原因。用 `session`、`generation`、`seq` 关联同一轮的识别与显示事件。日志按 1 MiB 轮换，上一份为 `diagnostics.1.jsonl`。[诊断字段](../src/resources/Diagnostics.cpp)

窗口 OCR 的跳过行原因、置信度区间与耗时记录在 `logs/ocr-events.jsonl`（同样按 1 MiB 轮换至 `ocr-events.1.jsonl`，可在工作台「日志」页实时查看和管理），不保存画面、窗口标题、屏幕坐标或对白原文。[OCR 日志存储](../src/resources/OcrLogStore.cpp)

`tests/core/` 覆盖会话与字幕回放，各模块测试位于 `tests/` 的同名子目录。跨模块问题可用 `tests/integration/` 的组合层夹具注入设备、解码器和传输替身。实机与真实云账户的验收范围、性能数据和待测事项见 [Windows 构建与验证](verification/windows-x64/README.md)。
