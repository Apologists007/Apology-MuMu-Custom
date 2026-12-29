#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QGenericPlugin>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPixmap>
#include <QPluginLoader>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <memory>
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

    QWidget overlay;
    overlay.setObjectName("RestartConfirmationOverlay");
    overlay.setWindowTitle("XANTARES - XANTARES");
    auto *row = new QVBoxLayout(&overlay);
    QLabel message("<a href='https://example.test/XANTARES'>XANTARES — Restart?</a>", &overlay);
    message.setToolTip("<b>Restart XANTARES</b>");
    row->addWidget(&message);
    overlay.show();

    QPluginLoader loader(app.applicationDirPath() + "/ApologyPlugin.dll");
    std::unique_ptr<QObject> plugin;
    if (QApplication::applicationDisplayName() != "Apology") {
        if (app.arguments().contains("--require-autoload")) return 5;
        const auto keys = loader.metaData().value("MetaData").toObject().value("Keys").toArray();
        if (keys.size() != 1 || keys.first().toString() != "apology") return 5;
        auto *factory = qobject_cast<QGenericPlugin *>(loader.instance());
        if (!factory) return 6;
        plugin.reset(factory->create("apology", {}));
        if (!plugin) return 6;
    }
    if (QApplication::applicationDisplayName() != "Apology" || app.windowIcon().isNull()) return 7;

    app.processEvents();
    if (overlay.windowTitle() != "Apology") return 8;
    if (message.text() != "<a href='https://example.test/XANTARES'>Apology — Restart?</a>") return 9;
    if (message.toolTip() != "<b>Restart Apology</b>") return 10;

    QCheckBox nativeFps(QStringLiteral("Показывать FPS"),&overlay);
    nativeFps.setObjectName("EngineShowFps");
    nativeFps.setChecked(true);
    row->addWidget(&nativeFps);
    nativeFps.show();
    if (overlay.findChild<QCheckBox *>("ApologyShowFps") || !nativeFps.isChecked()) return 11;

    QMessageBox error(QMessageBox::Warning,"XANTARES — Error","Restart XANTARES",QMessageBox::Ok);
    error.setInformativeText("See C:\\ProgramData\\XANTARES\\Logs");
    error.setDetailedText("XANTARES stopped. See https://example.test/XANTARES and XANTARES.exe");
    error.show();
    if (error.windowTitle() != "Apology — Error" || error.text() != "Restart Apology" ||
        error.informativeText() != "See C:\\ProgramData\\XANTARES\\Logs" ||
        error.detailedText() != "Apology stopped. See https://example.test/XANTARES and XANTARES.exe" ||
        error.icon() != QMessageBox::Warning || error.windowIcon().isNull()) return 12;

    QMenu menu("XANTARES",&overlay);
    auto *action = menu.addAction("Close XANTARES");
    action->setToolTip("Close XANTARES");
    action->setData("XANTARES");
    menu.show();
    if (menu.title() != "Apology" || action->text() != "Close Apology" ||
        action->toolTip() != "Close Apology" || action->data().toString() != "XANTARES") return 13;
    action->setText("Restart XANTARES");
    if (action->text() != "Restart Apology") return 14;

    const QString notice = QStringLiteral("© 2026 XANTARES · BlueStacks copyright notice");
    message.setText(notice);
    message.grab();
    if (message.text() != notice) return 15;
    message.setText("XANTARES started");
    message.grab();
    if (message.text() != "Apology started") return 16;

    QWidget loading;
    loading.setObjectName("AppLaunchBackdrop");
    loading.resize(420,240);
    loading.show();
    app.processEvents();
    const auto frame=loading.grab().toImage();
    if (frame.isNull() || frame.pixelColor(210,48)==frame.pixelColor(165,48)) return 17;

    QWidget main;
    main.resize(420,280);
    QWidget titleBrand(&main);
    titleBrand.setObjectName("XantaresRgbBrand");
    titleBrand.setGeometry(80,0,260,40);
    QWidget backdrop(&main);
    backdrop.setObjectName("AppLaunchBackdrop");
    backdrop.setGeometry(0,40,420,240);
    main.show();
    app.processEvents();
    const auto withTitle = backdrop.grab().toImage();
    titleBrand.hide();
    const auto withoutTitle = backdrop.grab().toImage();
    if (withTitle.copy(180,24,60,75) == withoutTitle.copy(180,24,60,75)) return 18;
    if (withTitle.copy(180,120,60,55) != withoutTitle.copy(180,120,60,55)) return 19;
}
