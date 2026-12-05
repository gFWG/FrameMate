# Windows 平台与分发选型

首版是供个人使用的 Windows 11 桌面应用。界面采用 Qt Quick/QML，系统回环、托盘和网络通过 Windows 适配层接入。本文记录平台选型的理由及实现时可查的接口。

## 系统声音如何进入应用

| 平台事实 | 建议实现及用户可见行为 |
| --- | --- |
| WASAPI 回环捕获播放端点的共享混音。普通声卡无需提供「立体声混音」录音设备，受保护内容可能无法回采。 | 跟随默认多媒体播放端点（`eRender/eMultimedia`）。显示实际端点名称。相同端点上的通知声、音乐和其他应用也可能进入字幕。此能力的范围是端点混音。 |
| Windows 11 支持共享模式的事件驱动回环。设备的混音格式可通过 `GetMixFormat` 取得。 | 专用采集线程在 COM 环境内打开端点，使用 `SHARED + LOOPBACK + EVENTCALLBACK`，等待音频或停止事件。每次唤醒排空可用包，在同一线程成对获取和释放包。释放前复制到预分配缓冲，不跨线程持有驱动指针。 |
| 每包有实际帧数、状态标志，可有首帧设备位置及转换为 100 ns 单位的 QPC 时间。块长、位深、声道数、采样率取决于端点。 | 解析格式标签及扩展格式中的子格式、有效位数、声道掩码。时间轴以帧计，包长为帧数除以采样率。热路径只搬运数据和元信息。音量处理、重采样、VAD、网络及日志格式化移出采集线程。 |
| `SILENT` 表示该包的全部帧为静音。`BUFFER_EMPTY` 表示没有可读包。`DATA_DISCONTINUITY` 指示与前包位置不连续。`TIMESTAMP_ERROR` 表示时间戳不可靠。 | 静音包按原帧数补零。空包恢复等待。播放器停止后可能长期无包，若还有尾句，控制层用有界等待收尾。缺口截断语段、复位有状态的处理器。坏时间戳以内插的帧时间续记并标示低可信。空闲时保持阻塞等待。 |
| 设备失效可能出现在读包或初始化阶段，系统也会通知端点变更。通知回调必须快速返回。 | 回调仅投递事件，按流向、角色和端点 ID 合并。采集所有者关闭旧客户端、递增代次、重取格式后启动新流。结果带代次以隔离迟到回调。无播放设备时显示「等待播放设备」，响应设备通知，必要时退避重试。浮窗隐藏或本人桌面不可用时仅更新设备信息。本人桌面已解锁、浮窗原意图为显示且路线就绪时才从当前默认端点恢复。退出软件立即取消恢复。 |

[Microsoft 回环录制](https://learn.microsoft.com/en-us/windows/win32/coreaudio/loopback-recording) · [混音格式](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-getmixformat) · [捕获缓冲区](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudiocaptureclient-getbuffer) · [状态标志](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/ne-audioclient-_audclnt_bufferflags) · [设备通知约束](https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nn-mmdeviceapi-immnotificationclient) · [NAudio 的无声回环经验](https://github.com/naudio/NAudio/blob/release/2.x/Docs/WasapiLoopbackCapture.md)

**重采样。** 使用 Windows Audio Resampler DSP 从实际端点格式直接生成当前路线所需的单声道采样率。连续流保留相位和滤波状态，多声道下混依据声道掩码保留中置对白。系统媒体组件缺失时说明原因。出现声道或时间漂移问题时，可用相同音频在不同包长下重放定位。[Microsoft Audio Resampler DSP](https://learn.microsoft.com/en-us/windows/win32/medfound/audioresampler)

## 字幕界面的选型

Qt Quick/QML 负责日文换行、字幕回看、悬浮查词和设置表单。视图同时接收原文与词语在该句中的范围，据此识别鼠标指向的词。读音、释义直接取自当前本地词库。浮窗显示、更新和弹出提示时保留播放窗口的焦点，同时接收自己的鼠标悬停和导航点击，无需鼠标穿透开关。草稿和没有匹配词条的文字仍按原文显示。下表记录选择 Qt 时考虑的原生窗口方案。 浮窗和托盘的显隐命令更新同一可见状态，通知会话控制器暂停或恢复。普通遮挡与失焦不改变该状态。

托盘回调窗口订阅本 Windows 登录会话的锁屏、解锁及连接状态变化。锁屏或切走用户时，三条识别路线即时停采停发，显隐意图、字幕历史及回看位置保留。启动、唤醒和切回本人桌面时查询本会话是否已连接并解锁，确认后再按原浮窗意图及路线就绪条件恢复。详细设计给出统一的桌面可用事件和真机验收步骤。[Windows 平台实现](lld/04-Windows集成与交付.md) · [Windows 会话变化通知](https://learn.microsoft.com/en-us/windows/win32/termserv/wm-wtssession-change)

| 维度 | Qt Quick / QML | Win32 + Direct2D / DirectWrite |
| --- | --- | --- |
| 浮层及排版 | QQuickWindow、Text、布局绑定适合迭代换行、字号、预览和设备状态。通过窗口标志或薄原生适配控制无激活显示。 | Win32 管窗口层级与输入，D2D 绘制，DWrite 负责文本布局、字体回退和测量。采用带 Alpha 的合成表面或分层窗口，验证透明背景下的文字边缘。 |
| 表单与无障碍 | Qt Quick Controls 提供常见控件及焦点行为。自定义项补名称、角色、动作。设置和回看保留键盘操作。 | 设置与托盘尽量用系统控件和菜单。自绘区域另提供 UI Automation 文本和可执行操作。自行处理键盘导航、DPI、自绘资源重建和高对比度，需计入维护成本。 |
| 运行与分发 | Windows 上 Qt 6 的默认绘制路径为 D3D11。软件后端的效果支持有限，基本文字和对比度应独立于着色器特效。随包有 Qt DLL、Windows 平台插件和实际导入的 QML 模块。 | D2D/DWrite 随系统提供，UI 增量通常较小。实际 CPU、内存仍受透明表面尺寸、文字重排和刷新频率影响。字体/DPI/数据变化才重建布局。渲染目标丢失可重新建立，保持字幕状态。 |
| 能力边界 | QML 仅绑定视图状态、派发意图。先使用一个控件样式。托盘可用轻量 Win32 适配，避免为一个图标引入整套 Widgets。 | 尽量将原生消息限制在窗口适配层。领域层无需 HWND，也无需了解 DirectWrite。对窗口尺寸、命中区域和 DPI 坐标转换做独立测试。 |

[Qt 图形后端](https://doc.qt.io/qt-6/windows-graphics.html) · [软件渲染限制](https://doc.qt.io/qt-6/qtquick-visualcanvas-adaptations-software.html) · [Qt Quick 无障碍](https://doc.qt.io/qt-6/qml-qtquick-accessible.html) · [DirectWrite](https://learn.microsoft.com/en-us/windows/win32/directwrite/introducing-directwrite) · [UI Automation 自定义控件](https://learn.microsoft.com/en-us/windows/win32/winauto/uiauto-serversideprovider) · [逐显示器 DPI](https://learn.microsoft.com/en-us/windows/win32/hidpi/high-dpi-desktop-application-development-on-windows)

## 网络、配置与并发

- **网络。** 使用 WinHTTP 异步 HTTPS 处理分段上传及 Whisper 模型下载，其 WebSocket API 承载实时收发。两条协议共用证书验证、系统代理设置、超时、取消及无音频内容的诊断。实时接收要识别消息分片、限制拼接大小并组成完整 UTF-8 事件。按音频时长限制出站队列，每一方向同时最多一个操作，发送与接收可并行。关闭状态由一个所有者串行推进。对子请求发出取消，等待其最终回调后释放相关上下文。仅关闭父会话不足以取消子请求。[WinHTTP](https://learn.microsoft.com/en-us/windows/win32/winhttp/about-winhttp) · [并发与关闭规则](https://learn.microsoft.com/en-us/windows/win32/winhttp/concurrency-in-winhttp)
- **并发。** 建议用 C++20 RAII 封装句柄、COM、内存和工作线程。采集所有者用事件唤醒，推理使用 whisper.cpp 自带计算线程。取消令牌配合显式唤醒、请求/推理取消与最终回调，保证阻塞线程有退出路径。UI 线程只接收合并后的状态。记录队列中音频毫秒数、丢弃持续时间、等待/推理/显示耗时，避免再建通用线程池。
- **配置。** 在当前用户可写目录使用一个 UTF-8 JSON 文件，直接保存 API 密钥、转录模式、所选 Whisper 模型标识、识别语言、VAD 开关与断句参数、替代词库路径和显示偏好。设置通过唯一的“保存”操作提交；成功后按影响范围自动应用，当前有效识别配置变化时重建识别会话，不重启程序。缺省字段使用默认值。保存失败时提示用户，日志不输出密钥；清除在用云密钥即刻停发，写盘失败时另提示磁盘仍可能保留旧值。

## 构建与分发

1. **构建。** 使用 MSVC、Windows SDK、CMake 构建 x64 Release 目录包。用 `windeployqt` 收集用到的 Qt DLL、平台插件和 QML 模块。[Qt Windows 部署](https://doc.qt.io/qt-6/windows-deployment.html)
2. **随包内容。** 桌面程序、CPU 推理及其他必需运行库、Silero VAD 和检测权重、日语分词组件及其所需字典、默认查词词库均随软件提供。用户可以在设置中选择与原词表同格式的本地 CSV 替代默认查词词库。
3. **独立模型。** 只有 Whisper 识别权重通过应用内的模型清单按需下载。文件位于应用管理的用户目录，软件按模型标识加载。使用云端转录无需安装 Whisper 权重，随包的断句与查词功能同样可用。
