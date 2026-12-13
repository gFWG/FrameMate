#include "lexicon/Tokenizer.h"

#include "lexicon/VocabularyIndex.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <mecab.h>
#include <windows.h>
#include <algorithm>
#include <array>

using namespace myasr::lexicon;
using myasr::core::WordSpan;

namespace {
constexpr std::size_t maxChunk = 4096;
constexpr int maxCompoundParts = 6;
constexpr int invalidOffset = -1;

HMODULE loadMeCab() {
    // Keep delay-import addresses valid until process exit. The packaged DLL can
    // be missing without preventing settings, capture or the overlay from starting.
    static const auto module = []{
        const auto file = QDir(QCoreApplication::applicationDirPath()).filePath("libmecab.dll");
        return LoadLibraryExW(QDir::toNativeSeparators(file).toStdWString().c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    }();
    return module;
}

bool hasUniDicColumns(const QString& path) {
    // The packaged dicrc declares the supported raw feature layout in its header.
    constexpr qsizetype configLimit = 64 * 1024;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const auto config = file.read(configLimit + 1);
    if (file.error() != QFileDevice::NoError || config.size() > configLimit) return false;
    auto columns = config.split('\n');
    for (auto& line : columns) line = line.simplified();
    return columns.contains("; f[0]: pos1") && columns.contains("; f[1]: pos2") &&
           columns.contains("; f[7]: lemma") && columns.contains("; f[11]: pronBase");
}

bool splitPoint(char32_t point) {
    return QChar::isSpace(point) || QChar::isPunct(point);
}

// The reducer validates the authoritative UTF-8. This table records only real
// code point boundaries and doubles as the index for the bounded chunk walk.
struct TextOffsets {
    std::vector<int> utf16;
    std::vector<std::size_t> splits;

    explicit TextOffsets(std::string_view text) : utf16(text.size() + 1, invalidOffset) {
        int position = 0;
        for (std::size_t i = 0; i < text.size();) {
            utf16[i] = position;
            const auto first = static_cast<unsigned char>(text[i]);
            const std::size_t count = first < 0x80 ? 1 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
            char32_t point = first & (0xff >> (count == 1 ? 0 : count + 1));
            for (std::size_t j = 1; j < count; ++j)
                point = (point << 6) | (static_cast<unsigned char>(text[i + j]) & 0x3f);
            position += count == 4 ? 2 : 1;
            i += count;
            if (splitPoint(point)) splits.push_back(i);
        }
        utf16[text.size()] = position;
    }
    std::size_t chunkEnd(std::size_t begin, std::size_t size) const {
        if (size - begin <= maxChunk) return size;
        auto end = begin + maxChunk;
        const auto after = std::upper_bound(splits.begin(), splits.end(), end);
        if (after != splits.begin() && *std::prev(after) > begin)
            return *std::prev(after);
        while (utf16[end] == invalidOffset) --end;
        return end;
    }
};

struct Token {
    std::size_t begin, end;
    QString surface, lemma, reading, pos, subcategory;
    bool barrier() const {
        return pos == "記号" || pos == "補助記号" ||
            std::any_of(surface.begin(), surface.end(), [](QChar ch){
                return ch.isSpace() || ch.isPunct();
            });
    }
    bool ending() const {
        return pos == "助動詞" ||
            (pos == "助詞" && subcategory == "接続助詞" && (surface == "て" || surface == "で"));
    }
};

void extractFeatures(Token& token, const mecab_node_t& node) {
    if (!node.feature || node.stat != MECAB_NOR_NODE) return;
    // These first twelve fields in packaged UniDic-lite precede the quoted
    // accent features. Honor quoting here as well for punctuation data.
    std::array<QByteArray, 12> columns;
    std::size_t column = 0;
    bool quoted = false;
    for (const char* p = node.feature; *p && column < columns.size(); ++p) {
        if (*p == '"') {
            if (quoted && p[1] == '"') columns[column] += *p++;
            else quoted = !quoted;
        } else if (*p == ',' && !quoted) {
            ++column;
        } else {
            columns[column] += *p;
        }
    }
    const auto value = [&columns](std::size_t i) {
        return columns[i] == "*" ? QString{} : QString::fromUtf8(columns[i]);
    };
    token.pos = value(0);
    token.subcategory = value(1);
    if (const auto lemma = value(7); !lemma.isEmpty()) token.lemma = lemma;
    token.reading = value(11);
}

const VocabularyEntry* findWord(const VocabularyIndex& index, const Token& token) {
    if (const auto* exact = index.find(token.lemma, token.reading)) return exact;
    const auto dash = token.lemma.indexOf('-');
    const auto base = dash > 0 ? token.lemma.left(dash) : QString{};
    if (!base.isEmpty())
        if (const auto* entry = index.find(base, token.reading)) return entry;
    if (token.surface == token.lemma || token.surface == base) return nullptr;
    return index.find(token.surface, token.reading);
}

void appendSpans(const std::vector<Token>& tokens, const TextOffsets& offsets,
                 const VocabularyIndex& index, std::vector<WordSpan>& spans) {
    for (std::size_t first = 0; first < tokens.size();) {
        const auto& token = tokens[first];
        auto last = first;
        const VocabularyEntry* entry = nullptr;
        if (!token.barrier()) {
            if (token.pos == "接頭辞") {
                const auto contiguous = [&tokens](std::size_t i){
                    return i + 1 < tokens.size() && tokens[i].end == tokens[i + 1].begin &&
                           !tokens[i + 1].barrier();
                };
                QString surface = token.surface;
                QString reading = token.reading;
                for (auto j = first; j - first + 1 < maxCompoundParts && contiguous(j);) {
                    const auto& part = tokens[++j];
                    surface += part.surface;
                    if (part.reading.isEmpty()) reading.clear();
                    else if (!reading.isEmpty()) reading += part.reading;
                    if (const auto* match = index.find(surface, reading)) {
                        entry = match;
                        last = j;
                    }
                }
            }
            if (!entry) {
                entry = findWord(index, token);
                if (entry && (token.pos == "動詞" || token.pos == "形容詞"))
                    while (last + 1 < tokens.size() && tokens[last].end == tokens[last + 1].begin &&
                           tokens[last + 1].ending())
                        ++last;
            }
        }
        if (entry && (!entry->reading.trimmed().isEmpty() || !entry->definition.trimmed().isEmpty())) {
            const auto begin = static_cast<std::uint32_t>(offsets.utf16[token.begin]);
            const auto end = static_cast<std::uint32_t>(offsets.utf16[tokens[last].end]);
            spans.push_back({begin, end, entry->id});
        }
        first = last + 1;
    }
}
}

struct Tokenizer::Impl {
    std::unique_ptr<mecab_t, decltype(&mecab_destroy)> tagger{nullptr, mecab_destroy};
    std::unique_ptr<mecab_lattice_t, decltype(&mecab_lattice_destroy)>
        lattice{nullptr, mecab_lattice_destroy};
    QString error;

    explicit Impl(const QString& directory) {
        const QDir dir(directory);
        if (!dir.exists() || !QFileInfo::exists(dir.filePath("mecabrc"))) {
            error = QStringLiteral("缺少日语分词资源，请修复 FrameMate 安装后重启");
            return;
        }
        if (!loadMeCab()) {
            error = QStringLiteral("无法载入 MeCab，请修复 FrameMate 安装后重启");
            return;
        }
        auto dict = QDir::toNativeSeparators(dir.absolutePath()).toUtf8();
        auto rc = QDir::toNativeSeparators(dir.absoluteFilePath("mecabrc")).toUtf8();
        char program[] = "MyASR", dictOption[] = "-d", configOption[] = "-r";
        char* args[]{program, dictOption, dict.data(), configOption, rc.data()};
        tagger.reset(mecab_new(int(std::size(args)), args));
        const auto* info = tagger ? mecab_dictionary_info(tagger.get()) : nullptr;
        if (!info || info->version != 102 || !info->charset ||
            (QByteArrayView(info->charset).compare("utf8", Qt::CaseInsensitive) != 0 &&
             QByteArrayView(info->charset).compare("utf-8", Qt::CaseInsensitive) != 0)) {
            error = QStringLiteral("无法打开 UTF-8 UniDic 分词字典，请修复 FrameMate 安装后重启");
            return;
        }
        lattice.reset(mecab_lattice_new());
        if (!lattice) {
            error = QStringLiteral("无法初始化 MeCab 分词器，请重启 FrameMate");
            return;
        }
        if (!hasUniDicColumns(dir.filePath("dicrc")) || !matchesUniDicFeatures()) {
            lattice.reset();
            tagger.reset();
            error = QStringLiteral("UniDic-lite 1.0.8 的分词字段不匹配，请修复 FrameMate 安装后重启");
        }
    }

    bool matchesUniDicFeatures() {
        // Matching charset and file format do not establish the binary node schema.
        // The inflected form distinguishes base pronunciation from surface pronunciation.
        constexpr std::string_view sample = "猫 食べました。";
        const TextOffsets offsets(sample);
        std::vector<Token> tokens;
        if (!parse(sample, 0, offsets, tokens) || tokens.size() < 2) return false;
        const auto& noun = tokens[0];
        const auto& verb = tokens[1];
        return noun.surface == "猫" && noun.pos == "名詞" && noun.subcategory == "普通名詞" &&
               noun.lemma == "猫" && noun.reading == "ネコ" &&
               verb.surface == "食べ" && verb.pos == "動詞" && verb.lemma == "食べる" &&
               verb.reading == "タベル";
    }

    bool parse(std::string_view chunk, std::size_t begin, const TextOffsets& offsets,
               std::vector<Token>& tokens) {
        mecab_lattice_set_sentence2(lattice.get(), chunk.data(), chunk.size());
        if (!mecab_parse_lattice(tagger.get(), lattice.get())) return false;
        const auto base = reinterpret_cast<std::uintptr_t>(mecab_lattice_get_sentence(lattice.get()));
        std::size_t previous = begin;
        for (auto* node = mecab_lattice_get_bos_node(lattice.get()); node; node = node->next) {
            if (node->stat == MECAB_BOS_NODE || node->stat == MECAB_EOS_NODE) continue;
            const auto start = reinterpret_cast<std::uintptr_t>(node->surface);
            if (start < base || start - base >= chunk.size() || node->length == 0 ||
                node->length > chunk.size() - (start - base)) continue;
            const auto first = begin + start - base;
            const auto last = first + node->length;
            if (first < previous || offsets.utf16[first] == invalidOffset ||
                offsets.utf16[last] == invalidOffset) continue;
            const auto surface = QString::fromUtf8(node->surface, node->length);
            Token token{first, last, surface, surface, {}, {}, {}};
            extractFeatures(token, *node);
            tokens.push_back(std::move(token));
            previous = last;
        }
        return true;
    }
};

Tokenizer::Tokenizer(const QString& directory) : d(std::make_unique<Impl>(directory)) {}
Tokenizer::~Tokenizer() = default;

Analysis Tokenizer::analyze(std::string_view original, const VocabularyIndex& index) {
    if (!d->error.isEmpty()) return {{}, d->error};
    if (original.size() > core::maxCaptionTextBytes || !core::validCaptionUtf8(original)) return {};
    const TextOffsets offsets(original);
    std::vector<WordSpan> spans;
    for (std::size_t begin = 0; begin < original.size();) {
        const auto end = offsets.chunkEnd(begin, original.size());
        std::vector<Token> tokens;
        if (!d->parse(original.substr(begin, end - begin), begin, offsets, tokens)) return {};
        appendSpans(tokens, offsets, index, spans);
        begin = end;
    }
    return {std::move(spans), {}};
}