#include <QApplication>
#include <QDir>
#include <QFontDatabase>
#include <QMouseEvent>
#include <QScrollBar>
#include <QStyleFactory>
#include <QTemporaryDir>
#include <cstdio>

#include "../src/panel.h"
#include "../src/sensitivity.h"
#include "../src/appearance.h"
#include "../src/quickmenu.h"
#include "density.moc"

static void press(QWidget *widget, int key, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    QKeyEvent down(QEvent::KeyPress, key, mods);
    QApplication::sendEvent(widget, &down);
    QKeyEvent up(QEvent::KeyRelease, key, mods);
    QApplication::sendEvent(widget, &up);
}

static bool visibleWithin(const QWidget *widget, const QWidget &area) {
    return widget && widget->isVisibleTo(&area) &&
           area.rect().contains(QRect(widget->mapTo(&area, QPoint()), widget->size()));
}

int main(int argc, char **argv) {
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    const QDir fonts(qEnvironmentVariable("WINDIR") + "/Fonts");
    for (const auto *file : {"segoeui.ttf", "segoeuib.ttf", "georgia.ttf"}) {
        if (QFontDatabase::addApplicationFont(fonts.filePath(QString::fromLatin1(file))) < 0) return 15;
    }
    QTemporaryDir fixture;
    if (!fixture.isValid()) return 1;
    // DPI widgets in the F6 page attempt a read on show. Resolve adb only inside this empty fixture.
    qputenv("ProgramFiles", fixture.path().toUtf8());
    auto *skin = new gothic::Style(QStyleFactory::create(app.style()->name()));
    app.setStyle(skin);
    if (gothic::atlas().size() != QSize(blood_gothic::atlasWidth, blood_gothic::atlasHeight)) return 16;
    const auto apply = [&](int theme, bool glow) {
        const auto colors = apologyPalette(theme, QColor("#84ddd2"), QColor("#396864"));
        skin->setTheme(colors, glow);
        app.setPalette(gothic::qtPalette(app.palette(), colors));
        app.setStyleSheet(gothic::sheet(colors));
    };
    apply(0, true);
    const QString preview = qEnvironmentVariable("APOLOGY_GOTHIC_PREVIEW");
    const auto render = [&](QWidget &widget, const QString &name) {
        app.processEvents();
        const auto image = widget.grab();
        return !image.isNull() && (preview.isEmpty() || image.save(QDir(preview).filePath(name + ".png")));
    };

    QDialog dialog;
    dialog.setWindowTitle(QStringLiteral("Оформление Apology"));
    auto *form = new QVBoxLayout(&dialog);
    auto *title = new QLabel(QStringLiteral("Готическое оформление"), &dialog);
    title->setProperty("apologyHeading", true);
    form->addWidget(title);
    auto *check = new QCheckBox(QStringLiteral("Флажок"), &dialog);
    auto *toggle = new QCheckBox(QStringLiteral("Декоративные эффекты"), &dialog);
    toggle->setProperty("apologySwitch", true);
    auto *slider = new QSlider(Qt::Horizontal, &dialog);
    slider->setValue(38);
    auto *themes = new QComboBox(&dialog);
    themes->addItems(apologyThemes);
    auto *button = new QPushButton(QStringLiteral("Применить"), &dialog);
    button->setProperty("accent", true);
    form->addWidget(check);
    form->addWidget(toggle);
    form->addWidget(slider);
    form->addWidget(themes);
    form->addWidget(button);
    dialog.resize(360, 210);
    dialog.show();
    app.processEvents();
    const auto testPalette = apologyPalette(1, {}, {});
    skin->setTheme(testPalette, true, true);
    QEnterEvent enter(QPointF(4,4), QPointF(4,4), button->mapToGlobal(QPointF(4,4)));
    QApplication::sendEvent(button, &enter);
    const auto *hover = button->findChild<QVariantAnimation *>("BloodGothicHover");
    if (!hover || hover->state() != QAbstractAnimation::Running) return 17;
    skin->setTheme(testPalette, true, false);
    QApplication::sendEvent(button, &enter);
    if (hover->state() != QAbstractAnimation::Stopped) return 18;
    apply(0, true);
    check->setFocus();
    press(check, Qt::Key_Space);
    press(check, Qt::Key_Tab);
    if (!check->isChecked() || app.focusWidget() != toggle) return 2;
    press(toggle, Qt::Key_Space);
    if (!toggle->isChecked() || toggle->style()->pixelMetric(QStyle::PM_IndicatorWidth, nullptr, toggle) != 30)
        return 3;
    slider->setFocus();
    press(slider, Qt::Key_Right);
    if (slider->value() != 39) return 4;
    bool clicked = false;
    QObject::connect(button, &QPushButton::clicked, [&] { clicked = true; });
    const QPointF point(4, button->height() / 2);
    QMouseEvent down(QEvent::MouseButtonPress, point, button->mapToGlobal(point),
                     Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent up(QEvent::MouseButtonRelease, point, button->mapToGlobal(point),
                   Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(button, &down);
    QApplication::sendEvent(button, &up);
    if (!clicked) return 5;
    for (int index = 0; index < apologyThemes.size(); ++index) {
        themes->setCurrentIndex(index);
        apply(index, index != 4);
        if (!render(dialog, QStringLiteral("theme-%1").arg(index))) return 6;
    }
    dialog.hide();
    apply(0, true);

    QWidget host;
    performance::Controller performance;
    apology_capture::Controller capture;
    apology_sounds::Controller sounds(fixture.filePath("sounds.ini"));
    input_response::Controller response(fixture.filePath("response.ini"));
    int phrasesOpened = 0, crosshairOpened = 0;
    QuickSettingsPanel menu(&host, [](const SensitivityValues &) { return false; }, [] {}, [] {},
        [&] { ++crosshairOpened; }, "F6",
        [&](QWidget *parent) { ++phrasesOpened; return new QLabel(QStringLiteral("Спаммер"), parent); },
        [&](QWidget *parent) {
            return performance.createPane(parent, [](bool) {}, [](const QKeySequence &) { return QString(); },
                                          [] {}, [] { return QString(); });
        }, &response,
        [&](QWidget *parent) { return capture.createPane(parent, [] {}, [](QWidget *) {}, [](bool) {}); },
        [&](QWidget *parent) { return new apology_sounds::Pane(parent, sounds, [](bool) {}); });
    reticle::Layer layer(fixture.filePath("crosshair.ini"));
    auto *page = new QWidget(menu.crosshairContainer());
    auto *galleryLayout = new QVBoxLayout(page);
    auto *gallery = new CrosshairProfiles(page, nullptr, nullptr, nullptr, layer);
    galleryLayout->addWidget(gallery);
    menu.attachCrosshair(page);

    auto *tabs = menu.findChild<QTabWidget *>("QuickSettingsTabs");
    auto *close = menu.findChild<QPushButton *>("QuickClose");
    const auto *heading = menu.findChild<QLabel *>("QuickSettingsTitle");
    if (!tabs || tabs->count() != 5 || !heading || menu.findChild<QWidget *>("QuickCapture")) return 7;
    for (const auto &size : {QSize(1280,1024), QSize(1920,1080), QSize(520,340), QSize(420,300)}) {
        host.resize(size);
        menu.resize(QuickSettingsPanel::fittedSize(size));
        menu.show();
        app.processEvents();
        if (menu.width() > size.width() || menu.height() > size.height() || !visibleWithin(close, menu) ||
            heading->height() < heading->heightForWidth(heading->width())) return 8;
        for (int index = 0; index < tabs->count(); ++index) {
            tabs->setCurrentIndex(index);
            if (!render(menu, QStringLiteral("f6-%1x%2-tab%3").arg(size.width()).arg(size.height()).arg(index)))
                return 9;
            if (tabs->currentWidget()->width() > menu.width() || tabs->currentWidget()->height() > menu.height())
                return 10;
        }
        auto *scroll = menu.findChild<QScrollArea *>("QuickCaptureScroll");
        if (!scroll || !scroll->widget()) return 11;
        if (size.width() == 420) {
            tabs->setCurrentIndex(3);
            app.processEvents();
            if (scroll->verticalScrollBar()->maximum() <= 0) return 12;
            scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
            auto *openFolder = menu.findChild<QPushButton *>("CaptureOpenFolder");
            if (!visibleWithin(openFolder, menu)) return 13;
        }
        menu.hide();
    }
    auto *phrases = menu.findChild<QPushButton *>("QuickShowPhrases");
    phrases->click();
    phrases->click();
    phrases->click();
    if (phrasesOpened != 1 || crosshairOpened != 4) return 14;
    std::puts("Gothic UI: atlas, themes, motion toggle, keyboard, pointer, lazy F6 pages and compact scrolling OK.");
    return 0;
}
