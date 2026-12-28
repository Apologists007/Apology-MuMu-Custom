#pragma once

#include <apology/rights.hpp>
#include <apology/staging.hpp>
#include "dragon.h"
#include "gothic_style.h"
#include <QApplication>
#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QStyleFactory>
#include <QTimer>
#include <QVBoxLayout>
#include <chrono>
#include <functional>

class ApologyLicense final : public QObject {
public:
    using Feature = apology::licensing::Feature;
    using Status = apology::licensing::Status;
    using Result = apology::licensing::Result;
    using Client = apology::licensing::Client;

    explicit ApologyLicense(QObject *parent) : QObject(parent) {
        initialization = std::async(std::launch::async, [] {
            return Client(apology::licensing::staging_config(true));
        });
        connect(&timer,&QTimer::timeout,this,[this] { poll(); });
        timer.start(200);
    }

    ~ApologyLicense() override { delete dialog.data(); }

    bool allows(Feature feature) const { return rights.allows(feature); }

    std::function<void()> changed;

    void show(QWidget *parent) {
        if (!dialog) {
            dialog = new QDialog(parent);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->setObjectName("ApologyLicenseDialog");
            dialog->setWindowTitle(QStringLiteral("Лицензия Apology"));
            dialog->setMinimumWidth(420);
            auto *style = new gothic::Style(QStyleFactory::create(QStringLiteral("Fusion")));
            style->setParent(dialog);
            dialog->setStyle(style);
            dialog->setStyleSheet(gothic::sheet(apologyPalette(0, {}, {})));

            auto *layout = new QVBoxLayout(dialog);
            layout->setContentsMargins(22,18,22,18);
            layout->setSpacing(12);
            auto *header = new QHBoxLayout;
            auto *icon = new QLabel(dialog);
            icon->setPixmap(apologyIconPixmap(46));
            auto *title = new QLabel(QStringLiteral("Активация Apology"),dialog);
            title->setProperty("apologyHeading",true);
            header->addWidget(icon);
            header->addWidget(title,1);
            layout->addLayout(header);

            statusLabel = new QLabel(dialog);
            statusLabel->setObjectName("ApologyLicenseStatus");
            statusLabel->setProperty("feedback",true);
            statusLabel->setWordWrap(true);
            layout->addWidget(statusLabel);
            auto *codeLabel = new QLabel(QStringLiteral("Ключ лицензии"),dialog);
            input = new QLineEdit(dialog);
            input->setObjectName("ApologyLicenseKey");
            input->setPlaceholderText(QStringLiteral("AP1-…"));
            input->setEchoMode(QLineEdit::Password);
            input->setMaxLength(64);
            codeLabel->setBuddy(input);
            layout->addWidget(codeLabel);
            layout->addWidget(input);

            auto *buttons = new QHBoxLayout;
            activateButton = new QPushButton(QStringLiteral("Активировать"),dialog);
            activateButton->setObjectName("ApologyLicenseActivate");
            refreshButton = new QPushButton(QStringLiteral("Проверить"),dialog);
            refreshButton->setObjectName("ApologyLicenseRefresh");
            refreshButton->setAutoDefault(false);
            auto *close = new QPushButton(QStringLiteral("Закрыть"),dialog);
            close->setAutoDefault(false);
            buttons->addWidget(activateButton);
            buttons->addWidget(refreshButton);
            buttons->addStretch();
            buttons->addWidget(close);
            layout->addLayout(buttons);

            connect(input,&QLineEdit::textChanged,dialog,[this] { updateDialog(); });
            connect(activateButton,&QPushButton::clicked,dialog,[this] { exchange(true); });
            connect(refreshButton,&QPushButton::clicked,dialog,[this] { exchange(false); });
            connect(close,&QPushButton::clicked,dialog,&QDialog::close);
        }
        updateDialog();
        dialog->show();
        dialog->raise();
        dialog->activateWindow();
    }

private:
    using Clock = std::chrono::steady_clock;

    template<class T> static bool ready(const std::future<T> &future) {
        return future.valid() && future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }

    static QString message(const Result &result) {
        switch (result.status) {
        case Status::allowed: return QStringLiteral("Лицензия активна.");
        case Status::not_activated: return QStringLiteral("Введите ключ, чтобы активировать лицензию на этом устройстве.");
        case Status::expired: return QStringLiteral("Срок лицензии или автономного доступа истёк. Подключитесь к интернету и нажмите «Проверить».");
        case Status::denied:
            if (result.code=="EXPIRED" || result.code=="LICENSE_EXPIRED") return QStringLiteral("Срок лицензии истёк.");
            return QStringLiteral("Сервер отозвал доступ по этой лицензии.");
        case Status::feature_missing: return QStringLiteral("Лицензия не включает этот модуль.");
        case Status::update_required: return QStringLiteral("Для этой лицензии требуется обновление Apology.");
        case Status::device_unavailable: return QStringLiteral("Ключ устройства недоступен. Обратитесь в поддержку для переноса лицензии.");
        case Status::clock_untrusted: return QStringLiteral("Проверьте дату и время Windows и обновите лицензию через интернет.");
        case Status::rollback: return QStringLiteral("Локальные данные лицензии требуют проверки через интернет.");
        case Status::invalid_input: return QStringLiteral("Проверьте формат ключа лицензии.");
        case Status::storage_error: return QStringLiteral("Не удалось открыть защищённое хранилище лицензии.");
        case Status::backoff: return QStringLiteral("Повторите проверку через %1 с.").arg(result.retry_after);
        case Status::busy: return QStringLiteral("Лицензия уже проверяется в другом процессе.");
        case Status::server_error:
            if (result.code=="ACTIVATION_DENIED") return QStringLiteral("Ключ лицензии не принят.");
            if (result.code=="ACTIVATION_RETIRED") return QStringLiteral("Привязка устройства сброшена. Обратитесь в поддержку.");
            if (result.code=="DEVICE_LIMIT") return QStringLiteral("Лицензия уже привязана к другому устройству.");
            return QStringLiteral("Сервер не смог выполнить запрос.");
        case Status::unavailable: return QStringLiteral("Сервер лицензий недоступен.");
        case Status::invalid_response:
        case Status::invalid_signature: return QStringLiteral("Не удалось подтвердить ответ сервера лицензий.");
        case Status::not_due: return {};
        }
        return {};
    }

    void updateDialog() {
        if (!dialog || !statusLabel) return;
        const bool pending = network.valid();
        QString description = local ? message(*local) : QStringLiteral("Проверяем сохранённую лицензию…");
        if (allows(Feature::core)) description = QStringLiteral("Лицензия Apology активна.");
        else if (local && local->status==Status::allowed)
            description = QStringLiteral("Сохранённая лицензия не включает Apology Core или требует повторной проверки.");
        if (pending) description += QStringLiteral("\nСвязываемся с сервером…");
        else if (networkStatus && networkStatus->status!=Status::allowed &&
                 networkStatus->status!=Status::not_due && networkStatus->status!=Status::not_activated &&
                 networkStatus->status!=Status::denied) {
            const auto detail = message(*networkStatus);
            if (!detail.isEmpty() && detail!=description) description += QStringLiteral("\n") + detail;
            if (networkStatus->status==Status::unavailable && allows(Feature::core))
                description += QStringLiteral(" Доступна автономная работа.");
        }
        statusLabel->setText(description);
        activateButton->setEnabled(client && !pending && input->text().trimmed().size()==36);
        refreshButton->setEnabled(client && !pending);
    }

    void exchange(bool activation) {
        if (!client || network.valid()) return;
        try {
            if (activation) {
                auto key = input->text().trimmed().toLatin1();
                input->clear();
                network = client->activate(std::string(key.constData(),std::size_t(key.size())));
                SecureZeroMemory(key.data(),std::size_t(key.size()));
            } else network = client->refresh();
        } catch (...) {
            networkStatus = Result(Status::storage_error);
        }
        updateDialog();
    }

    void poll() {
        if (ready(initialization)) {
            try { client.emplace(initialization.get()); }
            catch (...) { local = Result(Status::storage_error); }
        }
        const auto now = Clock::now();
        if (ready(network)) {
            try { networkStatus = network.get(); }
            catch (...) { networkStatus = Result(Status::storage_error); }
            nextLocal = now;
            nextRefresh = now + std::chrono::minutes(5);
        }
        if (ready(check)) {
            try { local = check.get(); }
            catch (...) { local = Result(Status::storage_error); }
            rights.publish(*local);
        }
        if (client && !check.valid() && now>=nextLocal) {
            try {
                check = std::async(std::launch::async,[client=*client] { return client.check_features(); });
                nextLocal = now + std::chrono::seconds(10);
            } catch (...) {
                local = Result(Status::storage_error);
                rights.publish(*local);
                nextLocal = now + std::chrono::seconds(10);
            }
        }
        if (client && local && local->status!=Status::not_activated && !network.valid() && now>=nextRefresh) {
            nextRefresh = now + std::chrono::minutes(5);
            try { network = client->refresh_if_due(); }
            catch (...) { networkStatus = Result(Status::storage_error); }
        }
        const auto features = rights.features();
        if (features!=lastFeatures) {
            lastFeatures = features;
            if (changed) changed();
        }
        updateDialog();
    }

    apology::licensing::Rights rights;
    QTimer timer;
    std::optional<Client> client;
    std::future<Client> initialization;
    std::future<Result> check, network;
    std::optional<Result> local, networkStatus;
    Clock::time_point nextLocal{}, nextRefresh{};
    std::uint32_t lastFeatures = 0;
    QPointer<QDialog> dialog;
    QPointer<QLabel> statusLabel;
    QPointer<QLineEdit> input;
    QPointer<QPushButton> activateButton, refreshButton;
};
