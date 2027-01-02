#include <QApplication>
#include <utility>
#include <QEvent>
#include <QGenericPlugin>
#include <QLineEdit>
#include <QDir>
#include <QProcess>
#include <QPushButton>
#include <QTimer>
#include <QTextStream>

#include "panel.h"
#include "sensitivity.h"
#include "equalizer.h"
#include "standoff_defaults.h"
#include "android_setup.h"
#include "appearance.h"
#include "quickmenu.h"
#include "cpu_optimization.h"
#include "crosshair_runtime.h"
#include "license_ui.h"
#include "update_center.h"
#include "diagnostic_trace.h"

class ResolutionEvents final : public QObject {
public:
    ResolutionEvents(ApologyLicense &license, ApologyAppearance &appearance)
        : license(license), appearance(appearance) {
        (new TrainingInstall(this))->start();
        quick.reticleLayer.nativeOff=[this] {
            return crosshair.matches(QJsonObject{{"Enabled",false}})==1;
        };
        connect(qApp,&QGuiApplication::applicationStateChanged,this,[this](Qt::ApplicationState state) {
            if (state==Qt::ApplicationActive && coreAllowed()) cpu.queueAutomatic();
        });
    }
    bool coreAllowed() const { return license.allows(ApologyLicense::Feature::core); }

    void applyRights() {
        using Feature = ApologyLicense::Feature;
        const bool allowed=coreAllowed();
        cpu.setLicensed(allowed);
        quick.setLicensed(allowed,license.allows(Feature::performance),license.allows(Feature::capture),
            license.allows(Feature::sounds),license.allows(Feature::frame_generation));
        for (auto *window : QApplication::topLevelWidgets()) {
            const auto widgets=window->findChildren<QWidget *>();
            for (auto *widget : widgets) {
                const auto name=widget->objectName();
                if (name=="ApologyResolutionPanel" || name=="ApologyCrosshairProfiles" ||
                    name=="QuickBindRow" || name=="SettingsNavCpuOptimization" ||
                    name=="ApologyCpuOptimization" || name=="ApologyAppearance")
                    widget->setEnabled(allowed);
            }
        }
    }

    bool eventFilter(QObject *target, QEvent *event) override {
        if (!coreAllowed()) return false;
        if (target->isWidgetType() && (event->type()==QEvent::Show || event->type()==QEvent::Hide ||
            event->type()==QEvent::MouseButtonRelease || event->type()==QEvent::KeyRelease ||
            event->type()==QEvent::Wheel)) audio.handle(static_cast<QWidget *>(target),event->type());
        if (target->isWidgetType() && (event->type()==QEvent::Show || event->type()==QEvent::Hide))
            cpu.handle(static_cast<QWidget *>(target),event);
        if (target->isWidgetType() && crosshair.filterPaint(static_cast<QWidget *>(target),event)) return true;
        if (target->isWidgetType() && quick.handle(static_cast<QWidget *>(target), event)) return true;
        if (event->type() != QEvent::Show || !target->isWidgetType())
            return false;
        if (target->objectName() == "AboutPage") {
            const QPointer page(static_cast<QWidget *>(target));
            QTimer::singleShot(0,this,[this,page] {
                if (page && coreAllowed()) appearance.addSettings(page);
            });
        }
        if (target->objectName() == "CrosshairPage") {
            auto *tab = static_cast<QWidget *>(target);
            QTimer::singleShot(0, tab, [this,tab] {
                if (!coreAllowed()) return;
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
            QTimer::singleShot(0, control, [this,control] {
                if (coreAllowed()) addSensitivityPresets(control);
            });
        }
        if (target->objectName() != "OriginalResolutionWidth")
            return false;
        auto *page = static_cast<QWidget *>(target)->parentWidget();
        if (page && page->objectName() == "settingsContent") {
            QTimer::singleShot(0, page, [this,page] {
                if (!coreAllowed()) return;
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
    ApologyLicense &license;
    ApologyAppearance &appearance;
    equalizer::Controller audio;
    CrosshairRuntime crosshair;
    QuickMenuController quick;
    cpuopt::Controller cpu;
};

class LicenseEvents final : public QObject {
public:
    LicenseEvents() : appearance(this), license(this), updates(this) {
        license.changed=[this] {
            if (!core && license.allows(ApologyLicense::Feature::core)) {
                initializeStandoffControls();
                core=std::make_unique<ResolutionEvents>(license,appearance);
                core->applyRights();
                qApp->installEventFilter(core.get());
                QEvent shown(QEvent::Show);
                QList<QPointer<QWidget>> visible;
                for (QWidget *widget : QApplication::allWidgets())
                    if (widget->isVisible()) visible.append(widget);
                for (const auto &widget : visible)
                    if (widget) core->eventFilter(widget,&shown);
            } else if (core) {
                core->applyRights();
            }
            if (mainWindow && license.allows(ApologyLicense::Feature::core))
                updates.checkAtStartup(mainWindow);
        };
    }

    void install() {
        qApp->installEventFilter(this);
        QEvent shown(QEvent::Show);
        QList<QPointer<QWidget>> visible;
        for (auto *widget : QApplication::allWidgets())
            if (widget->isVisible()) visible.append(widget);
        for (const auto &widget : std::as_const(visible))
            if (widget) eventFilter(widget,&shown);
    }

    bool eventFilter(QObject *target,QEvent *event) override {
        if (!target->isWidgetType()) return false;
        auto *widget=static_cast<QWidget *>(target);
        if (appearance.handle(widget,event)) return true;
        if (event->type()!=QEvent::Show) return false;
        const auto id=widget->objectName();
        if (id=="OriginalSettingsFrame" || id=="XantaresSettingsOverlay") {
            const QPointer<QWidget> safe(widget);
            QTimer::singleShot(0,this,[this,safe] {
                if (safe) updates.attachPage(safe,[this](QWidget *owner) { license.show(owner); });
            });
        }
        if (id=="XantaresTitleBar" || id=="BindsSettingsPage") {
            const QPointer<QWidget> safe(widget);
            QTimer::singleShot(0,this,[this,safe] {
                if (!safe) return;
                if (safe->objectName()=="XantaresTitleBar") {
                    if (!safe->layout() || safe->findChild<QPushButton *>("ApologyLicenseButton")) return;
                    auto *button=new QPushButton(QStringLiteral("Лицензия Apology"),safe);
                    button->setObjectName("ApologyLicenseButton");
                    button->setAutoDefault(false);
                    safe->layout()->addWidget(button);
                    connect(button,&QPushButton::clicked,this,[this,button] { license.show(button->window()); });
                    return;
                }
                auto *content=safe->findChild<QWidget *>("settingsContent");
                const QDir client(QCoreApplication::applicationDirPath());
                if (!content || !content->layout() ||
                    content->findChild<QPushButton *>("ApologyDiagnosticsButton") ||
                    !client.exists("ApologyUpdater.exe") ||
                    !client.exists("ApologyModules/Diagnostics/Apology-Input-Diagnostics.cmd")) return;
                auto *support=new QPushButton(QStringLiteral("Диагностика Apology"),content);
                support->setObjectName("ApologyDiagnosticsButton");
                support->setAutoDefault(false);
                content->layout()->addWidget(support);
                connect(support,&QPushButton::clicked,this,[this,launcher=client.filePath("ApologyLauncher.exe")] {
                    if (!diagnosticTrace) {
                        diagnosticTrace=new DiagnosticTrace(this);
                        diagnosticTrace->start(launcher);
                    }
                });
            });
        }
        if ((widget->objectName()=="XantaresTabs" || widget->objectName()=="XantaresTitleBar") && !offered) {
            const QPointer<QWidget> owner(widget->window());
            QTimer::singleShot(0,this,[this,owner] {
                if (offered || !owner || !owner->isVisible()) return;
                offered=true;
                mainWindow=owner;
                if (license.allows(ApologyLicense::Feature::core)) updates.checkAtStartup(owner);
                else license.show(owner,true);
            });
        }
        return false;
    }

private:
    ApologyAppearance appearance;
    ApologyLicense license;
    ApologyUpdateCenter updates;
    QPointer<QWidget> mainWindow;
    std::unique_ptr<ResolutionEvents> core;
    QPointer<DiagnosticTrace> diagnosticTrace;
    bool offered=false;
};

class ResolutionPlugin final : public QGenericPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QGenericPluginFactoryInterface_iid FILE "plugin.json")
public:
    QObject *create(const QString &name, const QString &) override {
        if (name.compare("apology", Qt::CaseInsensitive) != 0)
            return nullptr;
        auto *events = new LicenseEvents;
        events->install();
        return events;
    }
};

#include "density.moc"
#include "plugin.moc"
