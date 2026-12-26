#include "../src/wallpaper.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QWidget>
#include <cstdio>
#include "../src/crosshair.h"
#include "../src/appearance.h"

class AppearanceEvents final : public QObject {
public:
    AppearanceEvents() : appearance(this) {}

    bool eventFilter(QObject *object, QEvent *event) override {
        return object->isWidgetType() && appearance.handle(static_cast<QWidget *>(object), event);
    }

private:
    ApologyAppearance appearance;
};

int main(int argc, char **argv) {
    QStandardPaths::setTestModeEnabled(true);
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                   + "/XantaresSettingsLab/backgrounds";
    QDir().mkpath(dir);
    const auto settingsPath = dir + "/settings.png";
    const bool existed = QFile::exists(settingsPath);
    QByteArray previous;
    if (existed) {
        QFile file(settingsPath);
        if (!file.open(QIODevice::ReadOnly)) return 1;
        previous = file.readAll();
    }
    struct Restore {
        QString path;
        QByteArray previous;
        bool existed;
        ~Restore() {
            if (!existed) QFile::remove(path);
            else {
                QFile file(path);
                if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) file.write(previous);
            }
        }
    } restore{settingsPath, previous, existed};
    QImage settingsArt(3000, 2000, QImage::Format_RGB32);
    settingsArt.fill(Qt::red);
    if (!settingsArt.save(settingsPath)) return 2;
    settingsArt = {};

    QApplication app(argc, argv);
    AppearanceEvents appearance;
    app.installEventFilter(&appearance);
    QTemporaryDir files;
    if (!files.isValid()) return 3;
    QDir().mkpath(files.path() + "/16x9");
    QDir().mkpath(files.path() + "/5x4");
    const auto widePaths = wallpaperPresetPaths(files.path(), "Test", false);
    const auto compactPaths = wallpaperPresetPaths(files.path(), "Test", true);
    QImage wide(3840, 2160, QImage::Format_RGB32);
    wide.fill(Qt::green);
    {
        QPainter painter(&wide);
        painter.fillRect(0, 0, 960, wide.height(), Qt::red);
        painter.fillRect(2880, 0, 960, wide.height(), Qt::blue);
    }
    QImage standard(1920, 1080, QImage::Format_RGB32);
    standard.fill(Qt::yellow);
    QImage compact(3840, 3072, QImage::Format_RGB32);
    compact.fill(Qt::cyan);
    if (!wide.save(widePaths[0]) || !standard.save(widePaths[1]) ||
        !compact.save(compactPaths[0])) return 4;
    if (loadWallpaper(widePaths).size()!=wide.size() ||
        loadWallpaper(compactPaths).size()!=compact.size()) return 5;
    const auto thumbnail = loadWallpaper(wallpaperPresetPaths(files.path(), "Test", false, true), 128);
    if (thumbnail.width()!=128 || thumbnail.pixelColor(10,10)!=QColor(Qt::yellow)) return 6;
    if (scaleWallpaper(wide, wide.size(), 100).cacheKey()!=wide.cacheKey()) return 7;
    const auto zoomed = scaleWallpaper(wide, QSize(1280,1024), 180);
    if (zoomed.size()!=QSize(1280,1024) || zoomed.pixelColor(0,512)!=QColor(Qt::green) ||
        zoomed.pixelColor(1279,512)!=QColor(Qt::green)) return 8;

    WallpaperSource source;
    source.setPaths(widePaths);
    WallpaperFrame frame;
    if (!frame.prepare(source, 1, QSizeF(960,540), 2.0, 100) ||
        frame.pixmap.size()!=QSize(1920,1080) || frame.pixmap.devicePixelRatio()!=2.0) return 9;
    const auto key = frame.pixmap.cacheKey();
    source.release();
    if (!QFile::rename(widePaths[0], widePaths[0]+".temporary") ||
        !QFile::rename(widePaths[1], widePaths[1]+".temporary")) return 10;
    if (!frame.prepare(source, 1, QSizeF(960,540), 2.0, 100) || frame.pixmap.cacheKey()!=key) return 11;
    if (!QFile::rename(widePaths[0]+".temporary", widePaths[0]) ||
        !QFile::rename(widePaths[1]+".temporary", widePaths[1])) return 12;
    if (!frame.prepare(source, 1, QSizeF(960,540), 2.0, 180) || frame.pixmap.cacheKey()==key) return 13;
    if (!frame.prepare(source, 1, QSizeF(1280,1024), 1.0, 100) ||
        frame.pixmap.size()!=QSize(1280,1024)) return 14;
    if (!QFile::remove(widePaths[0]) || loadWallpaper(widePaths).size()!=standard.size()) return 15;

    QTabBar tabs;
    tabs.addTab(QStringLiteral("ГЛАВНАЯ"));
    tabs.addTab("STANDOFF 2");
    tabs.setCurrentIndex(0);
    if (!wallpaperHomeTab(&tabs)) return 16;
    tabs.setCurrentIndex(1);
    if (wallpaperHomeTab(&tabs)) return 17;
    tabs.removeTab(0);
    if (wallpaperHomeTab(&tabs)) return 18;

    QWidget frameWidget;
    frameWidget.setObjectName("OriginalSettingsFrame");
    frameWidget.setAttribute(Qt::WA_DontShowOnScreen);
    frameWidget.resize(748,500);
    frameWidget.show();
    app.processEvents();
    auto painted = frameWidget.grab().toImage();
    const auto center = painted.pixelColor(painted.width()/2, painted.height()/2);
    if (center.red() < center.green()+40 || center.red() < center.blue()+40) {
        std::printf("Settings image not visible: #%08x\n", center.rgba());
        return 19;
    }
    const QString realRoot = qEnvironmentVariable("APOLOGY_REAL_BACKGROUND_ROOT");
    if (!realRoot.isEmpty()) {
        for (const auto *name : {"Fallen-Angel", "Fenrir", "Memento-Mori", "Cathedral", "Shinto"}) {
            for (bool compactVariant : {false, true}) {
                const auto paths = wallpaperPresetPaths(realRoot, QString::fromLatin1(name), compactVariant);
                WallpaperSource realSource;
                realSource.setPaths(paths);
                const auto &image = realSource.get();
                if (image.size()!=QSize(3840, compactVariant ? 3072 : 2160)) return 20;
                WallpaperFrame realFrame;
                const QSize size = compactVariant ? QSize(1280,1024) : QSize(1920,1080);
                if (!realFrame.prepare(realSource, 1, QSizeF(size), 1.0, 100) ||
                    realFrame.pixmap.size()!=size) return 21;
                std::printf("%s: %dx%d, RGB tint %s\n", name,
                            image.width(), image.height(), realFrame.monochrome ? "available" : "original colors");
            }
        }
        WallpaperSource realSettings;
        realSettings.setPaths({realRoot + "/settings.png"});
        if (realSettings.get().size()!=QSize(3000,2000)) return 22;
        WallpaperFrame realSettingsFrame;
        if (!realSettingsFrame.prepare(realSettings, 1, QSizeF(748,500), 1.0, 100)) return 23;
        puts("OK: all 11 installed PNG files decoded and scaled by the client code.");
    }
    puts("OK: 4K wide/compact sources, fallback, zoom, physical DPR, cache reuse, game-tab gate and settings paint.");
    return 0;
}
