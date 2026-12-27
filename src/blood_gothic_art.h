#pragma once

#include "../artwork/blood-gothic/geometry.h"
#include <QIcon>
#include <QPainter>
#include <QPixmapCache>

namespace gothic {

using blood_gothic::Sprite;

inline const QPixmap &atlas() {
    static const QPixmap art(QStringLiteral(":/apology/blood-gothic.png"));
    return art;
}

inline QPixmap accentMask(Sprite sprite, QColor accent) {
    const auto &part = blood_gothic::slice(sprite);
    if (part.maskX < 0 || !accent.isValid()) return {};
    const auto key = QStringLiteral("Apology/BloodGothic/%1/%2")
        .arg(static_cast<int>(sprite)).arg(accent.rgba());
    QPixmap tinted;
    if (QPixmapCache::find(key, &tinted)) return tinted;
    tinted = atlas().copy(part.maskX, part.maskY, part.width, part.height);
    if (!tinted.isNull()) {
        QPainter color(&tinted);
        color.setCompositionMode(QPainter::CompositionMode_SourceIn);
        color.fillRect(tinted.rect(), accent);
        color.end();
        QPixmapCache::insert(key, tinted);
    }
    return tinted;
}

inline bool drawArt(QPainter &p, Sprite sprite, QRectF target, QColor accent = {}, bool tint = true) {
    if (atlas().isNull() || target.isEmpty()) return false;
    const auto &part = blood_gothic::slice(sprite);
    const QPixmap mask = tint ? accentMask(sprite, accent) : QPixmap();
    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    blood_gothic::quads(sprite, {float(target.x()), float(target.y()), float(target.width()), float(target.height())},
        [&](blood_gothic::Rect dst, blood_gothic::Rect src) {
            const QRectF source(src.x, src.y, src.w, src.h);
            const QRectF dest(dst.x, dst.y, dst.w, dst.h);
            p.drawPixmap(dest, atlas(), source.translated(part.x, part.y));
            if (!mask.isNull()) p.drawPixmap(dest, mask, source);
        });
    p.restore();
    return true;
}

inline bool drawWindowArt(QPainter &p, QRectF bounds, QColor accent, float corner) {
    if (atlas().isNull()) return false;
    blood_gothic::windowFrame({float(bounds.x()), float(bounds.y()), float(bounds.width()), float(bounds.height())}, corner,
        [&](Sprite sprite, blood_gothic::Rect part) { drawArt(p, sprite, {part.x, part.y, part.w, part.h}, accent); });
    return true;
}

inline void drawOrnament(QPainter &p, Sprite sprite, QRectF area, QColor accent) {
    const auto &part = blood_gothic::slice(sprite);
    const QSizeF size = QSizeF(part.width, part.height).scaled(area.size(), Qt::KeepAspectRatio);
    drawArt(p, sprite, QRectF(area.center() - QPointF(size.width() / 2, size.height() / 2), size), accent);
}

inline QIcon artIcon(Sprite sprite, QColor accent = {}) {
    if (atlas().isNull()) return {};
    const auto &part = blood_gothic::slice(sprite);
    QPixmap pixels(part.width, part.height);
    pixels.fill(Qt::transparent);
    QPainter p(&pixels);
    drawArt(p, sprite, pixels.rect(), accent);
    p.end();
    pixels.setDevicePixelRatio(2);
    return QIcon(pixels);
}

} // namespace gothic
