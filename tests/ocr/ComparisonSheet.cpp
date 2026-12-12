#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <stdexcept>

namespace {
const QString labels[]{"游戏原画", "A    透明底加粗", "B    当前帧修补后重绘"};
const QString keys[]{"source", "A", "B"};
const QColor colors[]{"#4a586f", "#9d4b1f", "#00695d"};

QImage read(const QDir& folder, QString name) {
    QImage image(folder.filePath(name + ".png"));
    if (image.isNull()) throw std::runtime_error("missing comparison image");
    return image;
}

void label(QPainter& painter, int x, int y, QString text, QColor color, int size, bool bold = true) {
    QFont font("Microsoft YaHei UI");
    font.setPixelSize(size);
    font.setBold(bold);
    painter.setFont(font);
    painter.setPen(color);
    painter.drawText(x, y, text);
}

void save(const QImage& image, const QDir& folder, QString filename) {
    if (!image.save(folder.filePath(filename + ".png"))) throw std::runtime_error("cannot save sheet");
}

// All crops below are in source pixels. These coordinates only choose details
// for inspection after recognition, compositing and scoring have finished.
void details(const QDir& folder, bool inspectRepair) {
    struct Crop {
        QString id;
        int x, y;
        QString description;
    };
    const Crop crops[]{{"1", 14, 16, "01    网点纹理与黄色描边"},
                       {"4", 144, 5, "04    半透明对白框下的衣物轮廓"},
                       {"6", 876, 4, "06    三行对白的长行末尾"},
                       {"7", 0, 0, "07    暗部与浅色字的阴影"},
                       {"6-small", 876, 4, "06    同一位置，字号调小 10%"}};
    const int count = inspectRepair ? 4 : int(std::size(crops));
    constexpr int width = 360, height = 112, column = width + 12, step = height + 43;
    QImage board(3 * column + 28, 62 + count * step, QImage::Format_RGB32);
    board.fill(QColor("#f4f6f9"));
    QPainter p(&board);
    for (int i = 0; i < 3; ++i) {
        int left = 20 + i * column;
        p.fillRect(left, 16, 4, 23, colors[i]);
        const bool clean = inspectRepair && i == 1;
        label(p, left + 14, 35, clean ? QStringLiteral("B    只看修补底图") : labels[i], colors[i], 19);
        int top = 80;
        for (int j = 0; j < count; ++j) {
            const auto& crop = crops[j];
            if (!i) label(p, left, top - 10, crop.description, QColor("#35445a"), 15);
            const auto image = read(folder, crop.id + "-" + (clean ? QStringLiteral("clean") : keys[i]));
            p.drawImage(QPoint(left, top), image, QRect(crop.x, crop.y, width, height));
            top += step;
        }
    }
    p.end();
    save(board, folder, inspectRepair ? "repair" : "typical");
}
}

void writeSheets(const QDir& folder, const QJsonArray& report) {
    QString html = R"HTML(<!doctype html><html lang="zh-CN"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>MyASR · OCR 对白实测</title>
<style>
body{background:#f4f6f9;color:#182d45;font:16px/1.6 "Microsoft YaHei UI",sans-serif;max-width:1440px;margin:40px auto;padding:0 16px}
img{display:block;max-width:100%;height:auto;margin:16px 0}a{color:#00695d;margin-right:16px}
section{padding:12px 0 30px;border-top:1px solid #ccd4de}h1{font-size:26px}p{color:#4a586f}
</style><h1>MyASR  /  OCR 对白实测</h1>
<p>点击任一图查看原始像素。每组共用同一次识别和同一层文字。A 保留原字，B 仅修补当前画面中的原字和阴影。点线表示词表命中。</p>
<a href="results.json">识别原文、排版和计时数据</a><a href="extras.json">补充样例数据</a><a href="typical.png">局部对照</a><a href="repair.png">查看背景损失</a>
<p>第 3、8 张有小假名误识别。第 4 张显示数字使用全角字宽，第 6 张按原画空隙恢复字距。原始识别文本保存在数据文件中。</p><a href="#6-small">字号调小 10%</a><a href="#reject">低分退让</a>
)HTML";
    for (const auto& item : report) {
        const auto row = item.toObject();
        const auto name = row["name"].toString();
        const auto stats = row["render"].toObject();
        const auto src = read(folder, name + "-source");
        QImage card(src.width() + 193, src.height() * 3 + 127, QImage::Format_RGB32);
        card.fill(QColor("#ffffff"));
        QPainter p(&card);
        label(p, 20, 33, row["title"].toString(), QColor("#162e49"), 20);
        const QString summary =
            row["reject"].toString().isEmpty()
                ? QString("%1  Bold     %2 px      /      OCR  %3 ms      /      B 修补  %4 ms")
                      .arg(stats["family"].toString())
                      .arg(stats["actualPx"].toDouble(), 0, 'f', 1)
                      .arg(row["ocrMs"].toDouble(), 0, 'f', 1)
                      .arg(stats["repairMs"].toDouble(), 0, 'f', 1)
                : "整框保留原画    /    " + row["reject"].toString();
        label(p, 20, 60, summary, colors[0], 15, false);
        for (int i = 0; i < 3; ++i) {
            const int y = 79 + i * (src.height() + 14);
            p.fillRect(19, y, 4, src.height(), colors[i]);
            label(p, 32, y + src.height() / 2 + 6, i == 2 ? QStringLiteral("B    修补重绘") : labels[i],
                  colors[i], 15);
            p.drawImage(173, y, read(folder, name + "-" + keys[i]));
        }
        p.end();
        save(card, folder, name);
        html += QString("<section id=\"%1\"><a href=\"%1.png\"><img src=\"%1.png\" alt=\"%2\"></a>"
                        "<a href=\"%1-source.png\">原画</a><a href=\"%1-A.png\">A 效果</a>"
                        "<a href=\"%1-B.png\">B 效果</a><a href=\"%1-clean.png\">仅看修补底图</a></section>")
                    .arg(name, row["title"].toString().toHtmlEscaped());
    }
    details(folder, false);
    details(folder, true);
    QFile file(folder.filePath("index.html"));
    const auto data = (html + "</html>").toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size())
        throw std::runtime_error("cannot save gallery");
}
