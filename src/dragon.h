#pragma once

#include <QPainter>
#include <QPixmap>

inline void dragonStroke(QPainter &p, std::initializer_list<QPointF> points) {
    QPolygonF line;
    for (const auto &point : points) line.append(point);
    p.drawPolyline(line);
}

inline QPixmap apologyIconPixmap(int size) {
    static const QPixmap icon(QStringLiteral(":/apology/apology-icon.png"));
    return icon.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}
