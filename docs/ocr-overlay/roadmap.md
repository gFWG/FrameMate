# Codex 执行路线图

[已确认的交互](README.md) · [代码接入](architecture.md) · [算法和视觉实验](pipeline.md) · [模型清单](research.md) · [回归用例](verification.md)

**2026-12-12 已选 B，T0–T6 实现已落地。** [T0–T2 实验结果](T0-T2.md)记录真实输入与八组对比图，[T3–T6 实现与验证](T3-T6.md)列出正式路径、验证范围和未测环境。下文保留按阶段执行的原始任务。

## 执行约定

- 每次开始先读根目录 [AGENTS.md](../../AGENTS.md)，检查 `git status --short` 和目标文件当前实现。下表是任务顺序。确认已有改动和测试状态后从首个未完成项继续。保持用户文件和原词表字节不变。
- 每项先写能暴露该问题的用例，再补实现。沿用 `win-x64`、`win-debug`、`win-release`、Qt Test 和现有集成夹具。注册带点的 CTest 名及模块标签。每项运行相关测试，提交完整功能前跑[全部验证](verification.md)。
- 交接只需记录任务号、变更文件、实际执行的命令与结果、证据路径、剩余失败及下一项。没有设备或权重时继续离线替身测试，实机项明确标为未测。不更新无关代码，不把截图、模型缓存和构建产物写入源码目录。

## T0　外部游戏测试窗和透明点击

**起点**　[OverlayWindow.cpp](../../src/desktop/OverlayWindow.cpp)、[DesktopReplay.cpp](../../tests/desktop/DesktopReplay.cpp)、[CMakeLists.txt](../../CMakeLists.txt)。

1. 在 `tests/desktop/` 做仅测试用的独立进程窗口，绘制角标、可切换日文和半透明对白框，记录收到的点击与键盘输入。不要安装此可执行文件。
2. 在其上放最小非激活浮窗，以固定假文字验证空白左键隐藏、透明左键恢复和右键菜单。先试 Qt 原路径，只有漏点才试备用输入面。
3. 跑 `U1`，提交两种渲染后端的事件计数和焦点结果。失败时保留可复现用例并继续 T1、T2，不能将鼠标穿透当作降级方案。

## T1　固定模型和整句回放

**起点**　[资源部署](../../cmake/DeployWindows.cmake)、[固定清单](research.md)、拟新增 `src/ocr/` 和 `tests/ocr/`。

1. 配置本地依赖和固定模型校验。实现单张 ROI → det → 原图裁行 → rec → CTC → 整句判定。输出只含行框、原文、分数与拒绝原因。
2. 用自制输入和人工时钟完成整框稳定判断、失效、同版不重试和旧结果拒绝。先不接工作台。
3. 跑 `M1、S1、S2`。能离线复现短句、长句、两行、低分及翻页晚回调，供 T2 直接使用。

## T2　只做一次的视觉选择

**依赖 T1。** 按[对比要求](pipeline.md)渲染同一组「原画 / 透明底加粗 / 当前帧修补」图，运行 `V1`。用原尺寸裁图展示长行末尾、描边及场景轮廓。输出到 `out/ocr-compare/`，附字体、实测字号、场景来源和耗时。

**用户决定采用 B。** 正式引擎只做当前帧局部修补和原位重绘。透明底直接加粗的 A 对照项留在开发测试程序中，不安装。

## T3　切换模式和保存设置

**起点**　[AppRuntime](../../src/desktop/AppRuntime.cpp)、[AppComposition](../../src/desktop/AppComposition.cpp)、[SettingsStore](../../src/resources/SettingsStore.cpp)、[Workbench.qml](../../src/desktop/qml/workbench/Workbench.qml)、[TrayIcon](../../src/desktop/TrayIcon.cpp)。

用替身捕获与推理接入互斥模式，先修正启动顺序，再接工作台切换、模式保存和全局样式。OCR 隐藏语音历史与设置，保留查词。运行 `A1、A2、A3`，重点看恢复 OCR 时音频端点和云请求均为零，以及切换不提交隐藏页草稿。

## T4　真实窗口、标定和换句

**依赖 T1、T3。** 复用 T0 测试窗。先实现单目标选择和游戏内拖框，验证角标、裁剪和重框取消。再用 WGC 最新 ROI 替换测试图片，接入整句稳定处理。验证移动、缩放、切出恢复、手动暂停、关窗、同名重开与锁屏。

跑 `W1、W2、S1、S2`。验收以捕获到的像素及事件记录为准，窗口移动不应重新识别。真实目标不满足条件时撤浮窗并给出恢复入口。

## T5　只接入选定效果和现有查词

**依赖 T0 通过、T2 已选、T4 完成。** 先交付原行首、统一缩小、整句退让。再从 [CaptionSurface.qml](../../src/desktop/qml/CaptionSurface.qml) 和 [DesktopViewModel.cpp](../../src/desktop/DesktopViewModel.cpp) 提取查词部件，接入真实排版命中、词卡和菜单。对真实绘制窗口重新跑 `U1、U2、V1、S2`，回归原语音浮窗交互。

## T6　离线包与最终验收

按[验收清单](verification.md)完成 `R1、R2`。同步 [VerifyStage.cmake](../../tests/package/VerifyStage.cmake)、[PackageCheck.cpp](../../src/desktop/PackageCheck.cpp)、[第三方说明](../../resources/THIRD_PARTY.md)和构建指南。检查新增资源白名单、无网络启动、缺依赖退让、退出及两种渲染后端。

最后提交实测记录、已选效果截图、失败与跳过项、支持范围及用户操作说明。只有实际功能落地后才把[现有运行时文档](../README.md)和[使用指南](../../README.md)改为已支持。
