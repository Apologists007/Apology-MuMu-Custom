#include <QApplication>
#include <QDialog>
#include <QKeySequenceEdit>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>
#include <cstdio>

int main(int argc,char **argv) {
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc,argv);
    QSettings settings(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
        + "/XantaresSettingsLab/profiles.ini",QSettings::IniFormat);
    const auto old=settings.value("quickMenu/bind");
    struct Restore {
        QSettings &settings;
        QVariant value;
        ~Restore() {
            if (value.isValid()) settings.setValue("quickMenu/bind",value);
            else settings.remove("quickMenu/bind");
            settings.sync();
        }
    } restore{settings,old};

    QWidget page;
    page.setObjectName("BindsSettingsPage");
    page.setAttribute(Qt::WA_DontShowOnScreen);
    auto *outer=new QVBoxLayout(&page);
    auto *content=new QWidget(&page);
    content->setObjectName("settingsContent");
    outer->addWidget(content);
    auto *rows=new QVBoxLayout(content);
    auto *existing=new QPushButton("Existing bind",content);
    rows->addWidget(existing);
    page.show();
    app.processEvents();

    app.processEvents();
    auto *row=content->findChild<QWidget *>("QuickBindRow");
    auto *button=row?row->findChild<QPushButton *>("QuickBindKey"):nullptr;
    if (!button || !button->isVisible() || rows->indexOf(row)!=0 || rows->indexOf(existing)!=1) {
        std::printf("Row=%d Button=%d Visible=%d RowIndex=%d NativeIndex=%d\n",
                    row!=nullptr,button!=nullptr,button && button->isVisible(),
                    rows->indexOf(row),rows->indexOf(existing));
        return 1;
    }
    const auto key=QKeySequence::fromString("Ctrl+Shift+F10",QKeySequence::PortableText);
    QTimer::singleShot(50,&app,[&] {
        for (auto *widget:QApplication::topLevelWidgets()) {
            auto *dialog=qobject_cast<QDialog *>(widget);
            if (!dialog || !dialog->isVisible()) continue;
            if (auto *input=dialog->findChild<QKeySequenceEdit *>()) {
                input->setKeySequence(key);
                dialog->accept();
                return;
            }
        }
    });
    button->click();
    settings.sync();
    if (settings.value("quickMenu/bind").toString()!=key.toString(QKeySequence::PortableText) ||
        button->text()!=key.toString(QKeySequence::NativeText)) return 2;
    page.hide();
    page.show();
    app.processEvents();
    if (content->findChildren<QWidget *>("QuickBindRow").size()!=1) return 3;
    puts("OK: native BindsSettingsPage, visible key editor, saved binding, no duplicate.");
    return 0;
}