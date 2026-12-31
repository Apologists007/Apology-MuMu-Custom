#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QFile>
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
#include "../src/fullscreen_toast.h"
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
    if (!root.mkdir("XantaresSettingsLab")) return 3;
    QFile legacyProfile(oldProfile);
    if (!legacyProfile.open(QIODevice::WriteOnly) || profileFile(root) != oldProfile) return 3;
    legacyProfile.close();
    if (!root.mkdir("Apology")) return 4;
    QFile currentProfile(newProfile);
    if (!currentProfile.open(QIODevice::WriteOnly) || profileFile(root) != newProfile) return 4;
    currentProfile.close();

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

    const auto fullscreen = QStringLiteral("ПОЛНОЭКРАННЫЙ РЕЖИМ");
    if (!apology_toast::isFullscreenMessage(fullscreen) ||
        !apology_toast::isFullscreenMessage(QStringLiteral("Full screen mode")) ||
        apology_toast::isFullscreenMessage(QStringLiteral("Android запущен"))) return 20;
    for (const qreal dpr : {1., 1.5}) {
        QImage toast(qRound(320*dpr), qRound(72*dpr), QImage::Format_ARGB32_Premultiplied);
        toast.setDevicePixelRatio(dpr);
        toast.fill(Qt::magenta);
        QPainter painter(&toast);
        const auto colors = apologyPalette(0, QColor(), QColor());
        if (!apology_toast::paintFullscreen(painter, QRectF(0,0,320,72), fullscreen, colors)) return 21;
        painter.end();
        if (toast.pixelColor(0,0).alpha() != 0 ||
            toast.pixelColor(qRound(150*dpr),qRound(64*dpr)) == QColor(Qt::magenta)) return 22;
        const auto crest = toast.copy(qRound(14*dpr),qRound(16*dpr),qRound(40*dpr),qRound(40*dpr));
        if (crest.pixelColor(crest.width()/2,crest.height()/2) ==
            crest.pixelColor(0,crest.height()-1)) return 23;
    }
}
