#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QGenericPlugin>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPixmap>
#include <QPluginLoader>
#include <QSettings>
#include <QStyleOptionButton>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include "../src/profile_path.h"

int main(int argc, char **argv) {
    QTemporaryDir data;
    if (!data.isValid()) return 1;
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);

    const QDir root(data.path());
    const QString oldProfile = root.filePath("XantaresSettingsLab/profiles.ini");
    const QString newProfile = root.filePath("Apology/profiles.ini");
    if (profileFile(root) != newProfile) return 2;
    if (!root.mkdir("XantaresSettingsLab") || profileFile(root) != oldProfile) return 3;
    if (!root.mkdir("Apology") || profileFile(root) != newProfile) return 4;

    QSettings settings(profileFile(),QSettings::IniFormat);
    const QString fpsOption="performance/settingsFps";
    struct Restore {
        QSettings &settings;
        QString key;
        QVariant prior;
        ~Restore() {
            if (prior.isValid()) settings.setValue(key,prior);
            else settings.remove(key);
            settings.sync();
        }
    } restore{settings,fpsOption,settings.value(fpsOption)};

    if (QApplication::applicationDisplayName() != "Apology") {
        if (app.arguments().contains("--require-autoload")) return 5;
        QPluginLoader loader(app.applicationDirPath() + "/ApologyPlugin.dll");
        const auto keys = loader.metaData().value("MetaData").toObject().value("Keys").toArray();
        if (keys.size() != 1 || keys.first().toString() != "apology") return 5;
        auto *factory = qobject_cast<QGenericPlugin *>(loader.instance());
        if (!factory || !factory->create("apology", {})) return 6;
    }
    if (QApplication::applicationDisplayName() != "Apology") return 7;

    QWidget overlay;
    overlay.setObjectName("RestartConfirmationOverlay");
    overlay.setWindowTitle("XANTARES");
    QLabel message("<a href='https://example.test/XANTARES'>XANTARES — Restart?</a>", &overlay);
    message.setToolTip("<b>Restart XANTARES</b>");
    overlay.show();
    app.processEvents();
    if (overlay.windowTitle() != "Apology") return 8;
    if (message.text() != "<a href='https://example.test/XANTARES'>Apology — Restart?</a>") return 9;
    if (message.toolTip() != "<b>Restart Apology</b>") return 10;

    QWidget engineSettings;
    engineSettings.setStyleSheet("QCheckBox::indicator {width: 0px; height: 0px; background: transparent;}");
    QVBoxLayout layout(&engineSettings);
    QCheckBox nativeFps(QStringLiteral("Показывать FPS"),&engineSettings);
    nativeFps.setObjectName("EngineShowFps");
    nativeFps.setChecked(true);
    layout.addWidget(&nativeFps);
    engineSettings.show();
    app.processEvents();
    auto *fps=engineSettings.findChild<QCheckBox *>("ApologyShowFps");
    if (!fps || !fps->isChecked() || !fps->isVisible() || nativeFps.isChecked() || nativeFps.isVisible()) return 11;
    if (layout.indexOf(fps)!=0 || !settings.value(fpsOption).toBool()) return 12;
    QStyleOptionButton indicator;
    indicator.initFrom(fps);
    indicator.text=fps->text();
    const auto bounds=fps->style()->subElementRect(QStyle::SE_CheckBoxIndicator,&indicator,fps);
    if (bounds.width()<14 || bounds.height()<14) return 14;
    const auto checked=fps->grab().toImage();
    fps->click();
    if (fps->isChecked() || nativeFps.isChecked() || settings.value(fpsOption).toBool()) return 13;
    const auto unchecked=fps->grab().toImage();
    // The indicator must paint visibly in both states, even under the engine stylesheet.
    const auto point=(QPointF(bounds.center())*checked.devicePixelRatio()).toPoint();
    if (!checked.rect().contains(point) || !unchecked.rect().contains(point) ||
        checked.pixelColor(point)==unchecked.pixelColor(point) || unchecked.pixelColor(point).alpha()==0) return 15;
}
