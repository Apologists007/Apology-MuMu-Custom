#include <QApplication>
#include <QFontDatabase>
#include <QScrollBar>
#include <QEventLoop>
#include <QStandardPaths>
#include <QPushButton>
#include <QLineEdit>
#include <QTextStream>
#include "../src/panel.h"
#include "../src/sensitivity.h"
#include "../src/appearance.h"
#include "../src/quickmenu.h"
#include "density.moc"

static void waitFor(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms,&loop,&QEventLoop::quit);
    loop.exec();
}

int main(int argc,char **argv) {
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc,argv);
    // Match the real menu instead of the offscreen platform's empty font database.
    const QDir fonts(qEnvironmentVariable("WINDIR") + "/Fonts");
    for (const auto *file : {"segoeui.ttf", "segoeuib.ttf"})
        if (QFontDatabase::addApplicationFont(fonts.filePath(QString::fromLatin1(file))) < 0) return 47;
    app.setFont(QFont("Segoe UI",9));
    using namespace performance;
    if (!(ApologyHotkey::keyboard(bindSequence("Win+Ctrl+Num3"),true)==ApologyHotkey{VK_NUMPAD3,MOD_WIN|MOD_CONTROL}) ||
        !(ApologyHotkey::keyboard(bindSequence("Ctrl+3"),true)==ApologyHotkey{'3',MOD_CONTROL}) ||
        ApologyHotkey::keyboard(bindSequence("Win+Ctrl+Num3")).key) return 20;
    QSettings settings(profileFile(),QSettings::IniFormat);
    struct Reset {
        QSettings &settings;
        QString key;
        QVariant previous;
        ~Reset() {
            if (previous.isValid()) settings.setValue(key,previous);
            else settings.remove(key);
            settings.sync();
        }
    } reset{settings,"performance/options",settings.value("performance/options")},
      resetFps{settings,"performance/settingsFps",settings.value("performance/settingsFps")};
    if (!Options{}.save()) return 1;
    {
        QuickMenuController quickController;
        QWidget engineSettings;
        engineSettings.setStyleSheet("QCheckBox::indicator {width: 0px; height: 0px; background: transparent;}");
        QVBoxLayout layout(&engineSettings);
        QCheckBox nativeFps(QStringLiteral("Показывать FPS"),&engineSettings);
        nativeFps.setObjectName("EngineShowFps");
        nativeFps.setChecked(true);
        layout.addWidget(&nativeFps);
        engineSettings.show();
        QEvent shown(QEvent::Show);
        quickController.setLicensed(true,true,false,false,false);
        quickController.handle(&nativeFps,&shown);
        app.processEvents();
        auto *fps=engineSettings.findChild<QCheckBox *>("ApologyShowFps");
        if (!fps || !fps->isChecked() || !fps->isVisible() || nativeFps.isChecked() ||
            nativeFps.isVisible() || layout.indexOf(fps)!=0 || !settings.value("performance/settingsFps").toBool())
            return 24;
        QStyleOptionButton indicator;
        indicator.initFrom(fps);
        indicator.text=fps->text();
        const auto bounds=fps->style()->subElementRect(QStyle::SE_CheckBoxIndicator,&indicator,fps);
        const auto checked=fps->grab().toImage();
        fps->click();
        const auto unchecked=fps->grab().toImage();
        const auto point=(QPointF(bounds.center())*checked.devicePixelRatio()).toPoint();
        if (bounds.width()<14 || bounds.height()<14 || !checked.rect().contains(point) ||
            !unchecked.rect().contains(point) || checked.pixelColor(point)==unchecked.pixelColor(point) ||
            unchecked.pixelColor(point).alpha()==0 || fps->isChecked() || nativeFps.isChecked() ||
            settings.value("performance/settingsFps").toBool()) return 25;
        quickController.setLicensed(false,false,false,false,false);
        if (engineSettings.findChild<QCheckBox *>("ApologyShowFps") || !nativeFps.isVisible() ||
            !nativeFps.isChecked()) return 26;
    }
    Controller controller;
    controller.setLicensed(true,true);
    QWidget host;
    host.resize(850,600);
    host.show();
    controller.setContext(&host,true);
    if (host.findChild<QWidget *>("ApologyPerformanceHud")) return 2;
    int stockCalls=0;
    auto *pane=controller.createPane(&host,[](bool) {},[](const QKeySequence &) {return QString();},
        [] {},[&] {++stockCalls;return QStringLiteral("test");});
    auto *motion=pane->findChild<QComboBox *>("PerformanceMotionBlur");
    if (!motion || motion->isEnabled() || motion->currentIndex()!=0 || motion->count()!=4) return 27;
    {
        apology_motion::control renderer(GetCurrentProcessId(),true);
        apology_motion::control menu(GetCurrentProcessId());
        if (!renderer.valid() || !menu.valid() || renderer.level()!=0) return 28;
        for (int level : {1,2,3,0,99}) {
            menu.set_level(level);
            if (renderer.level()!=(level>3 ? 0 : level)) return 29;
        }
        auto *controls=vulkanControls(&host,[] { return GetCurrentProcessId(); });
        auto *mode=controls->findChild<QComboBox *>("PerformanceGraphics");
        auto *blur=controls->findChild<QComboBox *>("PerformanceMotionBlur");
        auto *mix=controls->findChild<QPushButton *>("PerformanceBlend");
        auto *amount=controls->findChild<QSlider *>("PerformanceBlendStrength");
        auto *status=controls->findChild<QLabel *>("PerformanceVulkanStatus");
        if (!mode || !mix || !amount || !status || !blur || mode->count()!=3 ||
            mode->currentIndex() || mix->isChecked() || !amount->isHidden() || amount->value()!=15) return 31;
        mode->setCurrentIndex(2);
        blur->setCurrentIndex(3);
        const auto before=renderer.read();
        mix->click();
        if (!renderer.read().blend || renderer.read().active_blur() || renderer.read().temporal() ||
            amount->isHidden() || blur->isEnabled() || !status->text().contains("на паузе")) return 32;
        amount->setValue(27);
        if (renderer.read().strength!=27) return 33;
        mix->click();
        const auto after=renderer.read();
        if (after.revision==before.revision || after.blend || after.active_blur()!=3 || !after.temporal() ||
            !amount->isHidden() || !blur->isEnabled() || !status->isHidden()) return 34;
        QWheelEvent wheel(QPointF(),QPointF(),QPoint(),QPoint(0,120),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(mode,&wheel);
        if (wheel.isAccepted() || mode->currentIndex()!=2) return 35;
        delete controls;
        renderer.set_failed(true);
        if (!menu.failed()) return 30;
    }
    auto *performanceTabs=pane->findChild<QTabWidget *>();
    if (!performanceTabs || performanceTabs->count()!=5 || !pane->findChild<QPushButton *>("BenchmarkToggle")) return 18;
    const int expectedHints[]={4,27,4,5,9};
    for (int i=0;i<5;++i) {
        const auto hints=performanceTabs->widget(i)->findChildren<QToolButton *>("ApologyHelp");
        if (hints.size()!=expectedHints[i]) return 41+i;
        for (auto *hint:hints)
            if (hint->text()!="?" || hint->accessibleDescription().size()<40) return 46;
    }
    performanceTabs->setCurrentIndex(1);
    auto *fg=pane->findChild<QWidget *>("PerformanceFrameGeneration");
    auto *fgMode=fg?fg->findChild<QComboBox *>("PerformanceFrameGenerationMode"):nullptr;
    if (!fgMode || fgMode->isEnabled() || fgMode->count()!=5 || fgMode->currentData().toInt()!=0 ||
        performanceTabs->indexOf(fg)<0) return 21;
    auto *renderFps=pane->findChild<QCheckBox *>("PerformanceMetric0");
    QCheckBox mirror;
    controller.bindSettingsFps(&mirror);
    if (!renderFps || renderFps->text()!=QStringLiteral("FPS рендера")) return 22;
    const bool wasFps=renderFps->isChecked();
    renderFps->click();
    if (renderFps->isChecked()==wasFps || mirror.isChecked()!=renderFps->isChecked() ||
        settings.value("performance/settingsFps").toBool()!=renderFps->isChecked()) return 23;
    renderFps->setChecked(wasFps);
    auto *enabled=pane->findChild<QCheckBox *>("PerformanceEnabled");
    auto *save=pane->findChild<QPushButton *>("PerformanceSave");
    if (!enabled || enabled->isChecked() || !save) return 3;
    for (auto *spin : pane->findChildren<QSpinBox *>()) {
        if (spin->suffix()=="%") spin->setValue(0);
    }
    auto *capture=pane->findChild<QPushButton *>("PerformanceBind");
    if (!capture) return 4;
    capture->click();
    QKeyEvent key(QEvent::KeyPress,Qt::Key_F11,Qt::ControlModifier,0,VK_F11,0);
    QApplication::sendEvent(capture,&key);
    if (capture->text()!="Ctrl+F11") return 5;
    for (auto *button : pane->findChildren<QPushButton *>())
        if (button->text()==QStringLiteral("Отключить штатный FPS")) button->click();
    if (stockCalls!=1) return 6;
    for (int i=0;i<Count;++i) {
        auto *flag=pane->findChild<QCheckBox *>(QStringLiteral("PerformanceMetric%1").arg(i));
        if (i==ReservedMetric) { if (flag) return 7; continue; }
        if (!flag) return 7;
        flag->setChecked(i==CpuLoad || i==Ram);
    }
    enabled->setChecked(true);
    save->click();
    const auto saved=Options::read();
    if (!saved.enabled || saved.opacity!=0 || saved.mask!=((1u<<CpuLoad)|(1u<<Ram)) ||
        saved.shortcut!=QKeySequence::fromString("Ctrl+F11")) return 8;
    waitFor(1450);
    if (!host.findChild<QWidget *>("ApologyPerformanceHud")) return 9;
    controller.setContext(&host,false);
    if (host.findChild<QWidget *>("ApologyPerformanceHud")) return 10;
    waitFor(1100);
    if (host.findChild<QWidget *>("ApologyPerformanceHud")) return 11;
    controller.setContext(&host,true);
    waitFor(1150);
    if (!host.findChild<QWidget *>("ApologyPerformanceHud")) return 12;
    controller.toggle();
    if (Options::read().enabled || host.findChild<QWidget *>("ApologyPerformanceHud")) return 13;

    int tabCreated=0;
    QuickSettingsPanel quick(&host,[](const SensitivityValues &) {return SensitivityResult::Failed;},[] {},[] {},[] {},"F6",{},
        [&](QWidget *where) {
            ++tabCreated;
            return controller.createPane(where,[](bool) {},[](const QKeySequence &) {return QString();},
                [] {},[] {return QString();});
        });
    auto *tabs=quick.findChild<QTabWidget *>("QuickSettingsTabs");
    if (!tabs || tabs->count()!=3 || tabs->tabText(2)!=QStringLiteral("Графика и FPS") || tabCreated) return 15;
    tabs->setCurrentIndex(2);
    tabs->setCurrentIndex(0);
    tabs->setCurrentIndex(2);
    if (tabCreated!=1) return 16;

    quick.resize(640,320);
    quick.show();
    app.processEvents();
    auto *scroll=quick.findChild<QScrollArea *>("QuickPerformanceScroll");
    if (!scroll || !scroll->widget()) return 40;
    scroll->widget()->findChild<QTabWidget *>()->setCurrentIndex(1);
    app.processEvents();
    if (scroll && scroll->widget()) QTextStream(stderr)<<"Performance scroll "<<scroll->width()<<"x"<<scroll->height()
        <<" content "<<scroll->widget()->width()<<"x"<<scroll->widget()->height()
        <<" max "<<scroll->horizontalScrollBar()->maximum()<<"/"<<scroll->verticalScrollBar()->maximum()<<Qt::endl;
    // Overlay fields scroll independently of the fixed save button.
    auto *fields=scroll->findChild<QScrollArea *>("PerformanceOverlayScroll");
    if (fields) QTextStream(stderr)<<"Overlay fields "<<fields->width()<<"x"<<fields->height()
        <<" max "<<fields->horizontalScrollBar()->maximum()<<"/"<<fields->verticalScrollBar()->maximum()<<Qt::endl;
    if (!fields || !fields->widget() || fields->verticalScrollBar()->maximum()<=0 ||
        scroll->horizontalScrollBar()->maximum()>0 || fields->horizontalScrollBar()->maximum()>0) return 36;
    fields->verticalScrollBar()->triggerAction(QAbstractSlider::SliderToMaximum);
    if (fields->verticalScrollBar()->value()<=0) return 37;
    fields->verticalScrollBar()->triggerAction(QAbstractSlider::SliderToMinimum);
    if (fields->verticalScrollBar()->value()!=0) return 38;
    quick.resize(580,300);
    app.processEvents();
    app.processEvents();
    auto *saveButton=scroll->findChild<QPushButton *>("PerformanceSave");
    scroll->ensureWidgetVisible(saveButton);
    if (!saveButton->isVisible() || !scroll->viewport()->rect().contains(
            QRect(saveButton->mapTo(scroll->viewport(),QPoint()),saveButton->size()))) return 39;
    quick.hide();

    Options live;
    live.mask=(1u<<Count)-1;
    EngineFrames frames(qEnvironmentVariableIntValue("APOLOGY_MONITOR_GAME_PID"));
    WindowsCounters counters(live);
    CpuSensors sensors(live);
    Sample report;
    frames.sample(report,live);
    counters.sample(report,live,frames.gamePid());
    sensors.sample(report);
    waitFor(1050);
    report={};
    frames.sample(report,live);
    counters.sample(report,live,frames.gamePid());
    sensors.sample(report);
    QTextStream(stderr)<<report.cpuSensorStatus<<Qt::endl;
    QTextStream(stderr)<<"Controller and persisted UI: OK"<<Qt::endl;
    for (int i=0;i<Count;++i) {
        if (!report.values[i].isEmpty()) QTextStream(stderr)<<i<<" "<<report.values[i]<<Qt::endl;
    }
    if (report.values[CpuLoad].isEmpty() || report.values[Ram].isEmpty()) return 14;
    if (qEnvironmentVariableIntValue("APOLOGY_REQUIRE_CPU_SENSORS") &&
        (report.values[CpuTemp].isEmpty() || report.values[CpuClock].isEmpty() ||
        report.values[CpuHotCore].isEmpty() || report.values[CpuWatts].isEmpty())) return 17;
    if (qEnvironmentVariableIntValue("APOLOGY_REQUIRE_GPU_TEMP") && report.values[GpuTemp].isEmpty()) return 19;
    return 0;
}


