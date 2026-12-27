#include <QApplication>
#include <QDir>
#include <QGenericPlugin>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPluginLoader>
#include <QTemporaryDir>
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
}
