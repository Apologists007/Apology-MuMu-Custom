#include <QApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QGenericPlugin>
#include <QLabel>
#include <QLineEdit>
#include <QPluginLoader>
#include <QPushButton>
#include <QVBoxLayout>
#include <QTimer>
#include <cstdio>

int main(int argc,char **argv) {
    QApplication app(argc,argv);
    if (argc!=3) return 2;
    const QString mode=QString::fromLocal8Bit(argv[2]);
    QPluginLoader loader(QString::fromLocal8Bit(argv[1]));
    auto *factory=qobject_cast<QGenericPlugin *>(loader.instance());
    if (!factory) {
        qCritical("%s",qPrintable(loader.errorString()));
        return 3;
    }
    std::unique_ptr<QObject> plugin(factory->create("apology",{}));
    if (!plugin) return 4;
    QWidget main;
    auto *layout=new QVBoxLayout(&main);
    auto *title=new QWidget(&main);
    title->setObjectName("XantaresTitleBar");
    new QHBoxLayout(title);
    layout->addWidget(title);
    main.show();
    QElapsedTimer elapsed;
    elapsed.start();
    QTimer tick;
    bool clicked=false;
    QObject::connect(&tick,&QTimer::timeout,&app,[&] {
        if (elapsed.elapsed()>18000) {
            qCritical("Activation fixture timed out in %s",qPrintable(mode));
            app.exit(5);
            return;
        }
        auto *entry=title->findChild<QPushButton *>("ApologyLicenseButton");
        if (!entry) return;
        auto *dialog=main.findChild<QDialog *>("ApologyLicenseDialog");
        if (!dialog) { entry->click(); return; }
        auto *status=dialog->findChild<QLabel *>("ApologyLicenseStatus");
        auto *key=dialog->findChild<QLineEdit *>("ApologyLicenseKey");
        auto *activate=dialog->findChild<QPushButton *>("ApologyLicenseActivate");
        auto *refresh=dialog->findChild<QPushButton *>("ApologyLicenseRefresh");
        if (!status || !key || !activate || !refresh) { app.exit(6); return; }
        if (key->echoMode()!=QLineEdit::Password || dialog->styleSheet().isEmpty()) { app.exit(7); return; }
        if (mode=="activate" && !clicked && refresh->isEnabled()) {
            char input[70]{};
            if (!std::fgets(input,sizeof(input),stdin)) { app.exit(8); return; }
            key->setText(QString::fromLatin1(input).trimmed());
            if (!activate->isEnabled()) { app.exit(9); return; }
            clicked=true;
            activate->click();
            if (!key->text().isEmpty()) { app.exit(10); return; }
        }
        if (mode=="refresh-denied" && !clicked && refresh->isEnabled() &&
            status->text().contains(QStringLiteral("активна"))) {
            clicked=true;
            refresh->click();
        }
        const bool passed=(mode=="activate" && clicked && status->text().contains(QStringLiteral("активна"))) ||
            (mode=="restore" && status->text().contains(QStringLiteral("активна"))) ||
            (mode=="refresh-denied" && clicked && status->text().contains(QStringLiteral("отозвал"))) ||
            (mode=="unlicensed" && status->text().contains(QStringLiteral("Введите ключ")));
        if (passed) app.quit();
    });
    tick.start(50);
    return app.exec();
}
