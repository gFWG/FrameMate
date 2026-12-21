# 接入现有架构

[产品决定](README.md) · [图像处理](pipeline.md) · [实现与实测](T3-T6.md)

采用一个桌面模式开关、一个 OCR 浮窗、一条逐行选择性识别与修补路径。保留现有音频会话、设置写入者和日语查词服务。生产路径与可重复验证见 [T3–T6](T3-T6.md)。

## 1. 模式互斥放在桌面组合层

[AppComposition](../../src/desktop/AppComposition.cpp) 持有 [OcrController](../../src/desktop/OcrController.cpp)，由它和 [GameCapture](../../src/ocr/GameCapture.cpp) 跟踪 `mode`、当前目标、框选范围、`paused` 和 `showContent`。`mode` 决定运行哪种功能，`paused` 决定是否捕获，`showContent` 只影响所绘内容。避免把三者合为一个显示开关。

| 事件 | 处理顺序 |
| --- | --- |
| 启动 | [AppRuntime::start](../../src/desktop/AppRuntime.cpp) 现有路径先 `start(false)` 再 `settings_.load()`。[SessionController](../../src/core/SessionController.h) 初始可见。生产路径在初始化托盘和加载设置前先置 `Visibility{false}`，延迟显示语音浮窗。模式和设置均已确认才允许语音启动。OCR 启动只打开工作台待选页。旧配置没有模式时沿用语音，损坏或未知模式先停用并提示修复 |
| 语音 → OCR | 先阻止语音重新显示，发 `Visibility{false}`，复用 [pause 和 revoke](../../src/core/SessionController.cpp) 停旧输入。界面立即切换。等待 `outstandingOwners == 0` 再开始窗口捕获。已有语音历史保持原生命周期 |
| OCR → 语音 | 清除 OCR 窗口、词卡、目标和当前任务准入，等后台实际返回。仅当最后一次选择仍是语音时发 `Visibility{true}`，让原控制器按已保存路线、桌面状态和权限启动 |
| 快速切换、目标关闭或故障 | 只响应最新选择。故障留在 OCR。目标关闭和旧异步回执都无权改变模式 |

保持 `core::Route` 的三条语音路线，不给 OCR 伪造 `TurnKey` 或 `Final`。更新 `AppComposition::apply` 的浮窗显示判断，覆盖托盘命令、旧菜单、桌面解锁和设置回执等入口。测试替身的默认启动方式应保持兼容。

## 2. 最少的新增职责

```text
AppComposition（GUI，模式和目标）
    ├─ 语音 → 原 SessionController → 原 OverlayWindow
    └─ OCR  → WgcCapture → 最新帧与变化判断 → 单个推理线程
                 ↑                                ↓
             目标几何                 整句结果 → OcrOverlayWindow
                                                    ↕
                                          现有分词与词卡
```

| 位置 | 职责 |
| --- | --- |
| `src/desktop/` | 在组合层接入一个轻量 OCR 状态对象。跟踪目标与标定、控制显隐和暂停、校验回执。`OcrOverlayWindow` 固定在框选区。`OcrLayout` 按物理像素绘制，`OcrSurface.qml` 提供专用菜单和共享词卡 |
| `src/ocr/` | `WgcCapture` 独占 D3D11 上下文，在捕获线程输出自有 ROI 像素。`StrokeChange` 在 GUI 接收最新帧时做轻量变化判断。推理线程通过独立 DLL 串行完成 Small 检测、各行识别和当前帧背景修补 |
| `src/resources/` | 扩展设置编解码、校验、打包资源检查及 [OcrLogStore](../../src/resources/OcrLogStore.cpp) 隐私合规日志存储。生产日志不记录 OCR 图像、窗口标题、屏幕坐标或原文 |

[RuntimeOptions](../../src/desktop/AppRuntime.h) 用于语音与桌面环境替身。OCR 回放单独控制 `SentenceGate` 的时间，端到端测试使用真实 WGC 和模型。`myasr_ocr_engine.dll` 按应用目录的绝对路径延迟加载，隔离 ONNX Runtime 和 OpenCV 的导入依赖。

### 线程交接

- 新会话和手动刷新递增 `run`，每次提交 OCR 时递增 `revision`。区域、窗口或运行条件失效时停止旧会话，纯平移只改浮窗原点。帧变化只更新识别时间，定时器可处理不再送帧的尾帧。
- OCR 和背景修补串行共用工作线程，只保留一个在途任务与一份最新帧。GUI 核对任务票据、页面序号和原字匹配情况。撤字和替换对白递增页面序号，同文更新贴片保留序号。分词回执另核对词库版本。结束和释放回执必须可靠送达。
- `showContent=false` 时仍接收当前句、完成分词并保留可显示结果，仅禁止绘制和查词命中。点击恢复时只显示版本仍匹配的内容。换句清空旧结果，不改变 `showContent`。新选窗口并成功框选后默认显示内容。
- 订阅 [DesktopAvailability](../../src/desktop/DesktopAvailability.cpp) 已转交的桌面、休眠和恢复事件。暂停先撤销准入、隐藏窗口并清当前画面。释放 WGC 订阅和帧池，在途推理返回后丢弃结果。恢复时重新核验目标并从新帧开始。
- `AppComposition::exiting` 同时触发 OCR 停止。`checkFinished()` 增加 OCR 完成条件，工作线程实际返回后唤起复查。不要覆盖 [SettingsStore](../../src/resources/SettingsStore.cpp) 已占用的 `setCanFinish`。原 `finishBeforeDestruction()` 和最终清理顺序继续有效。

## 3. 工作台、浮窗与查词

[Workbench.qml](../../src/desktop/qml/workbench/Workbench.qml) 提供语音字幕、窗口 OCR、日语查词及独立日志四页。语音历史只在浮窗回看。浏览页面不改变识别会话。在「窗口 OCR」页点击「开始」后，工作台最小化，此时点击目标窗口并直接拖框。Esc 或右键取消时不自动恢复语音。两种模式共享查词设置，分别保存排版、配色和效果；「日志」页独立展示和清理 OCR 诊断记录，不参与设置草稿。

[CaptionSurface.qml](../../src/desktop/qml/CaptionSurface.qml) 有拖动、调宽和回看逻辑。只提取可共用的词卡内容和菜单交互，OCR 不实例化这些手柄或历史区域。沿用 [OverlayWindow](../../src/desktop/OverlayWindow.cpp) 的非激活行为、延迟关闭、移入词卡和滚动。菜单项的建议见[首页](README.md)。弹出自己的菜单不应误判成切出游戏，打开工作台则按失焦处理。

1. [LexiconWorker](../../src/lexicon/LexiconWorker.cpp) 目前忙时直接返回，按历史 ID 完成。以 `analyzeText` 提供“原文 + 只读索引 → Analysis”异步入口，保留语音包装。OCR 模式暂停 `pumpLexicon` 挑选新历史任务，旧任务正常结算。空闲后按当前句行序分词，若已换句直接跳到最新句。无需两套分词器。
2. [DesktopViewModel::wordAt](../../src/desktop/DesktopViewModel.cpp) 有历史 ID 和主副字幕限制。抽取按原文、`WordSpan` 和索引取词条、画点状下划线的公共逻辑。语音保留原准入检查。语音光标和鼠标经 [WordHitTest](../../src/desktop/WordHitTest.cpp) 映射回原文。OCR 每行保留 [OcrLayout](../../src/desktop/OcrLayout.cpp) 的 `QTextLayout`，按实际字体、缩放与偏移命中 UTF-16 位置，沿用现有词卡字号和释义。词表切换先清旧标注再重标，词典不可用时仍能显示日文。
3. 点击优先级为控件和词卡、文字、浮窗空白。用文档命中判断是不是文字，不能把“没查到词”当作空白。看原画时关闭所有内容命中，整框左键恢复，右键菜单仍有效。切换显隐只改内容层，保留窗口和鼠标接收。实际透明命中的风险先按[实验要求](pipeline.md)验证。

## 4. 模式与文字样式

下例节选了与 OCR 和查词相关的设置。选字体时写入一个字体名，缺字时由系统回退。

```json
{
    "schemaVersion": 2,
    "display": { "mode": "ocr", "lookupUnderline": true },
    "ocr": {
        "fontFamilies": ["Yu Gothic UI"],
        "fontSizePt": 20,
        "fontWeight": 600,
        "letterSpacing": 0,
        "foreground": "#F7FAF6",
        "outlineWidth": 0,
        "shadow": true
    }
}
```

扩展 [SettingsCodec](../../src/resources/SettingsCodec.cpp) 的默认值、读取、`fields` 和 `valid`。复用字体、8–72 pt、`#RRGGBB` 校验。只影响展示的字段不进入语音 `effective()`。模式用现有单写者单独提交字段，仿照 `saveGeometry` 使用非表单提交，避免 `saved()` 重置未保存的草稿或顺带保存密钥。样式继续用保存栏。写入失败保持当次选择并提示保存失败。切换页面保留全部草稿，点击「保存更改」后统一提交所有页面的字段及密钥操作。

只在本次绑定中保留 HWND、进程身份、标定时的客户区相对矩形、基准尺寸和显隐意图。重新选窗、退出或切回语音后清除。无按游戏档案、截图文件、OCR 历史或模型安装索引。
