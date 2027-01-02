#pragma once

#include "defaults_path.h"

#include <QAction>
#include <QActionEvent>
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
#include <QMessageBox>
#include <QRegularExpression>
#include <QStackedWidget>
#include <QTextStream>
#include <QFileDialog>
#include <QPainterPath>
#include <QDir>
#include <QTimer>
#include <QSpinBox>
#include <QSaveFile>
#include <QStyleFactory>
#include "gothic_style.h"

#include "dragon.h"
#include "fullscreen_toast.h"
#include "wallpaper.h"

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
          glow(qBound(0,settings.value("appearance/glow",28).toInt(),100)),
          fullscreenToast([this] { return palette(); }) {
        QApplication::setApplicationDisplayName("Apology");
        QApplication::setWindowIcon(apologyWindowIcon());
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
                                    directory + "/settings.webp", defaultAsset("backgrounds/settings.png")});
    }

    bool handle(QWidget *widget, QEvent *event) {
        const auto type = event->type();
        const auto &id = widget->objectName();
        const auto *className = widget->metaObject()->className();
        const bool bootView = qstrcmp(className,"bs::ui::BootView") == 0;
        // AboutPage may re-show stock children after a tab change or a delayed update.
        if (type == QEvent::Show && widget->parentWidget() &&
            widget->parentWidget()->objectName() == "settingsContent" &&
            widget->parentWidget()->property("apologyAppearanceOnly").toBool() &&
            id != "ApologyAppearance" && !widget->isWindow()) {
            widget->hide();
            return true;
        }
        if (type == QEvent::ActionAdded || type == QEvent::ActionChanged) {
            rebrandAction(static_cast<QActionEvent *>(event)->action());
        }
        if (type == QEvent::ToolTip) rebrandToolTip(widget);
        if (type == QEvent::Paint) {
            // Native status labels can change after Show, for example after the renderer exits.
            if (auto *label = qobject_cast<QLabel *>(widget)) rebrandLabel(label);
            if (id == "OriginalSettingsFrame" && !paintingSettings) {
                paintingSettings = true;
                QCoreApplication::sendEvent(widget, event);
                paintingSettings = false;
                drawSettingsBackground(widget);
                return true;
            }
            if (id == "XantaresHome" && !wallpaperHomeTab(tabs)) return true;
            if (id == "XantaresHome" || id == "AppLaunchBackdrop" || bootView) {
                drawHome(widget, (bootView || id == "AppLaunchBackdrop") && ownsLaunchBrand(widget));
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
                const bool painted = fullscreenToast.paintWidget(widget, event);
                paintingNotification = false;
                if (!painted) drawNotificationBrand(widget);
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
        if (type == QEvent::WindowTitleChange || type == QEvent::Show) {
            renameWindow(widget);
            if (widget->isWindow())
                QTimer::singleShot(0,widget,[widget] { syncWindowsTitle(widget); });
        }
        if (type == QEvent::WindowIconChange || type == QEvent::Show) setWindowBrandIcon(widget);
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
        if (id == "XantaresSettingsOverlay" || id == "RestartConfirmationOverlay" ||
            id == "RestartDialogFrame" || id == "KeymapOriginalPanel" || id == "XantaresOriginalMenu" ||
            qstrcmp(widget->metaObject()->className(), "bs::ui::MainWindow") == 0) {
            QTimer::singleShot(0, this, [this, safe=QPointer(widget)] {
                if (!safe) return;
                polishSurface(safe);
                for (auto *child : safe->findChildren<QWidget *>()) rebrand(child);
            });
        }
        rebrand(widget);
        return false;
    }

private:
    ApologyPalette palette() const { return apologyPalette(theme, primary, secondary); }

    QColor liveAccent() const {
        if (!rgb) return palette().accent;
        return QColor::fromHslF(float(phase), 0.43f, 0.71f);
    }

    static bool isAttribution(const QString &text) {
        static const QRegularExpression notice(QStringLiteral(
            R"(©|&copy;|&#(?:169|x0*a9);|\(c\)|\bcopyright\b|all rights reserved|все права защищены)"),
            QRegularExpression::CaseInsensitiveOption);
        return text.contains(notice);
    }

    static QString visibleName(const QString &text, bool windowTitle = false) {
        if (!text.contains("XANTARES",Qt::CaseInsensitive) &&
            !(windowTitle && text.contains("BlueStacks",Qt::CaseInsensitive))) return text;
        if (isAttribution(text)) return text;
        // Keep markup, URLs, paths and engine identifiers intact.
        static const QRegularExpression token(QStringLiteral(
            R"((?:<(?:"[^"]*"|'[^']*'|[^'">])*>)|(?:(?:[a-z][a-z0-9+.-]*://|www\.|[a-z]:[\\/]|\\\\)[^\s<>"]+)|(?<brand>(?<![\w@./\\])(?:B\.I\.O[ ]+XANTARES|XANTARES|BlueStacks)(?![\w/\\]|\.[\w])))"),
            QRegularExpression::CaseInsensitiveOption);
        auto tokens = token.globalMatch(text);
        QString display;
        qsizetype end = 0;
        while (tokens.hasNext()) {
            const auto match = tokens.next();
            display += QStringView(text).mid(end,match.capturedStart()-end);
            const auto brand = match.capturedView("brand");
            if (brand.isEmpty() || (!windowTitle && brand.compare(u"BlueStacks",Qt::CaseInsensitive)==0))
                display += match.capturedView();
            else if (brand.startsWith(u"B.I.O",Qt::CaseInsensitive))
                display += QStringLiteral("Оформление");
            else
                display += QStringLiteral("Apology");
            end = match.capturedEnd();
        }
        display += QStringView(text).mid(end);
        return display;
    }

    static QString brandedTitle(const QString &title) {
        const auto display = visibleName(title,true);
        // Qt can append the application display name to the native window caption.
        return display == "Apology - Apology" ? QStringLiteral("Apology") : display;
    }

    static void renameWindow(QWidget *widget) {
        if (!widget->isWindow()) return;
        const auto name = widget->windowTitle();
        auto display = brandedTitle(name);
        if (widget->objectName() == "XantaresNotification" && display.isEmpty())
            display = QStringLiteral("Apology");
        if (display != name) widget->setWindowTitle(display);
    }

    static void setWindowBrandIcon(QWidget *widget) {
        if (!widget->isWindow()) return;
        const bool engineWindow = QByteArrayView(widget->metaObject()->className()).startsWith("bs::ui::");
        if ((engineWindow || widget->objectName() == "XantaresNotification" ||
             qobject_cast<QMessageBox *>(widget)) &&
            widget->windowIcon().cacheKey() != apologyWindowIcon().cacheKey())
            widget->setWindowIcon(apologyWindowIcon());
    }

    static void syncWindowsTitle(QWidget *widget) {
        if (!widget->isVisible() || !widget->windowHandle()) return;
        const HWND handle = reinterpret_cast<HWND>(widget->winId());
        wchar_t text[300]{};
        GetWindowTextW(handle,text,300);
        const auto title = QString::fromWCharArray(text);
        const auto display = brandedTitle(title);
        if (title != display) SetWindowTextW(handle,reinterpret_cast<LPCWSTR>(display.utf16()));
    }

    static void rebrandLabel(QLabel *label) {
        const auto old = label->text();
        const auto display = visibleName(old);
        if (display != old) label->setText(display);
    }

    static void rebrandToolTip(QWidget *widget) {
        const auto tooltip = widget->toolTip();
        const auto display = visibleName(tooltip);
        if (display != tooltip) widget->setToolTip(display);
    }

    static void rebrandAction(QAction *action) {
        if (!action) return;
        const auto text = visibleName(action->text());
        const auto iconText = visibleName(action->iconText());
        const auto toolTip = visibleName(action->toolTip());
        const auto statusTip = visibleName(action->statusTip());
        const auto whatsThis = visibleName(action->whatsThis());
        if (text != action->text()) action->setText(text);
        if (iconText != action->iconText()) action->setIconText(iconText);
        if (toolTip != action->toolTip()) action->setToolTip(toolTip);
        if (statusTip != action->statusTip()) action->setStatusTip(statusTip);
        if (whatsThis != action->whatsThis()) action->setWhatsThis(whatsThis);
    }

    void rebrand(QWidget *widget) {
        const auto &id = widget->objectName();
        const auto languageRussian = [](const QString &label) {
            return label.contains(QRegularExpression(QStringLiteral("[А-Яа-яЁё]")));
        };
        if (auto *label = qobject_cast<QLabel *>(widget)) {
            const auto old = label->text();
            if (old == "NO EQUALS") label->hide();
            else rebrandLabel(label);
            if (widget->parentWidget() && widget->parentWidget()->objectName() == "OriginalSettingsHeader") {
                if (!label->pixmap().isNull()) label->setPixmap(apologyIconPixmap(20, label->devicePixelRatioF()));
                else if (!old.isEmpty()) {
                    auto font = gothic::heading(17);
                    label->setFont(font);
                }
            }
        }
        if (auto *button = qobject_cast<QAbstractButton *>(widget)) {
            const auto old = button->text();
            if (id == "SettingsNav4" && button->parentWidget()) {
                const auto *other = button->parentWidget()->findChild<QAbstractButton *>("SettingsNav0");
                button->setText(!other || languageRussian(other->text()) ? QStringLiteral("Оформление") : "Appearance");
            } else {
                const auto display = visibleName(old);
                if (display != old) button->setText(display);
            }
        }
        if (auto *menu = qobject_cast<QMenu *>(widget)) {
            const auto title = visibleName(menu->title());
            if (title != menu->title()) menu->setTitle(title);
        }
        for (auto *action : widget->actions()) rebrandAction(action);
        if (auto *box = qobject_cast<QMessageBox *>(widget)) {
            const auto text = visibleName(box->text());
            const auto info = visibleName(box->informativeText());
            const auto details = visibleName(box->detailedText());
            if (text != box->text()) box->setText(text);
            if (info != box->informativeText()) box->setInformativeText(info);
            if (details != box->detailedText()) box->setDetailedText(details);
        }
        if (id == "XantaresRgbBrand" || id == "AboutAnimatedBrand")
            widget->setAccessibleName("Apology");
        const auto accessibleName = widget->accessibleName();
        if (visibleName(accessibleName) != accessibleName)
            widget->setAccessibleName(visibleName(accessibleName));
        rebrandToolTip(widget);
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
                        p.drawPath(gothic::bevel(QRectF(3,3,57,57),8));
                        p.setPen(palette().accent);
                        p.setFont(gothic::heading(21));
                        p.drawText(appIcon.rect(),Qt::AlignCenter,"S2");
                        button->setIcon(QIcon(appIcon));
                        break;
                    }
                }
            }
        }
    }

    void polishSurface(QWidget *widget) {
        const auto style = qApp->styleSheet();
        if (widget->objectName() == "XantaresSettingsOverlay") {
            if (auto *frame = widget->findChild<QWidget *>("OriginalSettingsFrame")) {
                frame->setAttribute(Qt::WA_StyledBackground);
                frame->setStyleSheet(style);
            }
        } else if (widget->objectName() == "RestartConfirmationOverlay" ||
                   widget->objectName() == "RestartDialogFrame" ||
                   widget->objectName() == "KeymapOriginalPanel" ||
                   widget->objectName() == "XantaresOriginalMenu" ||
                   qstrcmp(widget->metaObject()->className(), "bs::ui::MainWindow") == 0) {
            widget->setStyleSheet(style);
        }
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
        if (!style) {
            style = new gothic::Style(QStyleFactory::create(qApp->style()->name()));
            qApp->setStyle(style);
        }
        const auto colors = palette();
        style->setTheme(colors, glow > 0);
        qApp->setPalette(gothic::qtPalette(qApp->palette(), colors));
        qApp->setStyleSheet(gothic::sheet(colors));
        for (auto *w : QApplication::topLevelWidgets()) {
            if (w->isVisible()) polishSurface(w);
        }
        repaintDecorations();
    }

    void drawBrand(QWidget *widget) const {
        QPainter p(widget);
        p.setRenderHint(QPainter::Antialiasing);
        p.setFont(gothic::heading(qBound(16,widget->height() * 58 / 100,36)));
        p.setPen(gothic::ink(liveAccent()));
        const QString text = QStringLiteral("Apology");
        const int textWidth = p.fontMetrics().horizontalAdvance(text);
        const int crestSize = qMin(32, widget->height() - 4);
        if (crestSize >= 16 && widget->width() >= textWidth + crestSize + 16) {
            const int left = (widget->width() - textWidth - crestSize - 8) / 2;
            p.drawPixmap(left, (widget->height() - crestSize) / 2,
                         apologyIconPixmap(crestSize, widget->devicePixelRatioF()));
            p.drawText(widget->rect().adjusted(left + crestSize + 8,0,0,0), Qt::AlignVCenter, text);
        } else {
            p.drawText(widget->rect(), Qt::AlignCenter, text);
        }
    }

    void drawChrome(QWidget *widget, bool side) const {
        QPainter p(widget);
        const auto colors = palette();
        const QRectF bounds(widget->rect());
        QLinearGradient surface(bounds.topLeft(), side ? bounds.topRight() : bounds.bottomLeft());
        surface.setColorAt(0, gothic::surface(colors, .28));
        surface.setColorAt(1, gothic::surface(colors));
        p.fillRect(bounds, surface);
        p.setPen(colors.metal);
        if (side) p.drawLine(bounds.topLeft(), bounds.bottomLeft());
        else gothic::rule(p, QPointF(0, bounds.bottom() - 1), bounds.bottomRight() - QPointF(0, 1), colors);
    }

    void drawMenuFinish(QWidget *widget) const {
        QPainter p(widget);
        const auto bounds = QRectF(widget->rect()).adjusted(1.5, 1.5, -1.5, -1.5);
        gothic::frame(p, bounds, palette());
        gothic::rule(p, QPointF(12, bounds.center().y()), QPointF(bounds.right() - 12, bounds.center().y()), palette());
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
            const auto rect = tabs->tabRect(i).adjusted(1,2,-1,-1);
            const bool selected = tabs->currentIndex() == i;
            const bool hover = tabs->underMouse() && rect.contains(tabs->mapFromGlobal(QCursor::pos()));
            const auto colors = palette();
            const bool enabled = tabs->isEnabled() && tabs->isTabEnabled(i);
            gothic::plate(p, rect, colors, selected, hover, selected && tabs->hasFocus(), enabled, glow > 0);
            p.setPen(!enabled ? QColor("#9d94a5") : selected ? gothic::ink(colors.accent) : QColor("#d4ccd9"));
            const auto textRect = rect.adjusted(12,0,-28,0);
            p.drawText(textRect,Qt::AlignLeft|Qt::AlignVCenter,
                       p.fontMetrics().elidedText(visibleName(tabs->tabText(i)),Qt::ElideRight,
                                                  qMax(1,textRect.width())));
        }
    }

    void drawNavigation(const QAbstractButton *button) const {
        QPainter p(const_cast<QAbstractButton *>(button));
        p.setRenderHint(QPainter::Antialiasing);
        const auto colors = palette();
        const bool selected = button->isChecked() && !button->property("apologyExtensionPageActive").toBool();
        const QRectF r = QRectF(button->rect()).adjusted(1,1,-1,-1);
        if (selected || button->underMouse() || button->hasFocus()) {
            const QRectF plate = r.adjusted(0,0,-2,0);
            gothic::plate(p, plate, colors, selected, button->underMouse(), button->hasFocus(),
                          button->isEnabled(), glow > 0);
        }
        if (selected) {
            p.setPen(Qt::NoPen);
            p.setBrush(gothic::ink(colors.accent));
            p.drawPolygon(gothic::diamond(QPointF(r.left()+8,r.center().y()),3,4));
        }
        QFont font("Segoe UI");
        font.setPixelSize(14);
        font.setWeight(selected ? QFont::DemiBold : QFont::Normal);
        p.setFont(font);
        p.setPen(selected ? gothic::ink(colors.accent) : QColor("#d4ccd9"));
        const QRectF label = r.adjusted(17,0,-8,0);
        p.drawText(label, Qt::AlignVCenter|Qt::AlignLeft,
                   p.fontMetrics().elidedText(button->text(), Qt::ElideRight, qMax(0, int(label.width()))));
    }

    void drawNotificationBrand(QWidget *widget) const {
        QPainter p(widget);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#17151e"));
        p.drawPath(gothic::bevel(QRectF(9,9,52,52),6));
        p.drawPixmap(13,13,apologyIconPixmap(44, widget->devicePixelRatioF()));
        p.fillRect(QRect(65,8,qMax(0,widget->width()-72),24),QColor("#17151e"));
        p.setFont(gothic::heading(16));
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
        auto paths = wallpaperPresetPaths(backgroundDirectory(), names.at(index), compact, thumbnail);
        paths.append(wallpaperPresetPaths(defaultAsset("backgrounds"), names.at(index), compact, thumbnail));
        return paths;
    }

    static QImage readPreset(int index, bool compact, int limit) {
        return loadWallpaper(presetPaths(index, compact, limit <= 128), limit);
    }

    void reloadBackground() {
        auto wide = presetPaths(backdrop, false);
        if (backdrop) wide.append(backgroundPath(backdrop));
        if (backdrop >= 1 && backdrop <= 5)
            wide.append(defaultAsset("backgrounds/" + QFileInfo(backgroundPath(backdrop)).fileName()));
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
        if (settingsFrame.prepare(settingsWallpaper, 1, area.size(), dpr, 100)) {
            settingsWallpaper.release();
            QPainter painter(widget);
            painter.setClipPath(gothic::bevel(area.adjusted(1, 1, -1, -1), 6));
            painter.setOpacity(.34);
            painter.drawPixmap(area.topLeft(), settingsFrame.pixmap);
        }
        QPainter painter(widget);
        gothic::frame(painter, area.adjusted(1.5, 1.5, -1.5, -1.5), palette());
    }

    static bool ownsLaunchBrand(QWidget *widget) {
        // The title bar already paints the crest and name.
        for (auto *titleBrand : widget->window()->findChildren<QWidget *>("XantaresRgbBrand"))
            if (titleBrand->isVisible() && titleBrand->width() > 0 && titleBrand->height() > 0) return false;
        for (auto *backdrop : widget->findChildren<QWidget *>("AppLaunchBackdrop"))
            if (backdrop->isVisible() && backdrop->width() >= 240 && backdrop->height() >= 140) return false;
        return true;
    }

    void drawHome(QWidget *widget, bool loading) {
        QPainter p(widget);
        p.setRenderHint(QPainter::Antialiasing);
        const auto r = QRectF(widget->rect());
        p.fillRect(r, gothic::surface(palette()));
        const auto center = QPointF(r.width() * .54, r.height() * .51);
        const auto accent = liveAccent();
        const double pulse = animated ? .5 + .5 * std::sin(6.2831853 * phase) : .3;
        if (glow > 0) {
            QRadialGradient sheen(center, qMax(r.width()*.55,r.height()*.55));
            QColor core = accent.darker(145);
            core.setAlphaF(glow / 100.0 * (.26 + .08 * pulse));
            sheen.setColorAt(0, core);
            auto rim = palette().metal;
            rim.setAlpha(24);
            sheen.setColorAt(.66, rim);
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
        auto colors = palette();
        colors.accent = accent;
        colors.metal.setAlpha(160);
        gothic::frame(p, border, colors, 32);
        if (loading && widget->width() >= 240 && widget->height() >= 140) {
            const int size = 40;
            p.drawPixmap((widget->width()-size)/2,24,apologyIconPixmap(size,widget->devicePixelRatioF()));
            p.setFont(gothic::heading(22));
            p.setPen(gothic::ink(accent));
            p.drawText(QRect(0,66,widget->width(),29),Qt::AlignCenter,QStringLiteral("Apology"));
        }
    }

    void drawSample(QWidget *widget) {
        QPainter p(widget);
        QLinearGradient surface(widget->rect().topLeft(),widget->rect().bottomRight());
        surface.setColorAt(0,QColor("#100e17"));
        surface.setColorAt(.55,palette().metal.darker(287));
        surface.setColorAt(1,QColor("#100e17"));
        p.fillRect(widget->rect(), surface);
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
        auto colors = palette();
        colors.accent = accent;
        gothic::frame(p, QRectF(widget->rect()).adjusted(1.5,1.5,-1.5,-1.5), colors);
    }

public:
    void addSettings(QWidget *page) {
        auto *content = page->findChild<QWidget *>("settingsContent");
        if (!content || !content->layout()) return;
        // Keep host-owned objects alive, including children of nested layouts and
        // custom-painted logos. Only the replacement panel participates in scrolling.
        content->setProperty("apologyAppearanceOnly", true);
        auto *existing = content->findChild<QWidget *>("ApologyAppearance", Qt::FindDirectChildrenOnly);
        for (auto *child : content->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly))
            if (child != existing && !child->isWindow()) child->hide();
        if (existing) return;
        // Transfer the original layout intact so host callbacks retain valid
        // pointers and even fixed spacers cannot extend the scroll range.
        auto *stock = new QWidget(content);
        stock->setObjectName("ApologyHiddenAbout");
        stock->hide();
        stock->setLayout(content->layout());
        auto *base = new QVBoxLayout(content);
        base->setContentsMargins(stock->layout()->contentsMargins());
        content->setMinimumHeight(0);
        auto *panel = new QWidget(content);
        panel->setObjectName("ApologyAppearance");
        auto *layout = new QVBoxLayout(panel);
        layout->setContentsMargins(0,0,24,0);
        layout->setSpacing(10);
        auto *title = new QLabel(QStringLiteral("Оформление"),panel);
        title->setObjectName("ApologyAppearanceTitle");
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
        rainbow->setProperty("apologySwitch", true);
        rainbow->setChecked(rgb);
        auto *effects = new QCheckBox(QStringLiteral("Декоративная анимация"),panel);
        effects->setProperty("apologySwitch", true);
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
                                                          "Images (*.png *.jpg *.jpeg *.bmp)", nullptr,
                                                          QFileDialog::DontUseNativeDialog);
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

private:
    QPointer<gothic::Style> style;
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
    apology_toast::FullscreenToast fullscreenToast;
    bool paintingMenu = false;
    QPointer<QWidget> home, brand, sample, boot;
    QTimer timer;
};
