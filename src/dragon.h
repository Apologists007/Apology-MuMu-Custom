#pragma once

#include <QPainter>
#include <QPixmap>
#include <QPixmapCache>

inline QPixmap apologyIconPixmap(int size, qreal dpr = 1) {
    static const QPixmap icon(QStringLiteral(":/apology/apology-icon.png"));
    const int pixels = qRound(size * dpr);
    const auto key = QStringLiteral("Apology/Crest/%1/%2").arg(size).arg(pixels);
    QPixmap rendered;
    if (!QPixmapCache::find(key, &rendered)) {
        rendered = icon.scaled(pixels, pixels, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QPixmapCache::insert(key, rendered);
    }
    rendered.setDevicePixelRatio(dpr);
    return rendered;
}
