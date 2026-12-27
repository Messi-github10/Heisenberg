#pragma once

#include <QIcon>
#include <QPainter>

// Windows' monochrome icon font keeps toolbar strokes consistent at high DPI.
namespace editor_icons {
inline QIcon glyph(char16_t symbol) {
    QIcon icon;
    for (auto state : {QIcon::Off, QIcon::On}) {
        QPixmap image(40, 40);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        QFont font("Segoe MDL2 Assets");
        font.setPixelSize(32);
        painter.setFont(font);
        painter.setPen(state == QIcon::On ? QColor("#00d3da") : QColor("#ededed"));
        painter.drawText(image.rect(), Qt::AlignCenter, QString(QChar(symbol)));
        painter.end();
        icon.addPixmap(image, QIcon::Normal, state);
    }
    return icon;
}
} // namespace editor_icons
