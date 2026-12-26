#pragma once

#include <QCheckBox>
#include <QColorDialog>
#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFormLayout>
#include <QMenu>
#include <QRegularExpression>
#include <QStackedWidget>
#include <QTextStream>
#include <QFileDialog>
#include <QPainterPath>
#include <QDir>
#include <QTimer>
#include <QSpinBox>
#include <QSaveFile>

#include "dragon.h"
#include "wallpaper.h"

struct ApologyPalette {
    QColor accent;
    QColor metal;
};

inline const QStringList apologyThemes{
    "Obsidian", "Dragon Blood", "Royal Gold", "Amethyst", QStringLiteral("Custom · Свои цвета")
};

inline ApologyPalette apologyPalette(int index, QColor primary, QColor secondary) {
    switch (index) {
    case 1: return {QColor("#cd7882"), QColor("#70404a")};
    case 2: return {QColor("#c6a979"), QColor("#746044")};
    case 3: return {QColor("#b69bd6"), QColor("#584269")};
    case 4: return {primary, secondary};
    default: return {QColor("#c9c7d1"), QColor("#64616f")};
    }
}

inline QString apologyStyle(const ApologyPalette &colors) {
    const auto tint = [colors](int base, double amount) {
        return QColor(int(base + colors.metal.red() * amount),
                      int(base + colors.metal.green() * amount),
                      int(base + colors.metal.blue() * amount)).name();
    };
    return QStringLiteral(R"(
        QWidget { color:#eeeaf0; font-family:"Segoe UI"; }
        QWidget#XantaresTitleBar, QWidget#XantaresSidebar, QWidget#OriginalSettingsHeader {
            background:%4; border-bottom:1px solid %2;
        }
        QWidget#XantaresSidebar { border:0; border-left:1px solid %2; }
        QWidget#OriginalSettingsFrame, QDialog, QWidget#KeymapOriginalPanel,
        QWidget#KeymapElementSettings, QWidget#ApologyAppearance {
            background-color:qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 %3,stop:1 %4);
            border:1px solid %2; border-radius:4px;
        }
        QWidget#ApologyAppearance { border:0; background:transparent; }
        QWidget#OriginalSettingsHeader QLabel { color:%1; }
        QLabel { background:transparent; }
        QLabel[feedback="true"] { color:%1; }
        QPushButton, QToolButton, QLineEdit, QComboBox, QAbstractSpinBox {
            color:#eeeaf0; background-color:%4; border:1px solid %2;
            border-radius:4px; padding:2px 9px;
        }
        QPushButton, QToolButton { background-color:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 %5,stop:1 %3); }
        QPushButton:hover, QToolButton:hover, QComboBox:hover, QLineEdit:focus, QAbstractSpinBox:focus {
            border-color:%1; background-color:#2b2534;
        }
        QPushButton[accent="true"], QPushButton:checked, QToolButton:checked {
            color:%1; border-color:%2; background-color:#2e2837;
        }
        QPushButton:disabled, QToolButton:disabled { color:#9b929f; border-color:#3a3543; }
        QWidget#XantaresTitleBar QAbstractButton, QWidget#XantaresSidebar QAbstractButton {
            border:1px solid transparent; border-radius:3px; background:transparent;
        }
        QWidget#XantaresTitleBar QAbstractButton:hover, QWidget#XantaresSidebar QAbstractButton:hover {
            border-color:%2; background-color:#262131;
        }
        QTabBar::tab { color:#c5bfcc; background:#16141e; border:1px solid #403947; padding:6px 13px; }
        QTabBar::tab:selected { color:%1; background:#24202c; border-bottom:2px solid %1; }
        QRadioButton#SettingsNav0, QRadioButton#SettingsNav1, QRadioButton#SettingsNav2,
        QRadioButton#SettingsNav3, QRadioButton#SettingsNav4, QRadioButton#SettingsNav5,
        QRadioButton#SettingsNav6 { color:#bfb7c8; }
        QRadioButton:checked { color:%1; }
        QCheckBox { color:#e3dce8; spacing:9px; }
        QCheckBox::indicator { width:15px; height:15px; border:1px solid %2; border-radius:3px; background:#14121a; }
        QCheckBox::indicator:checked { background:%1; border-color:%1; }
        QMenu, QComboBox QAbstractItemView { color:#eeeaf0; background:#1e1a25; border:1px solid %2; padding:4px; }
        QMenu::item:selected, QComboBox QAbstractItemView::item:selected { color:%1; background:#322a3c; }
        QScrollBar:vertical { width:7px; background:#17141e; margin:0; }
        QScrollBar::handle:vertical { background:%2; min-height:24px; border-radius:3px; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
        QProgressBar { background:#16131d; border:1px solid %2; border-radius:2px; color:#eeeaf0; text-align:center; }
        QProgressBar::chunk { background:%1; }
        QPushButton#SwapSize { background:transparent; border:0; color:%1; }
        QLabel#ProfileStatus { color:%1; }
    )").arg(colors.accent.name(), colors.metal.name(),tint(18,.20),tint(12,.11),tint(23,.28));
}

class ApologyAppearance final : public QObject {
public:
    explicit ApologyAppearance(QObject *parent)
        : QObject(parent), settings(profileFile(), QSettings::IniFormat),
          theme(qBound(0, settings.value("appearance/theme",0).toInt(),4)),
          primary(settings.value("appearance/primary",QColor("#b9c2d3")).value<QColor>()),
          secondary(settings.value("appearance/secondary",QColor("#545467")).value<QColor>()),
          rgb(settings.value("appearance/rgb",false).toBool()),
          animated(settings.value("appearance/animated",true).toBool()),
          speed(qBound(1,settings.value("appearance/speed",32).toInt(),100)),
          glow(qBound(0,settings.value("appearance/glow",28).toInt(),100)) {
        QApplication::setApplicationDisplayName("Apology");
        const auto icon = apologyIconPixmap(128);
        QApplication::setWindowIcon(QIcon(icon));
        timer.setInterval(42);
        connect(&timer, &QTimer::timeout, this, [this] {
            if (!homeSurfaceActive() || qApp->applicationState() != Qt::ApplicationActive) {
                timer.stop();
                return;
            }
            phase += 0.002 + speed * .00021;
            if (phase >= 1) phase -= 1;
            if (home && home->isVisible()) home->update();
            if (brand && brand->isVisible() && rgb) brand->update();
            if (sample && sample->isVisible()) sample->update();
        });
        connect(qApp, &QGuiApplication::applicationStateChanged, this, [this] { updateTimer(); });
        QTimer::singleShot(0, this, [this] { restyle(); });
        reloadBackground();
        const auto directory = backgroundDirectory();
        settingsWallpaper.setPaths({directory + "/settings.png", directory + "/settings.jpg",
                                    directory + "/settings.webp"});
    }

    bool handle(QWidget *widget, QEvent *event) {
        const auto type = event->type();
        const auto &id = widget->objectName();
        const auto *className = widget->metaObject()->className();
        const bool bootView = qstrcmp(className,"bs::ui::BootView") == 0;
        if (type == QEvent::Paint) {
            if (id == "OriginalSettingsFrame" && !paintingSettings && settingsWallpaper.available()) {
                paintingSettings = true;
                QCoreApplication::sendEvent(widget, event);
                paintingSettings = false;
                drawSettingsBackground(widget);
                return true;
            }
            if (id == "XantaresHome" && !wallpaperHomeTab(tabs)) return true;
            if (id == "XantaresHome" || id == "AppLaunchBackdrop" || bootView) {
                drawHome(widget);
                return true;
            }
            if (id == "XantaresTitleBar" || id == "XantaresSidebar") {
                drawChrome(widget, id == "XantaresSidebar");
                return true;
            }
            if (id == "XantaresTabs") {
                if (auto *tabs = qobject_cast<QTabBar *>(widget)) {
                    drawTabs(tabs);
                    return true;
                }
            }
            if (id == "XantaresOriginalMenu" && !paintingMenu) {
                paintingMenu = true;
                QCoreApplication::sendEvent(widget, event);
                paintingMenu = false;
                drawMenuFinish(widget);
                return true;
            }
            if (id == "XantaresNotification" && !paintingNotification) {
                paintingNotification = true;
                QCoreApplication::sendEvent(widget, event);
                paintingNotification = false;
                drawNotificationBrand(widget);
                return true;
            }
            if (id == "XantaresRgbBrand" || id == "AboutAnimatedBrand") {
                drawBrand(widget);
                return true;
            }
            if (id == "ApologySample") {
                drawSample(widget);
                return true;
            }
            if (id.startsWith("SettingsNav")) {
                if (const auto *button = qobject_cast<QAbstractButton *>(widget)) {
                    drawNavigation(button);
                    return true;
                }
            }
            return false;
        }
        if (type == QEvent::WindowTitleChange || type == QEvent::Show) renameWindow(widget);
        if (id == "XantaresHome" || id == "XantaresRgbBrand" || id == "ApologySample") {
            if (type == QEvent::Show) {
                if (id == "XantaresHome") home = widget;
                else if (id == "XantaresRgbBrand") brand = widget;
                else sample = widget;
                QTimer::singleShot(0, this, [this] { updateTimer(); });
            }
            if (type == QEvent::Hide || type == QEvent::Close)
                QTimer::singleShot(0, this, [this] { updateTimer(); });
        }
        if (type != QEvent::Show) return false;
        if (id == "XantaresTabs") {
            if (auto *bar = qobject_cast<QTabBar *>(widget); bar && tabs != bar) {
                if (tabs) QObject::disconnect(tabs, nullptr, this, nullptr);
                tabs = bar;
                connect(bar, &QTabBar::currentChanged, this, [this] {
                    updateTimer();
                    if (homeSurfaceActive()) home->update();
                });
                updateTimer();
            }
        }
        if (bootView) boot = widget;
        if (widget->isWindow()) QTimer::singleShot(0, widget, [widget] { syncWindowsTitle(widget); });
        if (id == "AboutPage")
            QTimer::singleShot(0, widget, [this, widget] { addSettings(widget); });
        if (id == "XantaresSettingsOverlay" || id == "KeymapOriginalPanel" || id == "XantaresOriginalMenu" ||
            qstrcmp(widget->metaObject()->className(), "bs::ui::MainWindow") == 0) {
            QTimer::singleShot(0, widget, [this, widget] {
                polishSurface(widget);
                for (auto *child : widget->findChildren<QWidget *>()) rebrand(child);
            });
        }
        if (id == "XanResolutionPanel" || id == "XanAndroidDensity" || id == "XanSensitivityPresets" ||
            id == "XanCrosshairProfiles")
            styleExtension(widget);
        rebrand(widget);
        return false;
    }

private:
    ApologyPalette palette() const { return apologyPalette(theme, primary, secondary); }

    QColor liveAccent() const {
        if (!rgb) return palette().accent;
        return QColor::fromHslF(float(phase), 0.43f, 0.71f);
    }

    static QString visibleName(QString text) {
        return text.replace("B.I.O XANTARES", QStringLiteral("Оформление"), Qt::CaseInsensitive)
            .replace("XANTARES", "Apology", Qt::CaseInsensitive)
            .replace("BlueStacks", "Apology", Qt::CaseInsensitive);
    }

    static void renameWindow(QWidget *widget) {
        if (!widget->isWindow()) return;
        const auto name = widget->windowTitle();
        const auto display = widget->objectName() == "XantaresNotification" ? QStringLiteral("Apology")
                                                                          : visibleName(name);
        if (display != name) widget->setWindowTitle(display);
        // The executable and the Qt application name remain the configuration identifiers.
    }

    static void syncWindowsTitle(QWidget *widget) {
        if (!widget->isVisible() || !widget->windowHandle()) return;
        const HWND handle = reinterpret_cast<HWND>(widget->winId());
        wchar_t text[300]{};
        GetWindowTextW(handle,text,300);
        const auto title = QString::fromWCharArray(text);
        if (title.contains("XANTARES",Qt::CaseInsensitive) || title.contains("BlueStacks",Qt::CaseInsensitive)) {
            QString display = visibleName(title);
            if (display.endsWith(" - Apology") && display.startsWith("Apology"))
                display.chop(10);
            SetWindowTextW(handle,reinterpret_cast<LPCWSTR>(display.utf16()));
        }
    }

    void rebrand(QWidget *widget) {
        const auto &id = widget->objectName();
        const auto languageRussian = [](const QString &label) {
            return label.contains(QRegularExpression(QStringLiteral("[А-Яа-яЁё]")));
        };
        if (auto *label = qobject_cast<QLabel *>(widget)) {
            const auto old = label->text();
            if (old == "NO EQUALS") label->hide();
            else if (!old.isEmpty() && !old.contains('<') && visibleName(old) != old)
                label->setText(visibleName(old));
            if (widget->parentWidget() && widget->parentWidget()->objectName() == "OriginalSettingsHeader") {
                if (!label->pixmap().isNull()) label->setPixmap(apologyIconPixmap(20));
                else if (!old.isEmpty()) {
                    auto font = titleFont(17);
                    label->setFont(font);
                }
            }
        }
        if (auto *button = qobject_cast<QAbstractButton *>(widget)) {
            const auto old = button->text();
            if (id == "SettingsNav4") {
                const auto *other = button->parentWidget()->findChild<QAbstractButton *>("SettingsNav0");
                button->setText(!other || languageRussian(other->text()) ? QStringLiteral("Оформление") : "Appearance");
            } else if (visibleName(old) != old) {
                button->setText(visibleName(old));
            }
        }
        if (id == "XantaresRgbBrand" || id == "AboutAnimatedBrand")
            widget->setAccessibleName("Apology");
        const auto tooltip = widget->toolTip();
        if (visibleName(tooltip) != tooltip) widget->setToolTip(visibleName(tooltip));
        if (auto *button = qobject_cast<QToolButton *>(widget)) {
            const auto caption = button->text() + "|" + button->accessibleName() + "|" + button->toolTip();
            if (button->parentWidget() && caption.contains("Standoff 2", Qt::CaseInsensitive)) {
                for (auto *w = button->parentWidget(); w; w = w->parentWidget()) {
                    if (w->objectName() == "XantaresHome") {
                        QPixmap appIcon(64,64);
                        appIcon.fill(Qt::transparent);
                        QPainter p(&appIcon);
                        p.setRenderHint(QPainter::Antialiasing);
                        p.setPen(QPen(palette().metal,1.3));
                        p.setBrush(QColor("#211d29"));
                        p.drawRoundedRect(QRect(3,3,57,57),8,8);
                        p.setPen(palette().accent);
                        p.setFont(titleFont(21));
                        p.drawText(appIcon.rect(),Qt::AlignCenter,"S2");
                        button->setIcon(QIcon(appIcon));
                        break;
                    }
                }
            }
        }
    }

    void polishSurface(QWidget *widget) {
        QString style = apologyStyle(palette());
        if (widget->objectName() == "XantaresSettingsOverlay") {
            if (auto *frame = widget->findChild<QWidget *>("OriginalSettingsFrame")) {
                frame->setAttribute(Qt::WA_StyledBackground);
                frame->setStyleSheet(style);
            }
        } else if (widget->objectName() == "KeymapOriginalPanel" ||
                   widget->objectName() == "XantaresOriginalMenu" ||
                   qstrcmp(widget->metaObject()->className(), "bs::ui::MainWindow") == 0) {
            widget->setStyleSheet(style);
        }
        for (auto *extension : widget->findChildren<QWidget *>()) {
            if (extension->property("apologyBaseStyle").isValid())
                styleExtension(extension);
        }
    }

    void styleExtension(QWidget *widget) {
        if (!widget->property("apologyBaseStyle").isValid())
            widget->setProperty("apologyBaseStyle",widget->styleSheet());
        widget->setStyleSheet(widget->property("apologyBaseStyle").toString() + apologyStyle(palette()));
    }

    bool homeSurfaceActive() const {
        return home && home->isVisible() && !home->window()->isMinimized() &&
               wallpaperHomeTab(tabs);
    }

    void updateTimer() {
        const bool onHome = homeSurfaceActive();
        if (!onHome) {
            timer.stop();
            background.release();
            compactBackground.release();
            return;
        }
        const bool needsFrames = (rgb || (animated && glow > 0)) &&
                                 qApp->applicationState() == Qt::ApplicationActive;
        if (needsFrames && !timer.isActive()) timer.start();
        else if (!needsFrames && timer.isActive()) timer.stop();
    }

    void persist() {
        settings.setValue("appearance/theme", theme);
        settings.setValue("appearance/primary", primary);
        settings.setValue("appearance/secondary", secondary);
        settings.setValue("appearance/rgb", rgb);
        settings.setValue("appearance/animated", animated);
        settings.setValue("appearance/speed", speed);
        settings.setValue("appearance/glow", glow);
        settings.setValue("background/index", backdrop);
        settings.setValue("background/scale", backdropScale);
        settings.setValue("background/opacity", backdropOpacity);
        settings.setValue("background/originalColors", originalColors);
        settings.sync();
    }

    void repaintDecorations() {
        if (home) home->update();
        if (brand) brand->update();
        if (sample) sample->update();
        updateTimer();
    }

    void restyle() {
        const auto sharedStyle = apologyStyle(palette());
        qApp->setProperty("apologyStyle", sharedStyle);
        qApp->setStyleSheet(sharedStyle);
        for (auto *w : QApplication::topLevelWidgets()) {
            if (w->isVisible()) polishSurface(w);
        }
        if (sample) sample->parentWidget()->setStyleSheet(apologyStyle(palette()));
        repaintDecorations();
    }

    static QFont titleFont(int pixels) {
        QFont font("Georgia");
        font.setPixelSize(pixels);
        font.setLetterSpacing(QFont::AbsoluteSpacing, pixels > 25 ? 4 : 1.6);
        return font;
    }

    void drawBrand(QWidget *widget) const {
        QPainter p(widget);
        p.setRenderHint(QPainter::Antialiasing);
        p.setFont(titleFont(qBound(16,widget->height() * 58 / 100,36)));
        p.setPen(liveAccent().lighter(115));
        p.drawText(widget->rect(), Qt::AlignCenter, "Apology");
    }

    void drawChrome(QWidget *widget, bool side) const {
        QPainter p(widget);
        QLinearGradient surface(widget->rect().topLeft(),side ? widget->rect().bottomLeft()
                                                              : widget->rect().topRight());
        surface.setColorAt(0,QColor("#201c28"));
        surface.setColorAt(.56,QColor("#13111a"));
        surface.setColorAt(1,QColor("#1c1823"));
        p.fillRect(widget->rect(),surface);
        p.setPen(palette().metal);
        if (side) p.drawLine(widget->rect().topLeft(),widget->rect().bottomLeft());
        else p.drawLine(widget->rect().bottomLeft(),widget->rect().bottomRight());
    }

    void drawMenuFinish(QWidget *widget) const {
        QPainter p(widget);
        p.setRenderHint(QPainter::Antialiasing);
        const auto r = widget->rect().adjusted(1,1,-2,-2);
        p.setPen(QPen(palette().metal,1));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(r,5,5);
        p.drawLine(12,r.center().y(),r.right()-12,r.center().y());
        p.setPen(palette().accent);
        dragonStroke(p, {{6.0,15.0},{6.0,6.0},{15.0,6.0}});
        dragonStroke(p, {{double(r.right()-14),double(r.bottom()-5)},
                         {double(r.right()-5),double(r.bottom()-5)},
                         {double(r.right()-5),double(r.bottom()-14)}});
    }

    void drawTabs(QTabBar *tabs) const {
        QPainter p(tabs);
        p.setRenderHint(QPainter::Antialiasing);
        QFont type("Segoe UI");
        type.setWeight(QFont::DemiBold);
        type.setPixelSize(13);
        p.setFont(type);
        for (int i=0; i<tabs->count(); ++i) {
            if (!tabs->isTabVisible(i)) continue;
            auto rect = tabs->tabRect(i).adjusted(1,3,-2,-2);
            const bool selected = tabs->currentIndex() == i;
            p.setBrush(QColor(selected ? "#2a2433" : "#191621"));
            p.setPen(QPen(selected ? palette().metal : QColor("#3a3444"),1));
            p.drawRoundedRect(rect,3,3);
            p.setPen(selected ? palette().accent.lighter(110) : QColor("#c6bdcb"));
            p.drawText(rect.adjusted(12,0,-28,0),Qt::AlignLeft|Qt::AlignVCenter,
                       p.fontMetrics().elidedText(visibleName(tabs->tabText(i)),Qt::ElideRight,
                                                  qMax(1,rect.width()-40)));
            if (selected) {
                p.setPen(QPen(palette().accent,1));
                p.drawLine(rect.bottomLeft()+QPoint(4,0),rect.bottomRight()-QPoint(4,0));
            }
        }
    }

    void drawNavigation(const QAbstractButton *button) const {
        QPainter p(const_cast<QAbstractButton *>(button));
        p.setRenderHint(QPainter::Antialiasing);
        const auto colors = palette();
        const bool selected=button->isChecked() && !button->property("apologyCpuPageActive").toBool();
        const auto r = QRectF(button->rect()).adjusted(0,0,-1,-1);
        if (selected || button->underMouse() || button->hasFocus()) {
            auto fill = colors.metal;
            fill.setAlpha(selected ? 49 : 24);
            p.fillRect(r, fill);
        }
        if (selected) {
            p.setPen(Qt::NoPen);
            p.setBrush(colors.accent);
            p.drawPolygon(QPolygonF{{2,r.center().y()},{6,r.center().y()-4},
                                    {10,r.center().y()},{6,r.center().y()+4}});
        }
        QFont font("Segoe UI");
        font.setPixelSize(14);
        font.setWeight(selected ? QFont::DemiBold : QFont::Normal);
        p.setFont(font);
        p.setPen(selected ? colors.accent.lighter(120) : QColor("#cac2ce"));
        p.drawText(r.adjusted(16,0,-7,0), Qt::AlignVCenter|Qt::AlignLeft, button->text());
    }

    void drawNotificationBrand(QWidget *widget) const {
        QPainter p(widget);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#17151e"));
        p.drawRoundedRect(QRectF(9,9,52,52),8,8);
        static const auto icon = apologyIconPixmap(44);
        p.drawPixmap(13,13,icon);
        p.fillRect(QRect(65,8,qMax(0,widget->width()-72),24),QColor("#17151e"));
        p.setFont(titleFont(16));
        p.setPen(palette().accent.lighter(115));
        p.drawText(QRect(70,8,widget->width()-78,24),Qt::AlignLeft|Qt::AlignVCenter,"Apology");
        if (boot && boot->isVisible()) {
            p.fillRect(QRect(66,32,qMax(0,widget->width()-74),16),QColor("#17151e"));
            QFont type("Segoe UI");
            type.setPixelSize(12);
            p.setFont(type);
            p.setPen(QColor("#d8cfdf"));
            p.drawText(QRect(70,32,widget->width()-78,16),Qt::AlignLeft|Qt::AlignVCenter,
                       QStringLiteral("Загрузка Android…"));
        }
    }

    static QString backgroundDirectory() {
        return QFileInfo(profileFile()).absolutePath() + "/backgrounds";
    }

    static QString backgroundPath(int index) {
        static const QStringList names{"", "Fallen-Angel.png", "Fenrir.jpg", "Memento-Mori.jpg",
                                       "Cathedral.png", "Shinto.png", "custom.png"};
        return backgroundDirectory() + "/" + names.value(index);
    }

    static QStringList presetPaths(int index, bool compact, bool thumbnail = false) {
        static const QStringList names{"", "Fallen-Angel", "Fenrir", "Memento-Mori", "Cathedral", "Shinto"};
        if (index < 1 || index > 5) return {};
        return wallpaperPresetPaths(backgroundDirectory(), names.at(index), compact, thumbnail);
    }

    static QImage readPreset(int index, bool compact, int limit) {
        return loadWallpaper(presetPaths(index, compact, limit <= 128), limit);
    }

    void reloadBackground() {
        auto wide = presetPaths(backdrop, false);
        if (backdrop) wide.append(backgroundPath(backdrop));
        background.setPaths(wide);
        compactBackground.setPaths(presetPaths(backdrop, true));
        homeFrame.clear();
        launchFrame.clear();
        previewFrame.clear();
    }

    bool drawBackground(QPainter &p, QRectF area, WallpaperFrame &cache, bool allowBuild = true) {
        if (area.isEmpty()) return false;
        const qreal dpr = p.device()->devicePixelRatioF();
        WallpaperFrame *frame = &cache;
        if (!allowBuild) {
            if (!cache.matches(area.size(), dpr, backdropScale)) {
                if (!homeFrame.matches(area.size(), dpr, backdropScale)) return false;
                frame = &homeFrame;
            }
        } else {
            // The geometric mean of 5:4 and 16:9 minimizes the crop between variants.
            const bool compact = area.width() / area.height() < 1.490711985;
            const bool preferCompact = compactBackground.available() &&
                                       (compact || !background.available());
            auto &first = preferCompact ? compactBackground : background;
            auto &second = preferCompact ? background : compactBackground;
            if ((!first.available() || !cache.prepare(first, preferCompact ? 2 : 1,
                                                      area.size(), dpr, backdropScale)) &&
                (!second.available() || !cache.prepare(second, preferCompact ? 1 : 2,
                                                       area.size(), dpr, backdropScale)))
                return false;
        }
        p.save();
        p.setClipRect(area);
        p.setOpacity(backdropOpacity / 100.0);
        p.drawPixmap(area.topLeft(), frame->pixmap);
        if (rgb && frame->monochrome && !originalColors) {
            p.setCompositionMode(QPainter::CompositionMode_SoftLight);
            p.fillRect(area, liveAccent());
        }
        p.restore();
        return true;
    }

    void drawSettingsBackground(QWidget *widget) {
        const QRectF area(widget->rect());
        if (area.isEmpty()) return;
        const qreal dpr = widget->devicePixelRatioF();
        if (!settingsFrame.prepare(settingsWallpaper, 1, area.size(), dpr, 100)) return;
        // Only the window-sized raster is needed after the background has been prepared.
        settingsWallpaper.release();
        QPainter painter(widget);
        QPainterPath clip;
        clip.addRoundedRect(area.adjusted(1, 1, -1, -1), 3, 3);
        painter.setClipPath(clip);
        painter.setOpacity(0.40);
        painter.drawPixmap(area.topLeft(), settingsFrame.pixmap);
    }

    void drawHome(QWidget *widget) {
        QPainter p(widget);
        p.setRenderHint(QPainter::Antialiasing);
        const auto r = QRectF(widget->rect());
        p.fillRect(r, QColor("#0d0c12"));
        const auto center = QPointF(r.width() * .54, r.height() * .51);
        const auto accent = liveAccent();
        const double pulse = animated ? .5 + .5 * std::sin(6.2831853 * phase) : .3;
        if (glow > 0) {
            QRadialGradient sheen(center, qMax(r.width()*.55,r.height()*.55));
            QColor core = accent.darker(145);
            core.setAlphaF(glow / 100.0 * (.26 + .08 * pulse));
            sheen.setColorAt(0, core);
            sheen.setColorAt(.66, QColor(44,29,62,24));
            sheen.setColorAt(1, QColor(0,0,0,0));
            p.fillRect(r, sheen);
        }
        const QRectF border = r.adjusted(17, 17, -17, -17);
        auto &cache = widget->objectName() == "XantaresHome" ? homeFrame : launchFrame;
        if (drawBackground(p, r, cache, wallpaperHomeTab(tabs))) {
            QLinearGradient shade(0,20,0,qMin(190.0,r.height()*.4));
            shade.setColorAt(0,QColor(13,12,18,222));
            shade.setColorAt(1,QColor(13,12,18,0));
            p.fillRect(r,shade);
        }
        auto edge = palette().metal;
        edge.setAlpha(108);
        p.setPen(QPen(edge, 1));
        p.setBrush(Qt::NoBrush);
        p.drawRect(border);
        p.setPen(QPen(accent, 1));
        for (const auto &corner : {border.topLeft(),border.topRight(),border.bottomLeft(),border.bottomRight()}) {
            const double sx = corner.x() < r.center().x() ? 1 : -1;
            const double sy = corner.y() < r.center().y() ? 1 : -1;
            dragonStroke(p, {corner + QPointF(sx*42,0),corner,corner + QPointF(0,sy*42)});
            dragonStroke(p, {corner + QPointF(sx*4,sy*17),
                             corner + QPointF(sx*4,sy*4),corner + QPointF(sx*17,sy*4)});
        }
    }

    void drawSample(QWidget *widget) {
        QPainter p(widget);
        QLinearGradient surface(widget->rect().topLeft(),widget->rect().bottomRight());
        surface.setColorAt(0,QColor("#100e17"));
        surface.setColorAt(.55,palette().metal.darker(287));
        surface.setColorAt(1,QColor("#100e17"));
        p.fillRect(widget->rect(), surface);
        p.setPen(QPen(palette().metal,1));
        p.drawRoundedRect(widget->rect().adjusted(0,0,-1,-1),4,4);
        const auto accent = liveAccent();
        const QPointF center = QRectF(widget->rect()).center();
        if (glow > 0) {
            QColor light = accent;
            light.setAlphaF(glow/100.0 * .25);
            QRadialGradient bloom(center,widget->width()*.26);
            bloom.setColorAt(0,light);
            bloom.setColorAt(1,QColor(0,0,0,0));
            p.fillRect(widget->rect().adjusted(1,1,-1,-1),bloom);
        }
        const QRectF sampleArea = QRectF(widget->rect()).adjusted(2,2,-2,-2);
        const QSizeF windowSize = home ? QSizeF(home->size()) : QSizeF(16,9);
        const QSizeF previewSize = windowSize.scaled(sampleArea.size(),Qt::KeepAspectRatio);
        drawBackground(p,QRectF(sampleArea.center()-QPointF(previewSize.width()/2,previewSize.height()/2),
                                previewSize), previewFrame);
    }

    void addSettings(QWidget *page) {
        auto *content = page->findChild<QWidget *>("settingsContent");
        if (!content || !content->layout() || content->findChild<QWidget *>("ApologyAppearance")) return;
        auto *base = content->layout();
        while (auto *item = base->takeAt(0)) {
            if (item->widget()) item->widget()->hide();
            delete item;
        }
        auto *panel = new QWidget(content);
        panel->setObjectName("ApologyAppearance");
        panel->setStyleSheet(apologyStyle(palette()));
        auto *layout = new QVBoxLayout(panel);
        layout->setContentsMargins(0,0,24,0);
        layout->setSpacing(10);
        auto *title = new QLabel(QStringLiteral("Оформление"),panel);
        title->setFont(titleFont(27));
        layout->addWidget(title);
        auto *swatch = new QWidget(panel);
        swatch->setObjectName("ApologySample");
        swatch->setFixedHeight(114);
        layout->addWidget(swatch);
        auto *form = new QFormLayout;
        form->setHorizontalSpacing(16);
        form->setVerticalSpacing(9);
        auto *themes = new QComboBox(panel);
        themes->addItems(apologyThemes);
        themes->setCurrentIndex(theme);
        themes->setAccessibleName(QStringLiteral("Тема оформления"));
        themes->setMinimumHeight(30);
        form->addRow(QStringLiteral("Тема"),themes);

        auto *colors = new QWidget(panel);
        auto *colorLayout = new QHBoxLayout(colors);
        colorLayout->setContentsMargins(0,0,0,0);
        for (bool secondaryColor : {false,true}) {
            auto *button = new QPushButton(secondaryColor ? QStringLiteral("Металл") :
                                           QStringLiteral("Акцент"),colors);
            button->setMinimumHeight(29);
            colorLayout->addWidget(button);
            connect(button,&QPushButton::clicked,panel,[this,panel,secondaryColor]{
                QColor &value = secondaryColor ? secondary : primary;
                const auto selected = QColorDialog::getColor(value,panel,QStringLiteral("Цвет темы"),
                                                             QColorDialog::DontUseNativeDialog);
                if (!selected.isValid()) return;
                value = selected;
                persist();
                restyle();
            });
        }
        colors->setVisible(theme == 4);
        form->addRow(QString(), colors);
        auto *rainbow = new QCheckBox(QStringLiteral("RGB-переливание"),panel);
        rainbow->setChecked(rgb);
        auto *effects = new QCheckBox(QStringLiteral("Декоративная анимация"),panel);
        effects->setChecked(animated);
        form->addRow(rainbow);
        const auto percent = [panel](int rangeMin, int value, const QString &label) {
            auto *spin = new QSpinBox(panel);
            spin->setRange(rangeMin,100);
            spin->setValue(value);
            spin->setSuffix(" %");
            spin->setAccessibleName(label);
            spin->setMinimumHeight(28);
            spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
            return spin;
        };
        auto *rate = percent(1,speed,QStringLiteral("Скорость переливания"));
        rate->setEnabled(rgb);
        auto *light = percent(0,glow,QStringLiteral("Интенсивность свечения"));
        form->addRow(QStringLiteral("Скорость переливания"),rate);
        form->addRow(QStringLiteral("Интенсивность свечения"),light);
        form->addRow(effects);
        auto *images = new QComboBox(panel);
        images->setIconSize(QSize(64,36));
        const QStringList imageNames{"Minimal","Fallen Angel","Fenrir","Memento Mori",
                                     "Cathedral","Shinto",QStringLiteral("Custom · Изображение")};
        const auto setThumbnail = [images](int index) {
            auto image = readPreset(index,false,128);
            if (image.isNull() && index) image = loadWallpaper(backgroundPath(index),128);
            if (!image.isNull()) images->setItemIcon(index,QIcon(QPixmap::fromImage(image)));
        };
        images->addItems(imageNames);
        for (int i=1;i<imageNames.size();++i) setThumbnail(i);
        images->setCurrentIndex(backdrop);
        form->insertRow(1,QStringLiteral("Фон"),images);
        auto *pick = new QPushButton(QStringLiteral("Загрузить изображение"),panel);
        form->insertRow(2,QString(),pick);
        pick->setVisible(backdrop == 6);
        auto *zoom = percent(100,backdropScale,QStringLiteral("Масштаб фона"));
        zoom->setRange(100,180);
        zoom->setValue(backdropScale);
        auto *opacity = percent(0,backdropOpacity,QStringLiteral("Прозрачность фона"));
        form->addRow(QStringLiteral("Масштаб фона"),zoom);
        form->addRow(QStringLiteral("Непрозрачность фона"),opacity);
        auto *keep = new QCheckBox(QStringLiteral("Сохранить цвета изображения"),panel);
        keep->setChecked(originalColors);
        form->addRow(keep);
        connect(images,&QComboBox::currentIndexChanged,panel,[this,pick](int i) {
            backdrop = i;
            pick->setVisible(i == 6);
            reloadBackground();
            persist();
            repaintDecorations();
        });
        connect(pick,&QPushButton::clicked,panel,[this,panel,setThumbnail] {
            const auto path = QFileDialog::getOpenFileName(panel,QStringLiteral("Выбрать фон"),{},
                                                          "Images (*.png *.jpg *.jpeg *.bmp)");
            if (path.isEmpty()) return;
            const auto image = loadWallpaper(path);
            QDir().mkpath(QFileInfo(backgroundPath(6)).absolutePath());
            QSaveFile file(backgroundPath(6));
            if (image.isNull() || !file.open(QIODevice::WriteOnly) || !image.save(&file,"PNG") || !file.commit()) {
                QMessageBox::warning(panel,QStringLiteral("Фон"),QStringLiteral("Не удалось сохранить изображение."));
                return;
            }
            reloadBackground();
            setThumbnail(6);
            repaintDecorations();
        });
        connect(zoom,&QSpinBox::valueChanged,panel,[this](int value) {
            backdropScale = value; persist(); repaintDecorations();
        });
        connect(opacity,&QSpinBox::valueChanged,panel,[this](int value) {
            backdropOpacity = value; persist(); repaintDecorations();
        });
        connect(keep,&QCheckBox::toggled,panel,[this](bool enabled) {
            originalColors = enabled; persist(); repaintDecorations();
        });
        layout->addLayout(form);
        layout->addStretch();
        base->addWidget(panel);
        connect(themes,&QComboBox::currentIndexChanged,panel,[this,colors](int index) {
            theme = index;
            colors->setVisible(theme == 4);
            persist();
            restyle();
        });
        connect(rainbow,&QCheckBox::toggled,panel,[this,rate](bool on) {
            rgb = on;
            rate->setEnabled(on);
            persist();
            repaintDecorations();
        });
        connect(effects,&QCheckBox::toggled,panel,[this](bool on) {
            animated = on;
            persist();
            repaintDecorations();
        });
        connect(rate,&QSpinBox::valueChanged,panel,[this](int value) {
            speed = value;
            persist();
        });
        connect(light,&QSpinBox::valueChanged,panel,[this](int value) {
            glow = value;
            persist();
            repaintDecorations();
        });
    }

    QSettings settings;
    int theme;
    QColor primary, secondary;
    bool rgb, animated;
    int speed, glow;
    double phase = .0;
    int backdrop = qBound(0,settings.value("background/index",0).toInt(),6);
    int backdropScale = qBound(100,settings.value("background/scale",100).toInt(),180);
    int backdropOpacity = qBound(0,settings.value("background/opacity",72).toInt(),100);
    bool originalColors = settings.value("background/originalColors",false).toBool();
    WallpaperSource background, compactBackground, settingsWallpaper;
    WallpaperFrame homeFrame, launchFrame, previewFrame, settingsFrame;
    QPointer<QTabBar> tabs;
    bool paintingSettings = false;
    bool paintingNotification = false;
    bool paintingMenu = false;
    QPointer<QWidget> home, brand, sample, boot;
    QTimer timer;
};
