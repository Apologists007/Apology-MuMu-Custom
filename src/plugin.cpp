#include <QApplication>
#include <QEvent>
#include <QGenericPlugin>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>
#include <QTextStream>

#include "panel.h"
#include "sensitivity.h"
#include "appearance.h"
#include "quickmenu.h"
#include "cpu_optimization.h"
#include "crosshair_runtime.h"

class ResolutionEvents final : public QObject {
public:
    ResolutionEvents() : appearance(this) {
        quick.reticleLayer.nativeOff=[this] {
            return crosshair.matches(QJsonObject{{"Enabled",false}})==1;
        };
        connect(qApp,&QGuiApplication::applicationStateChanged,this,[this](Qt::ApplicationState state) {
            if (state==Qt::ApplicationActive) cpu.queueAutomatic();
        });
    }
    bool eventFilter(QObject *target, QEvent *event) override {
        if (target->isWidgetType() && (event->type()==QEvent::Show || event->type()==QEvent::Hide))
            cpu.handle(static_cast<QWidget *>(target),event);
        if (target->isWidgetType() && crosshair.filterPaint(static_cast<QWidget *>(target),event)) return true;
        if (target->isWidgetType() && quick.handle(static_cast<QWidget *>(target), event)) return true;
        if (target->isWidgetType() && appearance.handle(static_cast<QWidget *>(target), event))
            return true;
        if (event->type() != QEvent::Show || !target->isWidgetType())
            return false;
        if (target->objectName() == "CrosshairPage") {
            auto *tab = static_cast<QWidget *>(target);
            QTimer::singleShot(0, tab, [this,tab] {
                auto *content = tab->findChild<QWidget *>("settingsContent");
                if (!content || !content->layout() || content->findChild<QWidget *>("ApologyCrosshairProfiles")) return;
                auto *exportButton = content->findChild<QAbstractButton *>("CrosshairExportButton");
                auto *importButton = content->findChild<QAbstractButton *>("CrosshairImportButton");
                auto *applyButton = content->findChild<QAbstractButton *>("CrosshairApplyButton");
                if (!exportButton || !importButton || !applyButton) return;
                new CrosshairProfiles(content,exportButton,importButton,applyButton,quick.reticleLayer,
                    [this](const QJsonObject &config) {return crosshair.matches(config);});
                if (auto *enabled=content->findChild<QAbstractButton *>("CrosshairEnabled")) {
                    connect(enabled,&QAbstractButton::clicked,tab,[apply=QPointer(applyButton)] {
                        if (apply && apply->isEnabled()) apply->click();
                    },Qt::QueuedConnection);
                }
            });
        }
        if (target->objectName() == "CameraResponse_Sensitivity") {
            auto *control = static_cast<QWidget *>(target);
            QTimer::singleShot(0, control, [control] { addSensitivityPresets(control); });
        }
        if (target->objectName() != "OriginalResolutionWidth")
            return false;
        auto *page = static_cast<QWidget *>(target)->parentWidget();
        if (page && page->objectName() == "settingsContent") {
            QTimer::singleShot(0, page, [page]() {
                if (page->findChild<QWidget *>("ApologyResolutionPanel"))
                    return;
                auto *width = page->findChild<QLineEdit *>("OriginalResolutionWidth");
                auto *height = page->findChild<QLineEdit *>("OriginalResolutionHeight");
                auto *dpi = page->findChild<QWidget *>("ResolutionDpi200");
                if (width && height && dpi)
                    addPanel(page, width, height, dpi);
            });
        }
        return false;
    }

private:
    ApologyAppearance appearance;
    CrosshairRuntime crosshair;
    QuickMenuController quick;
    cpuopt::Controller cpu;
};

class ResolutionPlugin final : public QGenericPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QGenericPluginFactoryInterface_iid FILE "plugin.json")
public:
    QObject *create(const QString &name, const QString &) override {
        if (name.compare("apology", Qt::CaseInsensitive) != 0)
            return nullptr;
        auto *events = new ResolutionEvents;
        QCoreApplication::instance()->installEventFilter(events);
        return events;
    }
};

#include "density.moc"
#include "plugin.moc"
