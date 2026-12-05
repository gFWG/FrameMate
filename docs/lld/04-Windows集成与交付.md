# Windows 浮窗、配置与交付

本篇定义 Windows 11 x64 客户端的界面边界和两种落盘事务：保存用户设置、安装模型。定稿与回看游标由应用级历史持有，界面只发出意图和显示快照。产品行为以[产品规格](../01-产品规格与交互.md)为准。

## 1. 桌面入口与对象所有权

| 位置与对象 | 调用面 | 生命周期 |
| --- | --- | --- |
| `src/desktop/` 下的应用入口 | 创建 `QGuiApplication`、控制器、QML 引擎、托盘与后台服务。设置 `quitOnLastWindowClosed=false`。初始化阶段先给出可操作的浮窗和托盘，再等资源就绪 | GUI 线程拥有窗口、QML 对象和原生窗口消息接收器；显隐均复用浮窗。退出时先发关停命令，后台回复结束后再移除托盘、销毁界面并退出事件循环 |
| `DesktopViewModel` | 向 QML 提供只读快照和显隐、设置、回看、退出意图。设置窗口单实例，用户再次打开时激活已有窗口 | 与串行控制器同属 GUI 线程；后台完成事件按值投递。句子文本与词条用只读值或共享不可变存储传递 |
| `OverlayWindow`、`TrayIcon` | 前者管理 Qt 窗口及其 HWND 的非激活行为，后者拥有原生通知图标、回调 HWND、菜单及 HICON。两者均派发 `SetVisible(bool)` | Win32 消息先转换为值，再调用控制器。消息处理函数及 QML 避免直接操作音频和 WinHTTP |
| `src/resources/` 下的 `SettingsStore`、`ModelStore` | 分别处理类型化设置及原子写入、内置清单与已安装模型。文件慢操作在工作者执行，结果带提交编号或安装任务编号 | 应用级。关闭设置页、切换会话不销毁已提交的保存或下载；应用退出取消下载并收回临时资源 |

快照至少包含 `visible, route, modelLabel, endpointLabel, status, main, preview?, canPrevious, canNext, canReturnLive`；自动应用期间还携带已保存目标的路线、模型及应用状态。界面能区分当前仍在收尾的路线与已保存目标；目标等待就绪时展示目标和原因，不把旧路线显示为已应用的新路线。正文带一种定位信息：已入史定稿用 HistoryId，开放草稿或等待入史的定稿用 TurnKey；后者只展示原文。已入史句可附 DictVersion 和排序后的词语范围。没有字幕时提示等待声音，音频中暂无对白、缺设备、待模型、重连或密钥错误各有状态。状态与正文分开绑定，UI 按阻塞原因定位设置项。[QGuiApplication](https://doc.qt.io/qt-6/qguiapplication.html#quitOnLastWindowClosed-prop)

## 2. 浮窗显示、输入与回看

1. 创建无边框置顶的 `QQuickWindow`（工具窗、`Qt::WindowDoesNotAcceptFocus`）。第一帧显示前在对应 HWND 核对 `WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW`。无激活显示使用 `ShowWindow(SW_SHOWNOACTIVATE)` 或由 Qt 映射到等价调用；调整层级用 `SetWindowPos(HWND_TOPMOST, …, SWP_NOACTIVATE | …)`。在原生过滤器按 HWND 处理 `WM_MOUSEACTIVATE`，返回 `MA_NOACTIVATE` 使导航点击继续送达。重建 HWND 时重新应用策略；设置窗走普通可激活窗口。浮窗背景区域处理拖动，控制区域处理点击或悬停。[Win32 窗口扩展样式](https://learn.microsoft.com/en-us/windows/win32/winmsg/extended-window-styles) · [鼠标激活返回值](https://learn.microsoft.com/en-us/windows/win32/inputdev/wm-mouseactivate) · [置顶与激活标志](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setwindowpos)
2. 隐藏由显式命令触发。GUI 在同次命令分发中撤销采集/发送许可并隐藏窗口；显示时先展示保留的主句和回看游标，再由控制器检查就绪条件。把浮窗的关闭请求映射为隐藏，托盘的退出映射为应用退出。失焦、遮挡、显示器变化、打开设置或资源加载均不产生隐藏意图。应用启动时浮窗可见，不持久化上次暂停状态。
3. 主区域和预览区绑定同一份已提交的视图修订。回看期间新句只使预览前进；若所看项被淘汰，同一次通知提交新游标与对应原文。翻句按钮位置固定，到界限时变灰。按下先执行一步，长按启动重复计时，边界、隐藏、失去抓取或释放立即停表；释放不再翻页。草稿变更按当前条目合并至下一次事件循环/绘制，定稿接纳与错误状态先在控制器处理。可以合并绘制，不能丢定稿。
4. 托盘使用隐藏的**顶层**回调窗口接收 `Shell_NotifyIconW` 与 `TaskbarCreated` 广播。以固定标识 `NIM_ADD` 后 `NIM_SETVERSION(NOTIFYICON_VERSION_4)`，状态变化时 `NIM_MODIFY`，资源管理器重启后重新添加及设置版本。退出 `NIM_DELETE` 后释放资源。菜单显示当前转录、暂停、等待或修复原因，并提供显隐、设置、退出。系统菜单增加“上一句／下一句／回到实时”，使用户可通过 Win+B、选中图标、菜单键与方向键回看，无需让浮窗接受键盘焦点。用 `TrackPopupMenu(TPM_RETURNCMD …)`，仅在用户唤出托盘菜单时按系统约定使**菜单所有者**取得前台，弹完投递空消息，返回码转为与浮窗相同的命令。浮窗右键操作使用窗口内的 QML 菜单；查词提示使用同一场景内的无焦点 item。设置对话框支持 Tab/Shift+Tab，操作附可访问名称，禁用状态随快照更新。[通知区](https://learn.microsoft.com/en-us/windows/win32/shell/notification-area) · [任务栏重建](https://learn.microsoft.com/en-us/windows/win32/shell/taskbar#taskbar-creation-notification) · [菜单所有者规则](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-trackpopupmenu) · [Qt 可访问控件](https://doc.qt.io/qt-6/qml-qtquick-accessible.html)

### 本人桌面是否可用

复用托盘的顶层回调窗口与 GUI 事件循环，平台只向控制器报告 `DesktopAvailabilityChanged(bool)`。控制器分别持有用户的浮窗显隐意图 `visible` 和 `desktopAvailable`。锁屏或切走用户只清后者，三条路线共用立即暂停流程，保留历史、回看游标及活动配置。

1. **启动。** 桌面可用性初值为 false。在启动采集前，用 `WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION)` 注册窗口所属的 Windows 登录会话，注册成功后立即查一次实际状态。调用 `WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSSessionInfoEx, …)`，校验返回长度及 `Level == 1`，仅当 `SessionState == WTSActive` 且 `SessionFlags == WTS_SESSIONSTATE_UNLOCK` 时发布 true。读取完用 `WTSFreeMemory` 释放缓冲。注册失败、查询失败或结果未知时报告 false，通过现有事件循环安排一次延后重查，直至取得确定结果；已确认锁屏或断开后等待系统通知。[本会话通知注册](https://learn.microsoft.com/en-us/windows/win32/api/wtsapi32/nf-wtsapi32-wtsregistersessionnotification) · [当前会话查询](https://learn.microsoft.com/en-us/windows/win32/api/wtsapi32/nf-wtsapi32-wtsquerysessioninformationw) · [连接与锁屏字段](https://learn.microsoft.com/en-us/windows/win32/api/wtsapi32/ns-wtsapi32-wtsinfoex_level1_w)
2. **离开与返回。** `WM_WTSSESSION_CHANGE` 的 `lParam` 是 Windows 登录会话编号。对本进程所属会话的 LOCK、CONSOLE_DISCONNECT、REMOTE_DISCONNECT 或 LOGOFF 通知，在同一轮消息处理中先报 false，控制器立即撤销采集和音频发送许可。收到本会话的 UNLOCK、CONNECT 或 DESKTOP_READY 时重查上述快照。仅实际可用性变化才更新控制器，重复通知只触发一次恢复。本人桌面已解锁、原意图仍为显示时，按活动配置从新音频代恢复；设备或路线尚未就绪则等待。其他用户解锁不会触发该进程转录。[Windows 会话变化消息](https://learn.microsoft.com/en-us/windows/win32/termserv/wm-wtssession-change)
3. **睡眠与退出。** 顶层窗口沿用 `WM_POWERBROADCAST` 处理系统挂起/恢复。挂起时清除可用性；恢复时先使旧可用性失效，再核实本人桌面，自动唤醒仅触发重查。系统确认注销时走应用退出流程。关闭或替换已注册的 HWND 前配对调用 `WTSUnRegisterSessionNotification`，新 HWND 按启动步骤注册与查询。[Microsoft 电源恢复通知](https://learn.microsoft.com/en-us/windows/win32/power/pbt-apmresumeautomatic) · [系统会话结束](https://learn.microsoft.com/en-us/windows/win32/shutdown/wm-endsession)

### 排版与词语命中

- 初始主屏工作区底部居中，参考宽高 800 × 120 **逻辑像素**、16 pt。窗口透明，背景矩形单独设 alpha。每次文本、字号、宽度、DPI 或预览显隐变化只安排一轮排版。先确定宽度，再算主区及预览软换行后的高度与固定导航高度。设旧底边为 `B`，新顶边为 `B - newHeight`，最后把整窗约束到 `QScreen::availableGeometry`。达到工作区上限时保持导航可达，回看正文用独立可滚动区读全。拖宽过程中不覆盖用户当前拖点，结束后完成一次布局。保存显示器标识、相对工作区左/底边偏移和宽度；仅在拖动结束并防抖 500 ms 后写入。恢复时重新测高，原屏拔除时回到可用屏。Qt 几何统一用 DIP，Win32 只管样式和显示；混合 DPI 下不对全局坐标乘一个固定比例。[Qt 的 DPI 坐标模型](https://doc.qt.io/qt-6/highdpi.html)
- 主句采用只读 QML `TextEdit`，指定 `PlainText`、`activeFocusOnPress=false`、禁用选择。用外层容器提供边距及滚动，文本项自身保持零内边距、顶部对齐。命中时将悬停坐标映射到同一文本项，读取其 `QQuickTextDocument::textDocument()->documentLayout()->hitTest(point, Qt::ExactHit)`，排除空白区、末尾文档终止符和无效位置。Qt 的常规文档布局在精确命中时按行以 `CursorOnCharacter` 取字符。按 UTF-16 位置在已排序的 `[start,end)` 中二分；明确换行若在 Qt 文档中折叠（如 CRLF），显示层须保留文档位置到原文 UTF-16 的映射。绘制和命中共享文档、宽度、字体和滚动偏移。只有命中当前 `(条目标识, 词库版本, 范围)` 才显示读音及原释义；离开、翻句、隐藏、换库立即撤下提示。草稿始终按原文显示。[Qt 文本文档访问](https://doc.qt.io/qt-6/qquicktextdocument.html) · [精确命中](https://doc.qt.io/qt-6/qabstracttextdocumentlayout.html#hitTest) · [Qt 命中字符实现](https://codebrowser.dev/qt6/qtbase/src/gui/text/qtextdocumentlayout.cpp.html#828)
- 主区与预览共用同一命中逻辑。鼠标静止时收到 `Annotated` 或文字重新排版，以当前指针和同一份显示快照重新命中；窗口隐藏或条目已经切走则撤下提示。一次鼠标移动只查当前区域所在句的跨度。[查词结果契约](05-日语分词与查词.md)

## 3. 配置字段与保存事务

根目录取 `QStandardPaths::AppLocalDataLocation`（启动时固定应用名 MyASR），用户设置文件为其下的 `settings.json`。应用程序目录只读。以下字段以点号表示 JSON 的对象层级。枚举、模型和语言由应用能力清单校验，输入密钥时使用密码控件；视图仅获取是否已配置及编辑意图。[当前用户应用目录](https://doc.qt.io/qt-6/qstandardpaths.html#StandardLocation-enum)

| JSON 字段 | 类型、默认值及校验 |
| --- | --- |
| `schemaVersion` | 首版只定义版本 1。缺版本的对象按 v1 校验，缺少的字段补默认，已识别版本内的附加字段保留。版本不支持、根对象损坏或读取失败时提示具体原因，禁止自动写回及自动云端准备。只有用户明确提交修复才写兼容文件 |
| `recognition.route`, `recognition.language` | 枚举 `local / cloudFile / cloudRealtime`，缺省 `local`。语言保存应用规范代码，缺省 `ja`；后端按模型能力表映射到实际字段和代码。控件只列该模型支持的选项，失效的组合显示具体字段与修复入口 |
| `recognition.localModelId`, `recognition.fileModelId`, `recognition.realtimeModelId` | 字符串；本地默认 `base-q5_1`，其余默认读[云端能力表](03-云端识别.md)对应路线首选项。各路线分别记忆选择，模型文件路径不写入设置 |
| `cloud.apiKey` | UTF-8 字符串，默认空。HLD 指定在同一 JSON 中直接保存。拒绝 CR/LF 和其他控制字符，避免构成无效认证头。模型下载、设置回显、日志和导出诊断均不传递密钥值 |
| `segmentation.vadEnabled`, `segmentation.endSilenceMs`, `segmentation.fixedWindowMs` | 布尔与两个整数，分别为 `true`、300（100–2000）、6000（1000–10000）。界面提供可选“按语音停顿断句（本机 VAD）”；开启时显示句末静音，关闭时显示固定时窗，两套值都保存。云端实时下明确说明：两种方式都会持续发送实际采集的默认播放设备混音，包括停顿及静音帧，可能收费；VAD 只决定提交时机，不筛选上传内容。采样与切段规则见[音频与本地识别](02-音频与本地识别.md) |
| `dictionary.csvPath` | 本地 CSV 的绝对路径，默认 `null` 表示包内词表。打开文件选择器后规范化为本地路径。用户明确恢复默认时写 `null` |
| `display.historyLimit`, `display.fontFamilies`, `display.fontSizePt` | 整数 1–50、字体族字符串数组、正数字号，建议初值 10、`["Yu Gothic UI","Meiryo","Segoe UI"]`、16 pt。界面字号范围首版取 8–72 pt，缺字使用 Qt 字体回退 |
| `display.foreground`, `display.background`, `display.backgroundOpacity`, `display.geometry` | 两个 `#RRGGBB` 色值（默认白／黑）、0–1 数值（0.78）、几何对象或 `null`。几何字段为 `screenName, leftDip, bottomGapDip, widthDip`，宽度应为有限正数。按实际工作区二次约束 |

**一次保存。** 设置页以“保存”作为唯一提交按钮，“取消”只放弃尚未提交的编辑并撤下外观预览。表单编辑基于已保存值，只向 QML 提供密钥是否已配置。用户提交发送 `SettingsEdit{id, changedFields, Keep/Set(value)/Clear}`；用户提交和几何自动保存共用单调递增的提交 id，同一提交不允许重复点击。设置窗关闭、浮窗隐藏都不撤回已提交的编辑。校验/写盘期间显示“正在保存”；成功后自动应用，转录会话重建期间显示“正在应用”。新路线未就绪时显示“已保存，等待就绪”及修复入口，不显示为已开始转录。`Clear` 在接单时生效，其他识别变更在成功回执时处理。

1. 所有设置写入共用一个文件写者，按提交顺序把**字段差异**合入最新成功的磁盘版本。几何保存只带坐标差异。仅在更换、重选同路径词表或恢复默认时用该提交 id 构造候选索引；原路径失效不会阻塞保存其他设置。校验失败即返回错误，原索引继续可用。
2. 在同目录创建 `QSaveFile`，保持直接写回退关闭。检查写入长度和 `commit()` 返回值。成功时分配单调递增的成功保存修订号，并通过同一有序收件口投递 `SettingsCommitted{id, revision, saved, candidate?}`；失败投递 `SettingsFailed{id, fieldOrIoError}`。控制器按成功提交顺序发布已保存值、外观、历史上限及候选词表，比较当前路线有效识别配置并按[会话控制](01-会话与字幕.md)自动应用变化。重复、过期回执不能覆盖较新设置或恢复已撤销密钥。磁盘提交完成和运行时发布之间若进程中断，下次启动按磁盘完整版本重新准备。[Qt 原子文件替换](https://doc.qt.io/qt-6/qsavefile.html)
3. 正常退出先封住转录和新的编辑请求。将尚未触发的几何防抖合并为最后一次坐标差异，让已受理的显式提交（含词表校验、清除密钥）完成并结清回执，最后释放文件锁。Exiting 的回执仅结算落盘与资源，不能启动路线、刷新句子或重新打开窗口。显式保存失败仍通过现有界面反馈；无自动重试循环。

| 提交或事件 | 自动应用与运行状态 |
| --- | --- |
| 保存当前路线实际使用的识别参数／替换在用密钥 | 成功后自动应用：运行中限时收尾旧会话，再按新配置准备；等待或准备中取消过期准备后重建。首版无需重启程序。目标尚未就绪则显示已保存及修复原因，不悄悄回退旧路线；历史与回看位置保留 |
| 仅保存外观、词库、历史上限或当前未使用的路线、模型和断句参数 | 外观、词库和历史上限按各自规则应用；未使用值保留供以后选用。当前有效识别配置没有变化时不重建识别会话 |
| 提交清除密钥 | 接收 `Clear` 即清除活动和待切换目标持有的凭据，立即撤销当前云路线并取消云请求，包括准备与收尾。纯本地工作可继续。将该提交 id 记为最近撤钥点，更早的回执和 `Keep` 均不能还原旧值；后续所有落盘合成以空凭据覆盖，直到用户显式提交新值。若本次写盘失败，保留本次运行的撤销效果，告知磁盘仍可能有旧值、可重试清除。仅在编辑框中删除字符再取消无副作用 |
| 活动云路线因密钥、权限或额度等待修复，保存设置 | 成功后自动应用全部已保存的有效识别设置。内存中已有凭据时，用户显式保存即使字段未改也触发一次就绪检查；自动几何保存不触发。仍缺凭据时只提示补齐。隐藏或本人桌面不可用时仅更新恢复目标，已有服务端冷却期仍须遵守 |
| 保存目标为云端或保存期间发生暂停、退出 | 保存前展示目标路线、模型、语言，以及发送默认播放设备混音至 OpenAI、可能收费的说明；实时路线注明 VAD 开关不改变上传范围。活动路线在转录时限时收尾；已隐藏、锁屏或切走用户时仅更新恢复目标。Exiting 只结算文件。保存失败保持旧路线，撤钥仍立即生效 |

首启缺少配置文件时取默认值，外观字段损坏时只回退该项。单实例在每用户数据目录保持一个 `CreateFileW` 独占句柄（shareMode=0），关停时持有到文件工作结束。已有锁文件仅需打开，首次才需创建。共享冲突表示已有实例占用，提示后退出；目录权限等错误显示真实原因，设置仍可打开。取得独占句柄后，配置和已安装资源可读即可按活动配置运行，写入失败只影响相应的保存或安装事务。未能取得句柄时等待修复，避免第二个实例同时启动或写入。[Windows 文件共享语义](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilew)

## 4. 模型清单、安装和租用

应用内置只读目录项 `ModelSpec{id, filename, revision, bytes, sha256, multilingual}`。首版使用以下多语 GGML 权重，固定仓库 `ggerganov/whisper.cpp` 和修订号 `f281eb45af861ab5e5297d23694b7d46e090c02c`。下载 GET 路径为该仓库下的 `resolve/<revision>/ggml-<id>.bin`。下列摘要来自该修订的 Git LFS 指针；校验输入为下载文件的全部二进制字节。

| id | 字节 | SHA-256 |
| --- | ---: | --- |
| `tiny-q5_1` | 32,152,673 | `818710568da3ca15689e31a743197b520007872ff9576237bda97bd1b469c3d7` [上游指针](https://huggingface.co/ggerganov/whisper.cpp/raw/f281eb45af861ab5e5297d23694b7d46e090c02c/ggml-tiny-q5_1.bin) |
| `base-q5_1` | 59,707,625 | `422f1ae452ade6f30a004d7e5c6a43195e4433bc370bf23fac9cc591f01a8898` [上游指针](https://huggingface.co/ggerganov/whisper.cpp/raw/f281eb45af861ab5e5297d23694b7d46e090c02c/ggml-base-q5_1.bin) |
| `small-q5_1` | 190,085,487 | `ae85e4a935d7a567bd102fe55afc16bb595bdb618e11b2fc7591bc08120411bb` [上游指针](https://huggingface.co/ggerganov/whisper.cpp/raw/f281eb45af861ab5e5297d23694b7d46e090c02c/ggml-small-q5_1.bin) |

- **下载。** 用户点击已知 id 后，`ModelStore.install(id)` 创建唯一任务号，在用户目录的 `models/<id>/<随机安装号>/` 中新建临时文件。每次允许一个下载任务，重复点击展示原任务。WinHTTP 项目共用的异步读取器按 64 KiB 起步分块写盘并更新 SHA-256，上一块消费完再读。GET 可跟随 HTTPS 链接跳转（建议上限 5 次）；保持证书与主机校验，使用独立无 OpenAI 凭据的请求。预查空间，处理写盘中途不足；实收超过清单上限立即失败，EOF 校验确切字节与 SHA。进度按实际写入／预期总量，建议每秒最多更新 UI 10 次。取消后关闭本次子请求、等待最终回调、关闭文件并清理其唯一临时目录；重复取消为幂等。隐藏浮窗、锁屏或切走用户只暂停识别，用户已发起的模型下载可继续；安装完成也须经同一桌面可用性检查才可启动转录。
- **发布与取消。** ModelStore 串行接收取消、删除、发布和租约变动。校验通过后进入短暂的发布阶段，在同卷完成关闭与改名，再原子替换 `models/installed.json`（id、安装号、revision、sha256）。索引提交成功才报告已安装。取消先于发布则丢弃本次候选，进入发布后以本次索引提交结果完成，迟到的取消不得删除已发布文件。退出等正在提交的发布返回。重装失败保留旧记录；成功后清理旧安装须等旧租约归还。应用重启仅信任可解析且匹配清单的记录，索引损坏时提示修复，不把未知目录当作可删除残留。所有访问和清理限定于自管根目录内校验过的 id 和安装号，不跟随指向目录外的重解析点。
- **加载。** 设置页列出全部内置型号，读取安装记录并检查文件存在及长度。准备本地路线时调用 `acquire(run, id)`，由 ModelStore 预留本次安装、打开允许共享读且禁止写入和删除的句柄，在同一句柄上核对长度和 SHA。校验至加载期间复用这一次校验，成功返回带 run 的 `ModelLease`，失败返回 Missing、Damaged 或 IoError。若 run 已失效，直接归还预留或租约。仅当前 run 的本地适配器可使用租约，通过句柄回绕到文件起点后读取权重，支持 Unicode 用户目录。安装成功通知只触发重新检查，模型加载完成后才能报告路线 Ready。云路线独立于 acquire。
- **删除。** 控制器拒绝删除活动本地型号。ModelStore 还核对同型号下载任务、加载预留及未归还租约，任何一项仍占用则报告忙。允许删除时先原子提交移除记录的索引，再清理对应安装文件。清理失败报告残留，索引写失败保留旧状态。若当前使用云路线而保存的本地备选型号被删除，该型号显示“待下载”，当前云转录不受影响。

## 5. x64 Release 目录包与验收

以 MSVC、Windows SDK、CMake 生成同一 x64 Release 包。CMake install 将 `MyASR.exe`、whisper.cpp/ggml CPU 产物、原生 MeCab 及其依赖安装到可解析位置；静态链接的产物无需单独复制 DLL。对已安装 exe 运行 `windeployqt --release --qmldir <工程QML目录> <stage>/MyASR.exe` 收集 Qt Core/Gui/Qml/Quick、Windows 平台插件及实际用到的 QML 模块（控件固定一种样式）。目录另含 `resources/vad/` 的相容检测权重、`resources/unidic/` 的完整编译词典及配置、`resources/vocabulary.csv` 和第三方许可/来源说明。资源按 exe 绝对目录定位，模型索引和 JSON 写用户目录。记录工具链版本、Qt 具体补丁、whisper.cpp tag、MeCab 与 unidic-lite 版本、各资源来源/修订及摘要。部署时按所用 Qt/MSVC 发行方式附带或安装对应可再分发运行库，干净系统上验证。Qt 工具不会替应用收齐外部词典、权重或任意第三方运行库。[Qt Windows 部署说明](https://doc.qt.io/qt-6/windows-deployment.html) · [Windows 图形后端](https://doc.qt.io/qt-6/windows-graphics.html)

随包 VAD 使用与 whisper.cpp v1.9.6 配对的 `ggml-silero-v6.2.0.bin`，并在打包时核对大小 885,098 字节、SHA-256 `2aa269b785eeb53a82983a20501ddf7c1d9c48e33ab63a41391ac6c9f7fb6987`。用户首次选择云端分段或实时时即可使用此权重。[上游下载清单](https://github.com/ggml-org/whisper.cpp/blob/v1.9.6/models/download-vad-model.sh) · [固定权重提交与摘要](https://huggingface.co/ggml-org/whisper-vad/commit/9ffd54a1e1ee413ddf265af9913beaf518d1639b)

| 验收场景 | 输入与判定 |
| --- | --- |
| 非激活交互 | 前台编辑器持续接收键盘。显示浮窗、更新字幕、点箭头、悬停查词，检查前台 HWND 仍为编辑器，点击确实翻页。设置窗口通过显式命令激活。通过系统托盘键盘操作成功完成回看 |
| 命中与长句 | 使用 `猫𠮷\r\n学校です`、带组合字符的词和带 `<b>` 字面文本；拉窄产生软换行，滚动回看。命中左右半字均得同一词；行尾空白、草稿、未命中词和上一词库结果均不弹提示 |
| 显隐与桌面变化 | 隐藏时打开设置、重启 Explorer、接入新的默认播放设备、完成下载。Tray 重建，浮窗仍暂停，零新音频发送。重新显示后恢复一次，双屏 100%/150% DPI 互拖、拔屏后导航仍在工作区内 |
| Windows 锁屏、切走用户与返回 | 在 Windows 11 上分别选本地、云端分段、云端实时，显示浮窗并回看同一已定稿句。先用 Win+L 锁屏，再另测切到另一账户并解锁。在本应用收到离开通知后，已接纳源帧数和新音频发送次数均不再增加，旧代回包不入史。回到本人已解锁桌面后，历史和游标保留；路线就绪仅启动一次新代，仅处理恢复后的声音。原先隐藏时重复操作，解锁后仍隐藏且零启动。云测试可接记录调用的假传输 |
| 初始状态与唤醒 | 用平台替身在启动时返回已锁或查询失败，先送路线 Ready，再送锁定状态下的系统恢复；仍为零采集、零音频发送。随后返回已解锁状态并重复连接/解锁通知，仅在原意图显示且就绪时恢复一次 |
| 配置一致性 | 运行 A 时保存云 B，成功后自动限时收尾 A 并准备 B，无需重启程序；B 不就绪时显示原因且不回退 A。只改外观或未使用路线设置不重启当前识别。并发触发几何保存，最终模型、密钥和坐标均符合最后一次各自成功编辑；注入临时写入／commit 错误，验证旧 JSON 完整，清除活动密钥即便写失败本次运行也不再发送 |
| 保存中隐藏或退出 | 挂起识别设置的文件提交。先隐藏后放行，目标就绪时仍是零新采集/发送；先退出后放行，磁盘保存目标、当前进程只收尾。待应用云目标持有旧密钥时提交 Clear，再放行旧回执和几何写入，确认活动、待应用目标和配置新写入均不会恢复旧值 |
| 实时断句与上传说明 | 设置页在 VAD 开启和关闭时均显示混音、停顿和静音帧会持续上传并可能收费；只暴露当前适用的断句参数。用假传输验证保存开关后自动重建识别会话，暂停时只更新恢复目标；无中断、无过载时两种方式发送的实际音频范围相同，断句和发送时序可不同 |
| 模型故障注入 | 测试下载前取消、写盘中断、校验错、提交索引前后进程中止、模型在用时删除。重启只列已提交且核验的安装；手拷有效权重无安装记录也不可选。使用中文用户名路径加载，空闲型号可删，在用型号等上下文释放后可删 |
| 安装、租用和取消相撞 | 分别在发布前和索引提交后取消重装，只能得到旧版本或已提交的新版本。校验期间切换并请求删除，过期 acquire 归还后才允许删闲置型号。截断索引后启动，应给出修复原因并保留未知文件 |
| 干净机冒烟 | Windows 11 x64（无 Qt、Python、开发工具及 Whisper 权重），从含空格与非 ASCII 的只读目录启动。浮窗、托盘和设置可用，缺权重有下载入口。用已知日语定稿样例验证包内分词/查词；云路线不下载 Whisper 即可准备（协议用本地假传输验证）。安装一个模型后离线识别。D3D11 与软件渲染场景均应看清文字并能操作，结束后没有仍在运行的子进程或写入程序目录的用户数据 |

先用假快照完成托盘、非激活和 DPI 命中小样，再接设置存储并验证保存/切换竞态。安装事务与引擎租约联通后，在干净机组合验收。焦点、DPI、Explorer 重启、WinHTTP 下载取消及可再分发组件须以 Windows 实机或虚拟机验收，本文件提供设计与判据。
