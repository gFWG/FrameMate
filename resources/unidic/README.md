# 日语分词资源

- 原生 MeCab v0.996.15 Windows MSVC x64 发布包，SHA-256 `01bc2136f4bfd6806f0af919d291497a3de3548c986e1468e442882c3bdb83f9`。使用该包的 `mecab.h`、`libmecab.lib`、`libmecab.dll` 和 BSD 许可。[MeCab 发布版本](https://github.com/shogo82148/mecab/releases/tag/v0.996.15)
- 使用 unidic-lite 1.0.8 的 UTF-8 编译产物，分发归档 SHA-256 `db9d4572d9fdd4d00a97949d4b0741ec480ee05a7e7e2e32f547500dae27b245`。解包后 `MYASR_UNIDIC_DIRECTORY` 指向 `unidic_lite/dicdir`。发布时随附字典许可。[UniDic-lite 1.0.8](https://pypi.org/project/unidic-lite/1.0.8/)
- `../vocabulary.csv` 是项目所有者提供的原文件，按原始字节保留。SHA-256 `0b1e936855e954098e57d7c2fbb78aec85536059ae0719d4e5c19c9bcad75842`。[原计划使用的迁移基线 aaf7dc2](https://github.com/gFWG/MyASR/blob/aaf7dc2f8cff9563f20f28ec4aadf3b34694464e/data/vocabulary.csv)

构建时可用 `-DMYASR_MECAB_ROOT=<MeCab 解包目录>` 和 `-DMYASR_UNIDIC_DIRECTORY=<dicdir>` 显式指定依赖。`myasr_lexicon_resources` 将文件置于构建可执行文件旁的 `resources/unidic/`、`resources/vocabulary.csv` 和 `libmecab.dll`。运行时以实际程序目录定位这些文件。