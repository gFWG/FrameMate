# MyASR Windows x64 随包组件

发布包的 `resources/licenses/` 收录下列组件的许可文本。打开同目录的 `qt-6.8.3-spdx.zip` 可查看 Qt 发行版的三份原始 SPDX 清单。自编译 DLL 和压缩词典的本次构建摘要见 `resources/build.sha256`。

| 组件 | 随包内容、来源与许可 |
| --- | --- |
| Qt 6.8.3，Windows MSVC 2022 x64 | 官方动态 Qt Base、Declarative、SVG 和相应插件。Qt 版权所有者为 The Qt Company Ltd. 及其他贡献者。Qt 模块使用 LGPLv3 分发，附 LGPLv3 和 GPLv3 全文。各第三方子组件和版权见随包三个 SPDX 文件。未修改 Qt 源代码；对应源码可在 [Qt 6.8.3 固定源码目录](https://download.qt.io/archive/qt/6.8/6.8.3/submodules/) 获取。 |
| whisper.cpp v1.9.6、内含的 ggml | MIT。源码归档 SHA-256 `7ab15dc88022d2425ad94dcffd8abbf1b6d7018089b4e48d6b40780738e0b445`。使用 CPU 共享库、Haswell 和 SSE4.2 后端。[上游发行版](https://github.com/ggml-org/whisper.cpp/releases/tag/v1.9.6) |
| ONNX Runtime 1.23.2 | Microsoft 官方 Windows x64 CPU 动态库，MIT。归档 SHA-256 `0b38df9af21834e41e73d602d90db5cb06dbd1ca618948b8f1d66d607ac9f3cd`，运行库 SHA-256 `dec964ab1ee36cc9b0ae247d13b376627992fc57dec0454354017ab8fd84f1ea`。随包包含原版 MIT 许可及第三方声明。[固定发布](https://github.com/microsoft/onnxruntime/releases/tag/v1.23.2) |
| OpenCV 4.12.0 | Apache-2.0。用 MSVC x64 从[固定源码](https://codeload.github.com/opencv/opencv/tar.gz/refs/tags/4.12.0)构建 `opencv_world4120.dll`，包含 core、imgproc、photo。归档 SHA-256 `44c106d5bb47efec04e531fd93008b3fcd1d27138985c5baf4eafac0e1ec9e9d`。保留 Apache 许可和本次构建安装的第三方许可目录。 |
| PP-OCRv6 Small 检测与识别 | PaddlePaddle 官方 ONNX 权重和匹配配置，Apache-2.0。检测与识别分别固定修订 `28fe5895c24fd108c19eb3e8479f4ab385fbfc62`、`b8f84f0b80c529de40b4fbb3544b84fa7233a513`。随包包含原始字符表配置和 Apache 许可，四个文件的 SHA-256 见包测试。[检测模型](https://huggingface.co/PaddlePaddle/PP-OCRv6_small_det_onnx/tree/28fe5895c24fd108c19eb3e8479f4ab385fbfc62) · [识别模型](https://huggingface.co/PaddlePaddle/PP-OCRv6_small_rec_onnx/tree/b8f84f0b80c529de40b4fbb3544b84fa7233a513) |
| nlohmann/json 3.11.2 | MIT。云协议解析使用上述固定归档中的 `examples/json.hpp`，静态编入应用。[上游许可](https://github.com/nlohmann/json/blob/v3.11.2/LICENSE.MIT) |
| Silero VAD 6.2 | MIT。转换后的 `ggml-silero-v6.2.0.bin` 为 885,098 字节，SHA-256 `2aa269b785eeb53a82983a20501ddf7c1d9c48e33ab63a41391ac6c9f7fb6987`。[原版权许可](https://github.com/snakers4/silero-vad/blob/v6.2/LICENSE) · [固定转换权重](https://huggingface.co/ggml-org/whisper-vad/tree/9ffd54a1e1ee413ddf265af9913beaf518d1639b) |
| MeCab v0.996.15 | 选择 BSD 许可。从[固定源码](https://codeload.github.com/shogo82148/mecab/tar.gz/refs/tags/v0.996.15)构建，归档 SHA-256 `241157080ff5c30d0c098229b5d26d59d5e8eb3557b57382f9813b2172194aba`。MyASR 为 Windows 读取层增加只读映射、分块 LZMS 内存解压和内容校验。定制 Trie、词条及词性读取逻辑，连接器使用去重和分块残差索引。 |
| UniDic 2.1.2（unidic-lite 1.0.8） | 使用 UniDic Consortium 的编译词典和配置，选择 BSD 许可。归档 SHA-256 `db9d4572d9fdd4d00a97949d4b0741ec480ee05a7e7e2e32f547500dae27b245`。保留全部词条和成本，按原列号保存 pos1、pos2、lemma、pronBase，合并相同的特征字符串和完全相同的连接矩阵行列。系统词典使用紧凑 Trie、词条和特征字符串池，连接矩阵使用 16×16 分块预测及无损残差编码。两者均按 4 MiB 分块压缩。[固定发布](https://pypi.org/project/unidic-lite/1.0.8/) |
| 工作台图标 | [Lucide](https://lucide.dev/) 1.8.0，按 ISC 和 MIT 许可使用。见 [Lucide.txt](licenses/Lucide.txt)。 |
| 默认日语词表 | MyASR 将项目原词表与 JMdict 常用词的英文释义合并，按 UniDic 词形和词性整理，再将释义逐条改写为简体中文。词卡的平假名注音采用 UniDic 3.1 的规范词条读法。JMdict 由 Electronic Dictionary Research and Development Group（EDRDG）编纂，数据经 jmdict-simplified 3.6.2 提供（词典日期 2026-12-07）。JMdict 内容及其改编适用 CC BY-SA 4.0。随包 `resources/vocabulary.csv` 含 19,066 条，源文件为 `resources/merged-vocabulary.csv`。原项目词表源自 `gFWG/MyASR` 的 `aaf7dc2f8cff9563f20f28ec4aadf3b34694464e`。[JMdict 项目](https://www.edrdg.org/wiki/index.php/JMdict-EDICT_Dictionary_Project) · [EDRDG 授权声明](https://www.edrdg.org/edrdg/licence.html) · [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) |
| Microsoft Visual C++ 运行库及 D3D 编译器 | 应用本地 x64 CRT 来自所选 Visual Studio 2022 v143 工具集的 Redist 目录。D3D 编译器由 Qt Windows 部署工具收集。各 Microsoft 文件受对应 Microsoft 再分发条款约束。[Visual Studio 2022 可再分发文件](https://learn.microsoft.com/en-us/visualstudio/releases/2022/redistribution) |

Whisper 识别权重由用户通过设置安装到本机用户目录。目录包内含 Silero 检测权重及两份 OCR 权重。Whisper 下载使用 `ggerganov/whisper.cpp` 的固定修订 `f281eb45af861ab5e5297d23694b7d46e090c02c`，逐个核对清单长度和 SHA-256。[识别权重来源](https://huggingface.co/ggerganov/whisper.cpp/tree/f281eb45af861ab5e5297d23694b7d46e090c02c)
