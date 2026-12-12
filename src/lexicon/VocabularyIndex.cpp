#include "lexicon/VocabularyIndex.h"

#include "core/Events.h"
#include <QFile>
#include <array>
#include <charconv>
#include <string_view>

using namespace myasr::lexicon;

namespace {
constexpr qint64 maxFileBytes = 16 * 1024 * 1024;
constexpr qsizetype maxRecords = 200'000;
constexpr qsizetype maxRecordBytes = 64 * 1024;
constexpr std::size_t maxFields = 7;
using Fields = std::array<const char*, maxFields>;
constexpr Fields mergedFields{"lemma_id", "lemma", "pronBase", "definition", "pos1", "level"};
constexpr Fields mergedReadingFields{"lemma_id", "lemma", "pronBase", "definition", "pos1", "reading", "level"};

struct Record {
    std::array<QByteArray, maxFields> values;
    std::size_t field{};
    bool blank = true;
};

class CsvReader {
public:
    explicit CsvReader(QFile& file, QString& error) : file_(file), error_(error) {}

    bool next(Record& record) {
        record = {};
        ++number_;
        enum class State { Start, Unquoted, Quoted, Closed };
        auto state = State::Start;
        qsizetype bytes = 0;
        for (;;) {
            const int c = byte();
            if (!error_.isEmpty()) return false;
            if (c < 0) {
                if (state == State::Quoted) return invalid(record, QStringLiteral("引号未闭合"));
                return bytes != 0;
            }
            if (state != State::Quoted && (c == '\r' || c == '\n')) {
                if (c == '\r' && byte() != '\n' && error_.isEmpty())
                    return invalid(record, QStringLiteral("换行须使用 LF 或 CRLF"));
                return error_.isEmpty();
            }
            record.blank = false;
            if (++bytes > maxRecordBytes) return invalid(record, QStringLiteral("记录超过 64 KiB"));
            auto& value = record.values[record.field];
            if (state == State::Quoted) {
                if (c == '"') state = State::Closed;
                else value += char(c);
            } else if (c == ',') {
                if (record.field + 1 == maxFields)
                    return invalid(record, QStringLiteral("字段数超过七列"));
                ++record.field;
                state = State::Start;
            } else if (c == '"' && (state == State::Start || state == State::Closed)) {
                if (state == State::Closed) value += '"';
                state = State::Quoted;
            } else if (c == '"' || state == State::Closed) {
                return invalid(record, QStringLiteral("引号格式有误"));
            } else {
                value += char(c);
                state = State::Unquoted;
            }
        }
    }

    void issue(std::size_t field, const QString& message) {
        const QString label = columns_ && field < columns_->size() && (*columns_)[field]
            ? QString::fromLatin1((*columns_)[field]) : QStringLiteral("第 %1 列").arg(field + 1);
        error_ = QStringLiteral("词表第 %1 条记录（%2）：%3").arg(number_).arg(label, message);
    }
    void issueAt(qsizetype record, const QString& message) {
        error_ = QStringLiteral("词表第 %1 条记录：%2").arg(record).arg(message);
    }
    qsizetype number() const { return number_; }
    void setColumns(const Fields& columns) { columns_ = &columns; }

private:
    bool invalid(const Record& record, const QString& message) {
        issue(record.field, message);
        return false;
    }
    int byte() {
        if (offset_ == available_) {
            offset_ = 0;
            const auto size = file_.read(buffer_.data(), qint64(buffer_.size()));
            if (size < 0) {
                error_ = QStringLiteral("读取词表失败：") + file_.errorString();
                return -1;
            }
            if (total_ == 0 && size >= 3 && QByteArrayView(buffer_.data(), 3) == "\xef\xbb\xbf")
                offset_ = 3;
            total_ += size;
            if (total_ > maxFileBytes) {
                error_ = QStringLiteral("词表超过 16 MiB");
                return -1;
            }
            available_ = size;
            if (offset_ == available_) return -1;
        }
        return static_cast<unsigned char>(buffer_[offset_++]);
    }

    QFile& file_;
    QString& error_;
    const Fields* columns_{};
    std::array<char, 8192> buffer_;
    qint64 total_{}, available_{}, offset_{};
    qsizetype number_{};
};

QString decode(const QByteArray& value, CsvReader& csv, std::size_t field) {
    if (!myasr::core::validCaptionUtf8(std::string_view(value.constData(), value.size()))) {
        csv.issue(field, QStringLiteral("无效的 UTF-8"));
        return {};
    }
    return QString::fromUtf8(value);
}

QString hiraganaReading(const QString& reading) {
    // Decomposing first also handles half-width kana and voiced wa/wi/we/wo,
    // whose hiragana spellings require a separate combining mark.
    QString kana = reading.normalized(QString::NormalizationForm_KD);
    for (qsizetype i = 0; i < kana.size(); ++i) {
        const auto ch = kana.at(i).unicode();
        if ((ch >= 0x30a1 && ch <= 0x30f6) || ch == 0x30fd)
            kana[i] = QChar(static_cast<char16_t>(ch - 0x60));
    }
    return kana.normalized(QString::NormalizationForm_C);
}
}

std::shared_ptr<const VocabularyIndex> VocabularyIndex::load(const QString& path, QString& error) {
    error.clear();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = QStringLiteral("无法打开词表：") + file.errorString();
        return {};
    }
    return read(file,error);
}

std::shared_ptr<const VocabularyIndex> VocabularyIndex::read(QFile& file, QString& error) {
    error.clear();
    if (file.size() > maxFileBytes) {
        error = QStringLiteral("词表超过 16 MiB");
        return {};
    }
    CsvReader csv(file, error);
    Record record;
    if (!csv.next(record)) {
        if (error.isEmpty()) csv.issueAt(1, QStringLiteral("缺少词表表头"));
        return {};
    }
    const bool hasReading = record.values[5] == "reading";
    const auto& fields = hasReading ? mergedReadingFields : mergedFields;
    csv.setColumns(fields);
    const std::size_t requiredCount = hasReading ? 6 : 5;
    const std::size_t fieldCount = record.field + 1;
    const bool hasLevel = fieldCount == requiredCount + 1;
    if (fieldCount != requiredCount && !hasLevel) {
        csv.issueAt(1, QStringLiteral("表头须为 lemma_id,lemma,pronBase,definition,pos1，可添加 reading 和 level 尾列"));
        return {};
    }
    for (std::size_t i = 0; i < fieldCount; ++i) {
        if (record.values[i] != fields[i]) {
            csv.issue(i, QStringLiteral("表头字段名不匹配"));
            return {};
        }
    }

    auto index = std::make_shared<VocabularyIndex>();
    qsizetype firstBlank = 0;
    while (csv.next(record)) {
        if (record.blank) {
            if (!firstBlank) firstBlank = csv.number();
            continue;
        }
        if (firstBlank) {
            csv.issueAt(firstBlank, QStringLiteral("仅允许文件末尾有空行"));
            return {};
        }
        if (index->records() == maxRecords) {
            csv.issueAt(csv.number(), QStringLiteral("词表超过 20 万条词条"));
            return {};
        }
        if (record.field + 1 != fieldCount) {
            csv.issueAt(csv.number(), QStringLiteral("字段数须与表头的 %1 列一致").arg(fieldCount));
            return {};
        }
        VocabularyEntry row{};
        const auto& id = record.values[0];
        const auto [end, status] = std::from_chars(id.constData(), id.constData() + id.size(), row.id);
        if (status != std::errc{} || end != id.constData() + id.size() || index->byId_.contains(row.id)) {
            csv.issue(0, QStringLiteral("须为不重复的非负整数"));
            return {};
        }
        constexpr std::size_t readingColumn = 2;
        constexpr std::size_t lemmaColumn = 1;
        const auto pronunciation = hiraganaReading(decode(record.values[readingColumn], csv, readingColumn));
        if (!error.isEmpty()) return {};
        row.lemma = decode(record.values[lemmaColumn], csv, lemmaColumn);
        if (!error.isEmpty()) return {};
        if (row.lemma.isEmpty()) {
            csv.issue(lemmaColumn, QStringLiteral("基本形不能为空"));
            return {};
        }
        row.definition = decode(record.values[3], csv, 3);
        if (!error.isEmpty()) return {};
        row.pos1 = decode(record.values[4], csv, 4);
        if (!error.isEmpty()) return {};
        if (hasReading) {
            row.reading = hiraganaReading(decode(record.values[5], csv, 5));
            if (!error.isEmpty()) return {};
        }
        if (row.reading.isEmpty()) row.reading = pronunciation;
        if (hasLevel && !record.values[requiredCount].isEmpty()) {
            const auto& level = record.values[requiredCount];
            if (level.size() != 2 || level[0] != 'N' || level[1] < '1' || level[1] > '5') {
                csv.issue(requiredCount, QStringLiteral("等级须为空或 N1 至 N5"));
                return {};
            }
            row.level = level[1] - '0';
        }
        const auto position = index->records();
        // Updating only for a stronger level preserves the earlier file ordinal on ties.
        const auto remember = [&](auto& winners, const auto& key) {
            const auto current = winners.find(key);
            if (current == winners.end()) winners.insert(key, position);
            else if (row.level > index->rows_[*current].level) *current = position;
        };
        index->byId_.insert(row.id, position);
        remember(index->byLemma_, row.lemma);
        if (!pronunciation.isEmpty())
            remember(index->byReading_, std::pair{row.lemma, pronunciation});
        if (row.definition.isEmpty()) ++index->emptyDefinitions_;
        index->rows_.push_back(std::move(row));
    }
    if (!error.isEmpty()) return {};
    if (index->records() == 0) {
        error = QStringLiteral("词表没有词条");
        return {};
    }
    return index;
}

const VocabularyEntry* VocabularyIndex::byId(quint64 id) const {
    const auto it = byId_.constFind(id);
    return it == byId_.cend() ? nullptr : &rows_[*it];
}

const VocabularyEntry* VocabularyIndex::find(const QString& lemma, const QString& reading) const {
    if (!reading.isEmpty()) {
        const auto exact = byReading_.constFind({lemma, hiraganaReading(reading)});
        if (exact != byReading_.cend()) return &rows_[*exact];
    }
    const auto fallback = byLemma_.constFind(lemma);
    return fallback == byLemma_.cend() ? nullptr : &rows_[*fallback];
}
