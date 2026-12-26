#include <QApplication>
#include <QClipboard>
#include <QEvent>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLayout>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <cstdio>

class DialogAnswer : public QObject {
public:
    bool eventFilter(QObject *target, QEvent *event) override {
        if (event->type() != QEvent::Show) return false;
        if (auto *input = qobject_cast<QInputDialog *>(target)) {
            QTimer::singleShot(0, input, [input] {
                input->setTextValue(QStringLiteral("Test added"));
                input->accept();
            });
        } else if (auto *box = qobject_cast<QMessageBox *>(target)) {
            QTimer::singleShot(0, box, [box] { box->button(QMessageBox::Yes)->click(); });
        }
        return false;
    }
};

int main(int argc, char **argv) {
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    DialogAnswer answer;
    app.installEventFilter(&answer);
    QSettings native(QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\XANTARES\\NativeCppPreferences"),
                     QSettings::NativeFormat);
    const auto payload = native.value("crosshair/config").toByteArray();
    const auto config = QJsonDocument::fromJson(payload).object();
    if (!config.contains("Color") || !config.value("Thickness").isDouble()) return 1;

    const auto profilePath = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                           + "/XantaresSettingsLab/profiles.ini";
    QSettings settings(profilePath, QSettings::IniFormat);
    const auto previous = settings.value("crosshairs");
    struct Restore {
        QSettings &settings;
        QVariant previous;
        ~Restore() {
            if (previous.isValid()) settings.setValue("crosshairs", previous);
            else settings.remove("crosshairs");
            settings.sync();
        }
    } restore{settings, previous};

    QVariantMap initial;
    for (const auto *name : {"Test A","Test B","Test C","Test D"})
        initial.insert(QString::fromLatin1(name), QString::fromUtf8(payload));
    settings.setValue("crosshairs", initial);
    settings.sync();

    QWidget page;
    page.setObjectName("CrosshairPage");
    page.setAttribute(Qt::WA_DontShowOnScreen);
    page.resize(540, 420);
    auto *outer = new QVBoxLayout(&page);
    auto *content = new QWidget(&page);
    content->setObjectName("settingsContent");
    outer->addWidget(content);
    auto *base = new QVBoxLayout(content);
    auto *editor = new QWidget(content);
    auto *editorLayout = new QVBoxLayout(editor);
    auto *exportButton = new QPushButton("Export", editor);
    exportButton->setObjectName("CrosshairExportButton");
    auto *importButton = new QPushButton("Import", editor);
    importButton->setObjectName("CrosshairImportButton");
    auto *applyButton = new QPushButton("Apply", editor);
    applyButton->setObjectName("CrosshairApplyButton");
    editorLayout->addWidget(exportButton);
    editorLayout->addWidget(importButton);
    editorLayout->addWidget(applyButton);
    editor->setMinimumHeight(160);
    base->addWidget(editor);
    base->addStretch();
    bool imported = false, applied = false;
    QObject::connect(exportButton, &QPushButton::clicked, [&] { app.clipboard()->setText(QString::fromUtf8(payload)); });
    QObject::connect(importButton, &QPushButton::clicked, [&] { imported = app.clipboard()->text().toUtf8()==payload; });
    QObject::connect(applyButton, &QPushButton::clicked, [&] { applied = true; });
    page.show();
    app.processEvents();

    auto *gallery = content->findChild<QWidget *>("XanCrosshairProfiles");
    if (!gallery || !gallery->isVisible() || editor->isVisible()) return 2;
    auto *add = gallery->findChild<QPushButton *>("AddCrosshairProfile");
    auto *back = gallery->findChild<QPushButton *>("BackToCrosshairGallery");
    auto *save = gallery->findChild<QPushButton *>("SaveCrosshairProfile");
    if (!add || !back || !save || !add->isVisible() || save->isVisible()) return 3;
    auto visibleTools = [gallery](const QString &name) {
        QList<QToolButton *> result;
        for (auto *button : gallery->findChildren<QToolButton *>(name))
            if (button->isVisible()) result.append(button);
        return result;
    };
    const auto originalCards = visibleTools("ApplyCrosshairProfile");
    if (originalCards.size()!=4) return 4;
    originalCards.first()->click();
    if (!imported || !applied || !add->isVisible()) return 5;
    bool verified = false;
    for (auto *label : gallery->findChildren<QLabel *>())
        if (label->property("feedback").toBool())
            verified = label->text()==QStringLiteral("Прицел сохранён в настройках клиента.");
    if (!verified) return 6;

    add->click();
    app.processEvents();
    if (!editor->isVisible() || !save->isVisible() || add->isVisible()) return 7;
    save->click();
    app.processEvents();
    settings.sync();
    if (editor->isVisible() || !add->isVisible() ||
        !settings.value("crosshairs").toMap().contains("Test added") ||
        visibleTools("ApplyCrosshairProfile").size()!=5) return 8;

    bool removed = false;
    for (auto *button : visibleTools("DeleteCrosshairProfile")) {
        if (button->accessibleName().endsWith("Test added")) {
            button->click();
            removed = true;
            break;
        }
    }
    app.processEvents();
    settings.sync();
    if (!removed || settings.value("crosshairs").toMap()!=initial ||
        visibleTools("ApplyCrosshairProfile").size()!=4) return 9;

    add->click();
    app.processEvents();
    if (!back->isVisible() || !editor->isVisible()) return 10;
    back->click();
    app.processEvents();
    if (!add->isVisible() || editor->isVisible()) return 11;
    add->click();
    page.hide();
    page.show();
    app.processEvents();
    if (!add->isVisible() || editor->isVisible()) return 12;
    page.resize(360, 420);
    app.processEvents();
    const auto galleries = content->findChildren<QWidget *>("XanCrosshairProfiles");
    if (galleries.size()!=1 || visibleTools("ApplyCrosshairProfile").size()!=4) return 13;
    puts("OK: gallery by default, apply through native controls, open editor, save, delete, back and reopen.");
    return 0;
}