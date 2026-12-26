#pragma once

#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QPixmap>
#include <QStringList>
#include <QTabBar>
#include <utility>

constexpr int wallpaperMaxSide = 3840;

inline QStringList wallpaperPresetPaths(const QString &directory, const QString &name,
                                        bool compact, bool thumbnail = false) {
    const auto prefix = directory + (compact ? "/5x4/" : "/16x9/") + name;
    const auto high = prefix + (compact ? "_3840x3072.png" : "_3840x2160.png");
    const auto standard = prefix + (compact ? "_1920x1536.png" : "_1920x1080.png");
    return thumbnail ? QStringList{standard, high} : QStringList{high, standard};
}

inline QImage loadWallpaper(const QString &path, int limit = wallpaperMaxSide) {
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const auto size = reader.size();
    if (!size.isValid()) return {};
    if (qMax(size.width(), size.height()) > limit)
        reader.setScaledSize(size.scaled(limit, limit, Qt::KeepAspectRatio));
    return reader.read();
}

inline QImage loadWallpaper(const QStringList &paths, int limit = wallpaperMaxSide) {
    for (const auto &path : paths) {
        auto image = loadWallpaper(path, limit);
        if (!image.isNull()) return image;
    }
    return {};
}

inline bool monochromeWallpaper(const QImage &image) {
    const auto tiny = image.scaled(24, 24, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    int litPixels = 0;
    int coloredPixels = 0;
    for (int y = 0; y < tiny.height(); ++y)
        for (int x = 0; x < tiny.width(); ++x) {
            const auto c = tiny.pixelColor(x, y);
            if (c.value() > 40 && c.alpha() > 8) {
                ++litPixels;
                if (c.saturation() > 30) ++coloredPixels;
            }
        }
    return coloredPixels * 50 <= litPixels;
}

inline QImage scaleWallpaper(const QImage &image, QSize pixels, int zoom) {
    if (image.isNull() || pixels.isEmpty() || zoom < 100) return {};
    // Select the visible portion in source pixels before doing one smooth resampling.
    const double aspect = double(pixels.width()) / pixels.height();
    const double width = qMin(double(image.width()), image.height() * aspect) * 100.0 / zoom;
    const double height = width / aspect;
    const QSize crop(qBound(1, qRound(width), image.width()),
                     qBound(1, qRound(height), image.height()));
    const QRect region(QPoint((image.width() - crop.width()) / 2,
                              (image.height() - crop.height()) / 2), crop);
    const auto source = region == image.rect() ? image : image.copy(region);
    return source.size() == pixels ? source
        : source.scaled(pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

class WallpaperSource {
public:
    void setPaths(const QStringList &candidates) {
        paths.clear();
        for (const auto &path : candidates)
            if (QFileInfo::exists(path)) paths.append(path);
        release();
    }

    bool available() const {
        return !paths.isEmpty() && (!attempted || !image.isNull());
    }

    const QImage &get() {
        if (!attempted) {
            attempted = true;
            image = loadWallpaper(paths);
            if (!image.isNull()) monochrome = monochromeWallpaper(image);
        }
        return image;
    }

    void release() {
        image = {};
        attempted = false;
    }

    bool monochrome = false;

private:
    QStringList paths;
    QImage image;
    bool attempted = false;
};

class WallpaperFrame {
public:
    static QSize physicalSize(QSizeF logicalSize, qreal dpr) {
        return {qMax(1, qRound(logicalSize.width() * dpr)),
                qMax(1, qRound(logicalSize.height() * dpr))};
    }

    bool matches(QSizeF logicalSize, qreal dpr, int zoom) const {
        return !pixmap.isNull() && pixels == physicalSize(logicalSize, dpr) &&
               qFuzzyCompare(deviceScale, dpr) && scale == zoom;
    }

    bool matches(QSizeF logicalSize, qreal dpr, int zoom, int source) const {
        return matches(logicalSize, dpr, zoom) && sourceId == source;
    }

    bool prepare(WallpaperSource &source, int id, QSizeF logicalSize, qreal dpr, int zoom) {
        if (matches(logicalSize, dpr, zoom, id)) return true;
        const QSize size = physicalSize(logicalSize, dpr);
        const auto &image = source.get();
        auto scaled = scaleWallpaper(image, size, zoom);
        if (scaled.isNull()) return false;
        auto next = QPixmap::fromImage(std::move(scaled));
        if (next.isNull()) return false;
        next.setDevicePixelRatio(dpr);
        pixmap = std::move(next);
        pixels = size;
        deviceScale = dpr;
        scale = zoom;
        sourceId = id;
        monochrome = source.monochrome;
        return true;
    }

    void clear() { *this = WallpaperFrame(); }

    QPixmap pixmap;
    bool monochrome = false;

private:
    QSize pixels;
    qreal deviceScale = 0;
    int scale = 0;
    int sourceId = -1;
};

inline bool wallpaperHomeTab(const QTabBar *tabs) {
    if (!tabs || tabs->currentIndex() < 0) return true;
    if (tabs->currentIndex() != 0) return false;
    const auto title = tabs->tabText(0).trimmed();
    static const QStringList titles{
        "Home", QStringLiteral("Главная"), QStringLiteral("Головна"),
        QStringLiteral("Басты бет"), QStringLiteral("Ana sayfa"),
        QStringLiteral("首頁"), "Apology", "XANTARES"
    };
    return title.isEmpty() || titles.contains(title, Qt::CaseInsensitive);
}
