#include <QApplication>
#include <cstdio>

#include "../src/panel.h"
#include "../src/sensitivity.h"
#include "../src/appearance.h"
#include "../src/quickmenu.h"
#include "density.moc"

namespace bs::ui {
class KeymapEditor : public QWidget {
    Q_OBJECT
public:
    using QWidget::QWidget;
signals:
    void cameraResponseChanged(const QString &package,double sensitivity,double x,double y);
};
class HomeView : public QWidget {
    Q_OBJECT
public:
    using QWidget::QWidget;
signals:
    void launchRequested(const QString &package);
};
}

int main(int argc, char **argv) {
    QApplication app(argc,argv);
    QStandardPaths::setTestModeEnabled(true);
    QWidget host;
    bs::ui::KeymapEditor editor(&host);
    int changes=0;
    QObject::connect(&editor,&bs::ui::KeymapEditor::cameraResponseChanged,
        [&](const QString &game,double s,double x,double y) {
            if (game=="com.axlebolt.standoff2" && SensitivityValues{s,x,y}.matches({.432,.9,1.1})) ++changes;
        });
    if (cameraEditor(&host)!=&editor ||
        updateSensitivity(&editor,{.432,.9,1.1},[](const auto &){return true;})!=SensitivityResult::Applied ||
        changes!=1) return 6;
    bs::ui::HomeView home(&host);
    home.setObjectName("XantaresHome");
    QString package;
    QObject::connect(&home,&bs::ui::HomeView::launchRequested,&home,
        [&package](const QString &value) { package = value; });
    const auto method = apology_training::launchMethod(&home);
    if (!method.isValid() || apology_training::launchMethod(&host).isValid()) return 1;

    QuickSettingsPanel panel(&host,[](const SensitivityValues &) { return SensitivityResult::Failed; },
        [] {}, [] {}, [] {}, "F6", {}, {}, nullptr, {}, {},
        [&] { apology_training::requestLaunch(&home,method); });
    auto *tabs = panel.findChild<QTabWidget *>("QuickSettingsTabs");
    auto *launch = panel.findChild<QPushButton *>("QuickLaunchTraining");
    if (!tabs || !launch || tabs->tabText(tabs->count()-1) != QStringLiteral("Тренировки")) return 2;
    tabs->setCurrentIndex(tabs->count()-1);
    if (!tabs->currentWidget()->isAncestorOf(launch)) return 3;
    launch->click();
    if (package != QStringLiteral("com.apology.training")) return 4;
    std::puts("F6 Training requests the installed Android package through XantaresHome.");
    return 0;
}

#include "training-launch-smoke.moc"
