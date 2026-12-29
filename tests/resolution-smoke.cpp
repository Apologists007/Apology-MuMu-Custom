#include "../src/panel.h"
#include "density.moc"
#include <QApplication>
#include <QIntValidator>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <QKeyEvent>

int main(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    QTemporaryDir local;
    if (!local.isValid()) return 1;
    const bool reopened = app.arguments().size() == 2;
    QSettings settings(reopened ? app.arguments().at(1) : local.filePath("resolution.ini"), QSettings::IniFormat);
    QWidget page;
    page.resize(400, 430);
    QLineEdit width(settings.value("width", 1280).toString(), &page);
    QLineEdit height(settings.value("height", 1024).toString(), &page);
    width.setGeometry(12, 24, 100, 30);
    height.setGeometry(124, 24, 100, 30);
    width.setValidator(new QIntValidator(320, 7680, &width));
    height.setValidator(new QIntValidator(320, 7680, &height));
    QWidget dpi(&page);
    dpi.setObjectName("ResolutionDpi200");
    dpi.setGeometry(12, 85, 100, 30);
    QPushButton apply("Apply", &page);
    apply.setGeometry(272, 375, 90, 30);
    QObject::connect(&apply, &QPushButton::clicked, &page, [&] {
        if (!width.hasAcceptableInput() || !height.hasAcceptableInput()) return;
        settings.setValue("width", width.text());
        settings.setValue("height", height.text());
        settings.sync();
    });
    auto *panel = new ResolutionPanel(&page, &width, &height, &dpi);
    page.show();
    app.processEvents();
    if (width.isReadOnly() || height.isReadOnly() || page.childAt(apply.geometry().center()) != &apply ||
        panel->geometry().intersects(width.geometry()) || panel->geometry().intersects(height.geometry())) return 2;
    if (reopened) return width.text() == "1600" && height.text() == "900" ? 0 : 3;
    auto *preset = panel->findChild<QPushButton *>("Size1920x1080");
    if (!preset) return 4;
    preset->click();
    if (width.text() != "1920" || height.text() != "1080" || !preset->isChecked()) return 5;
    const auto type = [](QLineEdit &field, const QString &value) {
        field.selectAll();
        for (const QChar digit : value) {
            QKeyEvent key(QEvent::KeyPress, digit.unicode(), Qt::NoModifier, QString(digit));
            QApplication::sendEvent(&field, &key);
        }
    };
    type(width, "1600");
    type(height, "900");
    if (preset->isChecked() || width.text() != "1600" || height.text() != "900") return 6;
    apply.click();
    return QProcess::execute(QCoreApplication::applicationFilePath(), {settings.fileName()});
}
