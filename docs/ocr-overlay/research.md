# 实现依据与固定模型

[产品决定](README.md) · [图像处理](pipeline.md) · [验收清单](verification.md)

2026-12-12 用 Context7 检索 PaddleOCR、Microsoft Learn 和 OpenCV，以下引用上游文档及实际文件核验结果。当前仓库的构建基线见 [Windows x64 指南](../verification/windows-x64/README.md)。

## 1. 窗口与输入

- [CreateForWindow](https://learn.microsoft.com/en-us/windows/win32/api/windows.graphics.capture.interop/nf-windows-graphics-capture-interop-igraphicscaptureiteminterop-createforwindow) 从 Windows 10 1903 起可用。先探测能力，实际兼容性按实机结果声明。只接受选中的顶层窗口，不以整屏裁剪兜底。监听 [Closed](https://learn.microsoft.com/en-us/uwp/api/windows.graphics.capture.graphicscaptureitem.closed?view=winrt-26100)，不能只靠 [IsWindow](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-iswindow) 判断句柄没有复用。
- [自由线程帧池](https://learn.microsoft.com/en-us/uwp/api/windows.graphics.capture.direct3d11captureframepool.createfreethreaded?view=winrt-26100) 从内部线程通知。按[帧生命周期与有效尺寸](https://learn.microsoft.com/en-us/windows/apps/develop/media-authoring-processing/screen-capture)先复制后归还。遵守 [D3D11 即时上下文单线程约束](https://learn.microsoft.com/en-us/windows/win32/direct3d11/overviews-direct3d-11-render-multi-thread-intro)。[光标捕获开关](https://learn.microsoft.com/en-us/uwp/api/windows.graphics.capture.graphicscapturesession.iscursorcaptureenabled?view=winrt-26100) 可用时关闭。
- [GetWindowRect](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getwindowrect) 可能含不可见边框并受 DPI 虚拟化影响。结合 [ClientToScreen](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-clienttoscreen) 与 [Qt 6.8 高 DPI 坐标](https://doc.qt.io/qt-6.8/highdpi.html)做四角实测。
- [Windows 分层窗口命中规则](https://learn.microsoft.com/en-us/windows/win32/winmsg/window-features)指出零 alpha 像素可能直接漏点。[MA_NOACTIVATE](https://learn.microsoft.com/en-us/windows/win32/inputdev/wm-mouseactivate) 只解决点击时避免激活。[微软关于合成窗口与整窗命中的示例](https://learn.microsoft.com/en-us/archive/msdn-magazine/2014/june/windows-with-c-high-performance-window-layering-using-the-windows-composition-engine)提供备用实验思路，尚未验证与本项目两个 Qt 后端的组合。
- [Qt 文档命中](https://doc.qt.io/qt-6.8/qabstracttextdocumentlayout.html#hitTest)提供排版位置，对应现有的 UTF-16 查词区间。[OpenCV 4.x inpaint](https://docs.opencv.org/4.x/d7/d8b/group__photo__inpaint.html) 可用 BGR8 图像和 8 位单通道非零掩码做局部估计，不能保证恢复完全被遮住的背景。

## 2. PP-OCRv6 Small 固定输入

2026-12-12 通过 PaddlePaddle 的 [det 文件清单](https://huggingface.co/PaddlePaddle/PP-OCRv6_small_det_onnx/tree/28fe5895c24fd108c19eb3e8479f4ab385fbfc62)和 [rec 文件清单](https://huggingface.co/PaddlePaddle/PP-OCRv6_small_rec_onnx/tree/b8f84f0b80c529de40b4fbb3544b84fa7233a513)获取修订，逐文件在内存读取原始字节并计算 SHA-256。两个 ONNX 均与仓库元数据中的 SHA-256 一致。首版固定这组修订，发布前仍需核查再分发许可和干净机运行。

| 角色与上游文件 | 字节 | SHA-256 |
| --- | ---: | --- |
| [det ONNX](https://huggingface.co/PaddlePaddle/PP-OCRv6_small_det_onnx/blob/28fe5895c24fd108c19eb3e8479f4ab385fbfc62/inference.onnx) | 9,880,512 | `d73e0058b7a8086bbd57f3d10b8bcd4ff95363f67e06e2762b5e814fe9c9410e` |
| [det 配置](https://huggingface.co/PaddlePaddle/PP-OCRv6_small_det_onnx/blob/28fe5895c24fd108c19eb3e8479f4ab385fbfc62/inference.yml) | 885 | `193f435274bf9f0b5f71a929bbfbcf148282df7e633b34e7c373e8f44741b516` |
| [rec ONNX](https://huggingface.co/PaddlePaddle/PP-OCRv6_small_rec_onnx/blob/b8f84f0b80c529de40b4fbb3544b84fa7233a513/inference.onnx) | 21,159,378 | `5435fd747c9e0efe15a96d0b378d5bd157e9492ed8fd80edf08f30d02fa24634` |
| [rec 配置](https://huggingface.co/PaddlePaddle/PP-OCRv6_small_rec_onnx/blob/b8f84f0b80c529de40b4fbb3544b84fa7233a513/inference.yml) | 150,579 | `ab078671bb49f06228eadccd34f1bb501e157f7a047095ffb943ba81512c77d1` |

两份权重合计 31,039,890 字节，约 29.60 MiB，不含运行库、缓存或解压后的工作集。复查时在对应仓库的 `resolve/<完整修订>/` 下取文件，保持原始换行，验证长度和摘要。按 [ONNX 模式定义](https://github.com/onnx/onnx/blob/main/onnx/onnx.proto)读取 `ModelProto.graph` 的输入、输出、最后的运算及 `opset_import`。本次只解析结构，未执行模型。

| 项 | 检测 | 识别 |
| --- | --- | --- |
| IR / 默认 opset | 10 / 14 | 6 / 11 |
| 输入 `x`，float32 | `[N,3,H,W]` | `[N,3,48,W]` |
| 输出 `fetch_name_0`，float32 | `[N,1,H',W']`，末端 Sigmoid | `[N,T,18710]`，末端 Softmax |
| 对部署的影响 | 从实际输出尺寸逆映射，禁止二次 Sigmoid | 宽度动态，不能写死 T 或再次 Softmax |

本次逐行计数，识别 `inference.yml` 的 `PostProcess.character_dict` 有 18,708 个列表项，含假名和非 BMP 字符。[PaddleX 解码参考](https://github.com/PaddlePaddle/PaddleX/blob/develop/paddlex/inference/models/text_recognition/processors.py)前置 blank、末尾添加空格后共 18,710 类。数量一致仍需以日文、空格、连续相同字符和标点的逐项对照确认顺序。两个仓库里的 `inference.json` 本次读到的根字段为 `base_code` 与 `program`，属于 Paddle 图描述。**从固定 YAML 生成字符表，禁止拿旧版通用字表、MeCab 词典或这个 JSON 代替。** [检测后处理参考](https://github.com/PaddlePaddle/PaddleX/blob/develop/paddlex/inference/models/text_detection/processors.py)与识别参考均随分支变化，执行时将对照工具修订与测试输入一同锁定。

## 3. Codex 接入时核对

1. [官方模型说明](https://www.paddleocr.ai/latest/en/version3.x/algorithm/PP-OCRv6/PP-OCRv6.html)覆盖日语。det 采用 BGR、float32 NCHW，按 `(v/255 - mean)/std` 归一化，均值 `[0.485,0.456,0.406]`，标准差 `[0.229,0.224,0.225]`。保留缩放与补边信息。DB 参数按该版本 YAML 起步，`thresh=0.20`、`box_thresh=0.45`、`unclip_ratio=1.4`。模型框阈值和整句可靠性阈值分开校准。
2. rec 从原始帧裁行，高 48、参考宽 320，等比动态扩宽。按 `(v/255 - 0.5)/0.5` 后右侧补零。CTC 先合并连续重复，再去 blank。保留由 blank 隔开的同字。用保留步最高分的均值计行分数，空串单独处理。检验索引 0、1–18708 和 18709 分别对应 blank、字符表和空格。
3. ONNX Runtime CPU 顺序执行，按[线程说明](https://onnxruntime.ai/docs/performance/tune-performance/threading.html)先测 1–2 线程。使用随包匹配的 DLL，[限定加载位置](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibraryexw)并检查 [GetApi](https://onnxruntime.ai/docs/api/c/struct_ort_api_base.html)。延迟加载 OCR 专用依赖，失败只影响 OCR。
4. 构建准备阶段获取并校验上述四个文件，离线构建可指定已有缓存。由固定 YAML 生成字符表和参数，记录生成物摘要。两份上游权重同名，建议分别部署为 `resources/ocr/det.onnx` 和 `resources/ocr/rec.onnx`，字符表和参数放在同一目录。Debug 测试和 Release 使用同一清单，按相对程序目录的路径读取。
5. 在 [VerifyStage.cmake](../../tests/package/VerifyStage.cmake) 按精确路径及摘要核验这两份 ONNX，拒绝其他 ONNX。继续禁止发布目录内的 `models/` 和多余程序。运行库、许可和实际保留的 OpenCV 模块计入包增量。应用运行时不下载、不安装、不写模型目录。
