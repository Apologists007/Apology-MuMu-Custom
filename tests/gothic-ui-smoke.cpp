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
    auto *check = new QCheckBox(QStringLiteral("Ромбовидный флажок"), &dialog);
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
    performance.setLicensed(true,true);
    capture.setLicensed(true);
    sounds.setLicensed(true);
    input_response::Controller response(fixture.filePath("response.ini"));
    int phrasesOpened = 0, crosshairOpened = 0;
    QuickPhrases tool;
    tool.resolveDefaultRepeat(capture.bind());
    QuickSettingsPanel menu(&host, [](const SensitivityValues &) { return SensitivityResult::Applied; }, [] {}, [] {},
        [&] { ++crosshairOpened; }, "F6",
        [&](QWidget *parent) {
            ++phrasesOpened;
            return tool.createPane(parent,[] {return QKeySequence(Qt::Key_F6);},[](bool){});
        },
        [&](QWidget *parent) {
            return performance.createPane(parent, [](bool) {}, [](const QKeySequence &) { return QString(); },
                                          [] {}, [] { return QString(); });
        }, &response,
        [&](QWidget *parent) { return capture.createPane(parent, [] {}, [](QWidget *) {}, [](bool) {}); },
        [&](QWidget *parent) { return new apology_sounds::Pane(parent, sounds, [](bool) {}); },[] {});
    reticle::Layer layer(fixture.filePath("crosshair.ini"));
    auto *page = new QWidget(menu.crosshairContainer());
    auto *galleryLayout = new QVBoxLayout(page);
    auto *gallery = new CrosshairProfiles(page, nullptr, nullptr, nullptr, layer);
    galleryLayout->addWidget(gallery);
    menu.attachCrosshair(page);

    auto *tabs = menu.findChild<QTabWidget *>("QuickSettingsTabs");
    auto *close = menu.findChild<QPushButton *>("QuickClose");
    const auto *heading = menu.findChild<QLabel *>("QuickSettingsTitle");
    if (!tabs || tabs->count() != 7 || !heading || menu.findChild<QWidget *>("QuickCapture")) return 7;
    for (const auto &size : {QSize(1280,1024), QSize(1920,1080), QSize(520,340), QSize(420,300)}) {
        host.resize(size);
        menu.resize(QuickSettingsPanel::fittedSize(size));
        menu.show();
        app.processEvents();
        if (menu.width() > size.width() || menu.height() > size.height() || !visibleWithin(close, menu) ||
            (heading->isVisible() && heading->height() < heading->heightForWidth(heading->width()))) return 8;
        auto *compact=menu.findChild<QComboBox *>("QuickSection");
        if (!compact || compact->isVisible()!=(size.width()<800)) return 35;
        for (int index = 0; index < tabs->count(); ++index) {
            tabs->setCurrentIndex(index);
            if (!render(menu, QStringLiteral("f6-%1x%2-tab%3").arg(size.width()).arg(size.height()).arg(index)))
                return 9;
            if (tabs->currentWidget()->width() > menu.width() || tabs->currentWidget()->height() > menu.height())
                return 10;
            if (compact->currentIndex()!=index) return 36;
            auto *tip=menu.findChild<QToolButton *>("ApologyHelp",Qt::FindDirectChildrenOnly);
            if (!tip || tip->isVisible()!=compact->isVisible() ||
                tip->accessibleDescription()!=settings_help::section(tabs->tabText(index)) ||
                tip->accessibleDescription().isEmpty()) return 39;
            if (compact->isVisible()) {
                tip->click();
                if (!QToolTip::text().contains(tabs->tabText(index))) return 42;
                QToolTip::hideText();
            }
            if (index==0 && size.width()==1280) {
                auto *more=menu.findChild<QPushButton *>("QuickAdvanced");
                more->click();
                app.processEvents();
                if (!render(menu,"response")) return 40;
                more->click();
            }
            if (index==3 && size.width()==1280) {
                auto *performanceTabs=tabs->currentWidget()->findChild<QTabWidget *>();
                for (int i=1;i<performanceTabs->count();++i) {
                    performanceTabs->setCurrentIndex(i);
                    if (!render(menu,QStringLiteral("performance-%1").arg(i))) return 41;
                }
                performanceTabs->setCurrentIndex(0);
            }
            if (index==2) {
                auto *save=menu.findChild<QPushButton *>("QuickPhraseSave");
                auto *bind=menu.findChild<QPushButton *>("QuickPhraseBind0_0");
                if (!bind || !visibleWithin(save,menu)) return 37;
                if (size.width()>800) {
                    if (!visibleWithin(bind,menu) || menu.childAt(bind->mapTo(&menu,bind->rect().center()))!=bind) return 38;
                }
            }
        }
        auto *scroll = menu.findChild<QScrollArea *>("QuickCaptureScroll");
        if (!scroll || !scroll->widget()) return 11;
        if (size.width() == 420) {
            tabs->setCurrentIndex(4);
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
    {
        ApologyAppearance appearance(nullptr);
        QWidget page;
        page.setObjectName("AboutPage");
        QScrollArea area(&page);
        area.setWidgetResizable(true);
        area.resize(430,210);
        auto *content = new QWidget;
        content->setObjectName("settingsContent");
        auto *body = new QVBoxLayout(content);
        auto *nested = new QHBoxLayout;
        auto *brand = new QLabel("XANTARES",content);
        brand->setObjectName("AboutAnimatedBrand");
        nested->addWidget(brand);
        body->addLayout(nested);
        body->addSpacing(600);
        area.setWidget(content);
        page.show();
        appearance.addSettings(&page);
        app.processEvents();
        auto *bar = area.verticalScrollBar();
        app.processEvents();
        if (!bar->maximum()) return 30;
        if (brand->isVisible()) return 33;
        if (content->layout()->count()!=1 || body->count()!=2 || !body->parentWidget()->isHidden()) return 34;
        bar->setValue(bar->maximum());
        auto *late = new QLabel("XANTARES",content);
        late->show();
        QEvent shown(QEvent::Show);
        appearance.handle(late,&shown);
        if (late->isVisible()) return 31;
        page.hide();
        brand->show();
        page.show();
        appearance.addSettings(&page);
        app.processEvents();
        auto *panel = content->findChild<QWidget *>("ApologyAppearance");
        if (!panel || !panel->isVisible() || brand->isVisible() ||
            content->findChildren<QWidget *>("ApologyAppearance").size()!=1) return 32;
    }
    std::puts("Gothic UI: themes, keyboard, pointer, lazy F6 pages and compact scrolling OK.");
    return 0;
}
