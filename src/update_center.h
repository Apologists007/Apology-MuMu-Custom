#pragma once

#include "settings_navigation.h"

#include <QCoreApplication>
#include <QDir>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <functional>

class ApologyUpdateCenter final : public QObject {
public:
    explicit ApologyUpdateCenter(QObject *parent)
        : QObject(parent), client(QCoreApplication::applicationDirPath()), probe(this) {
        connect(&probe,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error) {
            if (error==QProcess::FailedToStart) setStatus(checkFailed());
        });
        connect(&probe,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,
            [this](int code,QProcess::ExitStatus exitStatus) {
                const auto lines=QString::fromLatin1(probe.readAllStandardOutput()).trimmed().split('\n');
                static const QRegularExpression version(QStringLiteral("^[0-9]+\\.[0-9]+\\.[0-9]+$"));
                if (code!=0 || exitStatus!=QProcess::NormalExit || lines.size()>2 ||
                    !version.match(lines.first().trimmed()).hasMatch() ||
                    (lines.size()==2 && !version.match(lines.last().trimmed()).hasMatch())) {
                    setStatus(checkFailed());
                    return;
                }
                const auto installed=lines.first().trimmed();
                const auto available=lines.size()==2 ? lines.last().trimmed() : QString();
                auto message=QStringLiteral("Установленная версия — %1").arg(installed);
                message+=available.isEmpty() ? QStringLiteral("\nОбновлений нет.") :
                    QStringLiteral("\nДоступна версия %1.").arg(available);
                setStatus(message);
                if (!available.isEmpty() && notifyOnResult && owner && owner->isVisible())
                    showNotice(available);
            });
    }

    void checkAtStartup(QWidget *window) {
        if (startupChecked) return;
        startupChecked=true;
        owner=window;
        check(true);
    }

    void attachPage(QWidget *shown, const std::function<void(QWidget *)> &showLicense) {
        const apology_settings::Navigation nav(shown);
        if (!nav || nav.frame->findChild<QWidget *>("ApologyUpdateCenter")) return;

        auto *page=new QWidget(nav.pages);
        page->setObjectName("ApologyUpdateCenter");
        auto *layout=new QVBoxLayout(page);
        layout->setContentsMargins(22,18,22,18);
        layout->setSpacing(12);

        auto *title=new QLabel(QStringLiteral("Обновления Apology"),page);
        title->setProperty("apologyHeading",true);
        layout->addWidget(title);
        auto *label=new QLabel(status,page);
        label->setObjectName("ApologyUpdateStatus");
        label->setWordWrap(true);
        layout->addWidget(label);

        auto *actions=new QHBoxLayout;
        auto *checkButton=new QPushButton(QStringLiteral("Проверить"),page);
        checkButton->setAutoDefault(false);
        checkButton->setEnabled(updaterInstalled());
        actions->addWidget(checkButton);
        connect(checkButton,&QPushButton::clicked,page,[this] { check(false); });
        auto *updateButton=new QPushButton(QStringLiteral("Открыть обновления"),page);
        updateButton->setObjectName("ApologyUpdatesButton");
        updateButton->setAutoDefault(false);
        updateButton->setEnabled(updaterInstalled());
        actions->addWidget(updateButton);
        connect(updateButton,&QPushButton::clicked,page,[this,page] { openUpdater(page); });
        actions->addStretch();
        layout->addLayout(actions);

        auto *notesTitle=new QLabel(QStringLiteral("Что нового в 102.0.19"),page);
        notesTitle->setProperty("apologyHeading",true);
        layout->addWidget(notesTitle);
        auto *notes=new QLabel(QStringLiteral(
            "• При входе Apology проверяет обновления и сообщает о новой версии.\n"
            "• В Центре Apology собраны обновления, лицензия и список изменений."),page);
        notes->setWordWrap(true);
        layout->addWidget(notes);

        auto *license=new QPushButton(QStringLiteral("Лицензия Apology"),page);
        license->setObjectName("ApologyLicenseButton");
        license->setAutoDefault(false);
        connect(license,&QPushButton::clicked,page,[page,showLicense] { showLicense(page->window()); });
        layout->addWidget(license,0,Qt::AlignLeft);
        layout->addStretch();

        statusLabels.append(label);
        nav.add(page,QStringLiteral("Центр Apology"),"SettingsNavApology");
    }

private:
    QDir client;
    QProcess probe;
    QPointer<QWidget> owner;
    QList<QPointer<QLabel>> statusLabels;
    QString status=QStringLiteral("Проверка обновлений ещё не выполнена.");
    bool startupChecked=false;
    bool notifyOnResult=false;

    static QString checkFailed() {
        return QStringLiteral("Не удалось проверить обновления. Повторите попытку позже.");
    }

    bool updaterInstalled() const {
        return client.exists("ApologyLauncher.exe") && client.exists("ApologyUpdater.exe");
    }

    void setStatus(const QString &message) {
        status=message;
        statusLabels.removeIf([](const QPointer<QLabel> &label) { return label.isNull(); });
        for (const auto &label : statusLabels) label->setText(status);
    }

    void check(bool notify) {
        if (probe.state()!=QProcess::NotRunning) {
            notifyOnResult |= notify;
            return;
        }
        if (!updaterInstalled()) {
            setStatus(QStringLiteral("Средство обновления Apology недоступно."));
            return;
        }
        notifyOnResult=notify;
        setStatus(QStringLiteral("Проверяем обновления…"));
        probe.start(client.filePath("ApologyLauncher.exe"),{"--check-updates"});
    }

    void showNotice(const QString &version) {
        auto *dialog=new QMessageBox(QMessageBox::Information,QStringLiteral("Обновление Apology"),
            QStringLiteral("Доступна версия %1.").arg(version),QMessageBox::NoButton,owner);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        auto *open=dialog->addButton(QStringLiteral("Открыть обновления"),QMessageBox::ActionRole);
        auto *later=dialog->addButton(QStringLiteral("Позже"),QMessageBox::RejectRole);
        dialog->setDefaultButton(later);
        dialog->setEscapeButton(later);
        connect(open,&QPushButton::clicked,this,[this] { if (owner) openUpdater(owner); });
        dialog->show();
    }

    void openUpdater(QWidget *parent) {
        if (!QProcess::startDetached(client.filePath("ApologyLauncher.exe"),{"--updates"}))
            QMessageBox::warning(parent,QStringLiteral("Обновления Apology"),
                QStringLiteral("Не удалось открыть средство обновления."));
    }
};
