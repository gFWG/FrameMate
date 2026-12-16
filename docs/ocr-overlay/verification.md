# 首版验收清单

[产品决定](README.md) · [任务顺序](roadmap.md) · [现有构建与验证](../verification/windows-x64/README.md)

本页是验收计划，表中的测试名为建议名。实际执行项、注册名称与环境限制见 [T0–T2](T0-T2.md) 和 [T3–T6](T3-T6.md)。真实桌面用例会移动鼠标和改变前台窗口，需要显式配置 `-DMYASR_OCR_NATIVE_TESTS=ON`。

## 1. 用例与通过条件

| ID 和建议测试名 | 输入与操作 | 通过条件 |
| --- | --- | --- |
| U1 · `desktop.ocr_transparent_click` | 外部进程作游戏，先点框内空白，再点完全透明的同一位置，右击，框外点击，键盘推进。重复 20 轮，覆盖框角和行间 | 每轮浮窗恰好隐藏和恢复各一次。框内点击传给游戏为零。右键在两种状态均可开菜单。框外点击和键盘到达游戏，焦点不被浮窗抢走。暂停后框内点击归游戏 |
| U2 · `desktop.ocr_lookup` | 悬停标记词，移入卡片滚动，点普通文字、刷新和菜单图标，改字号、换词表、翻页 | 命中实际文字，支持空格和代理对。词卡可读长释义。文字和控件点击不切显隐。画面不变时点击刷新也会重新识别并重绘。旧卡和过期标注立即清除，无历史、拖动或调宽控件 |
| M1 · `ocr.model.reference` | 对照四个固定文件、生成字表、模型形状和日文已知输出。覆盖重复假名、空格、标点和空结果 | 摘要、字符顺序和索引一致。逐行对照框、文本、分数，记录差异。模拟坏权重、非有限数、错误维度时拒绝结果 |
| S1 · `ocr.sentence.stability` | 人工时钟在 0、100、200 ms 依次添字，此后不再送帧。稳定延迟固定 250 ms，随后观察静帧 60 s | 449 ms 前无推理，450 ms 触发一次整框检测、按行识别。静止期间无重复推理。改变第二行同样重做整句。轻微动画不导致持续重识别 |
| S2 · `ocr.sentence.stale`、`ocr.sentence.refresh` | 推理期间连续变化、手动刷新、停用和重启。另测看原画期间翻页再恢复 | 背景变化保留在途请求，已到期任务不再推迟。停止、重启和手动刷新使旧任务失效。透明状态保持且仍识别 |
| S3 · `ocr.sentence.motion`、`ocr.sentence.dialogue` | 约 65 ms 一帧，持续变化后恢复静止。移动小块，轻微移动原字，移除第二行，切换标点，连续漏识别。另用[视频回放](motion.md)检查 | 动态期间约 500 ms 提交一次，静止后停止轮询。同文保持排版和词卡，少量差异复核，原字明确消失即撤页 |
| W1 · `ocr.window.geometry` | 框选、取消重框、移动、同宽高比缩放、改变宽高比、负坐标副屏、100/125/150/200% 缩放 | [算例](pipeline.md)可逆。标记对齐稳定后建议误差不超过 2 个物理像素。单纯移动不触发推理，不能定位时撤窗并提示重框 |
| W2 · `ocr.window.lifecycle` | 切出、遮挡、最小化、锁屏、手动暂停、恢复、目标销毁和同名重开。给浮窗加源图没有的颜色标记 | 只捕获已选窗口，源 ROI 无浮窗标记。离开时无输入遮挡。仅回到有效原窗口自动恢复，手动暂停除外。目标销毁停在 OCR 待选页 |
| V1 · `ocr.render.fit` | 原图与 A/B 同源对照，检查长行末尾、半透明背景、立绘、阴影、字号改变和同文换景 | 出具[并列图和局部裁图](pipeline.md)。原行数、行首和统一缩放正确。B 无上一场景贴片。记录双字、模糊与残影供用户选择。最终包只复测被选效果 |
| V2 · `ocr.render.font_sizing`、`ocr.replay.measure` | [锁定字号实测](font-sizing.md)。切换行数和句长，模拟低估、单次异常、连续大字、刷新失败、背景与标注重绘、字体与 DPI 变化 | 锁定后只允许连续有效证据向上纠偏，手动刷新可双向重估。排不下时不显示残缺图层或保留旧命中。重框、换窗与等尺寸跨屏另由 `ocr.capture.native` 检查 |
| A1 · `integration.ocr_startup` | 以 OCR 模式和有效云端语音配置冷启，模拟桌面先就绪。再测切出、解锁、目标关闭、模型损坏 | 全程无音频端点准备、采集、语音上传或 OCR 下载。未选目标不捕获。显式切回语音才恢复原配置 |
| A2 · `integration.ocr_exclusive` | 三条语音路线分别切到 OCR，延迟释放。反向快速切换，在捕获、推理、分词和保存途中退出 | 旧资源归还前新采集不启动。最后一次选择生效。旧回执不串入新模式，退出后无泄漏和悬空回调 |
| A3 · `resources.ocr_preferences` | v1/v2 配置、设置损坏、模式保存失败、语音草稿、几何自动保存和词表切换交错 | 仅新增模式与全局样式，重启不保留窗口或矩形。不覆盖其他设置、不误存密钥。坏配置不意外启动语音 |
| R1 · `package.ocr_offline` | 将 Release 安装到空目录，以新用户目录断网试用。另在副本中缺少权重或运行库、PATH 含旧 DLL | 正常包无需下载即可完成已知图片推理。损坏包报告 OCR 不可用，语音入口仍可用。新增文件摘要、许可及安装清单一致 |
| R2 · `ocr.replay.measure` | Release 回放固定日文对白、连续换页和静止画面。对照语音模式原有测试 | 记录实际模型调用、丢旧数量、内存、CPU、包增量及延迟。无积压，诊断无标题、图像和对白，语音回归无新增失败 |

## 2. 测试落点和证据

- `tests/ocr/` 放纯逻辑、离线模型和可重复图片。扩展 [DesktopReplay](../../tests/desktop/DesktopReplay.cpp)、[AnnotationReplay](../../tests/lexicon/AnnotationReplay.cpp)、[AppScenarios](../../tests/integration/AppScenarios.cpp) 和 [SettingsTransaction](../../tests/resources/SettingsTransaction.cpp)。真实窗口辅助程序只供测试。Qt 进程内合成点击不能证明外部窗口收不到点击。
- Windows 10/11 x64 目标分别记录系统版本、缩放、单双屏和显卡。D3D11 和软件渲染各测 U1、W1、W2。未取得对应环境或真实样图时明确列为未测。
- 延迟从末字稳定的首帧时间到匹配句首次 `frameSwapped`，单列约 250 ms 等待、推理和排版时间。另测换字到撤旧耗时。报告样本量、p50/p95、整句退让数及漏更新数，禁止只统计成功显示的句子。视觉效果以用户选择和实际对比图为准。

## 3. 执行命令

按[Windows 构建指南](../verification/windows-x64/README.md)准备开发环境和依赖。新增非包用例统一加 `ocr` 和所属模块标签，发布检查用 `package`。下列命令供用例注册后执行。发布前用空暂存目录，变更路径时同步设置 `MYASR_PACKAGE_STAGE`。

```powershell
cmake --build --preset win-debug
ctest --preset win-debug -L '^ocr$' --no-tests=error --output-on-failure
ctest --preset win-debug -LE '^package$' --output-on-failure
cmake --build --preset win-release
cmake --install out/build/win-x64 --config Release --prefix out/stage
ctest --preset win-release -L '^package$' --no-tests=error --output-on-failure
```

记录实际版本、命令、通过数、失败数、跳过项和证据路径。生产环境不保存用户截图，演示和回放优先用自制游戏测试窗。
