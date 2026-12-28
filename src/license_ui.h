#pragma once

#include <apology/rights.hpp>
#include <apology/licensing.hpp>
#include "dragon.h"
#include "gothic_style.h"
#include <QApplication>
#include <QDateTime>
#include <QDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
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
            Client client(apology::licensing::windows_release_config());
            auto online = client.refresh_for_launch().get();
            auto details = online.checked_at ? online : client.check_features();
            return Startup{std::move(client), std::move(online), std::move(details)};
        });
        connect(&timer,&QTimer::timeout,this,[this] { poll(); });
        timer.start(200);
    }

    ~ApologyLicense() override { delete dialog.data(); }

    bool allows(Feature feature) const { return rights.allows(feature); }

    std::function<void()> changed;

    void show(QWidget *parent, bool startupGate = false) {
        if (!dialog) {
            closeOnAdmission = startupGate;
            dialog = new QDialog(parent);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->setWindowModality(Qt::ApplicationModal);
            dialog->setObjectName("ApologyLicenseDialog");
            dialog->setWindowTitle(QStringLiteral("Лицензия Apology"));
            dialog->setWindowIcon(apologyWindowIcon());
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
            auto *title = new QLabel(QStringLiteral("Лицензия Apology"),dialog);
            title->setProperty("apologyHeading",true);
            header->addWidget(icon);
            header->addWidget(title,1);
            layout->addLayout(header);

            statusLabel = new QLabel(dialog);
            statusLabel->setObjectName("ApologyLicenseStatus");
            statusLabel->setProperty("feedback",true);
            statusLabel->setWordWrap(true);
            layout->addWidget(statusLabel);

            auto *detailsLayout = new QFormLayout;
            expirationLabel = new QLabel(dialog);
            expirationLabel->setObjectName("ApologyLicenseExpiration");
            remainingLabel = new QLabel(dialog);
            remainingLabel->setObjectName("ApologyLicenseRemaining");
            offlineLabel = new QLabel(dialog);
            offlineLabel->setWordWrap(true);
            checkTimeLabel = new QLabel(dialog);
            checkTimeLabel->setObjectName("ApologyLicenseLastCheck");
            detailsLayout->addRow(QStringLiteral("Действует до"),expirationLabel);
            detailsLayout->addRow(QStringLiteral("Осталось"),remainingLabel);
            detailsLayout->addRow(QStringLiteral("Автономная работа"),offlineLabel);
            detailsLayout->addRow(QStringLiteral("Последний ответ сервера"),checkTimeLabel);
            layout->addLayout(detailsLayout);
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
            refreshButton = new QPushButton(dialog);
            refreshButton->setObjectName("ApologyLicenseRefresh");
            refreshButton->setAutoDefault(false);
            closeButton = new QPushButton(dialog);
            closeButton->setObjectName("ApologyLicenseClose");
            closeButton->setAutoDefault(false);
            buttons->addWidget(activateButton);
            buttons->addWidget(refreshButton);
            buttons->addStretch();
            buttons->addWidget(closeButton);
            layout->addLayout(buttons);

            connect(input,&QLineEdit::textChanged,dialog,[this] { updateDialog(); });
            connect(activateButton,&QPushButton::clicked,dialog,[this] { exchange(true); });
            connect(refreshButton,&QPushButton::clicked,dialog,[this] { exchange(false); });
            connect(closeButton,&QPushButton::clicked,dialog,&QDialog::close);
            connect(dialog,&QDialog::finished,this,[this] {
                if (!allows(Feature::core)) QCoreApplication::quit();
            });
        }
        if (!timer.isActive()) timer.start();
        updateDialog();
        dialog->show();
        dialog->raise();
        dialog->activateWindow();
    }

private:
    struct Startup {
        Client client;
        Result online;
        Result details;
    };

    template<class T> static bool ready(const std::future<T> &future) {
        return future.valid() && future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }

    static QString message(const Result &result) {
        switch (result.status) {
        case Status::allowed: return QStringLiteral("Лицензия активна.");
        case Status::not_activated: return QStringLiteral("Введите ключ, чтобы активировать лицензию на этом устройстве.");
        case Status::expired: return QStringLiteral("Срок действия лицензии истёк.");
        case Status::denied:
            if (result.code=="LICENSE_EXPIRED") return QStringLiteral("Срок лицензии истёк.");
            if (result.code=="CUSTOMER_DISABLED") return QStringLiteral("Учётная запись заблокирована.");
            if (result.code=="UPDATE_REQUIRED") return QStringLiteral("Для этой лицензии требуется обновление Apology.");
            if (result.code=="ACTIVATION_RESET") return QStringLiteral("Привязка устройства сброшена. Обратитесь в поддержку.");
            return QStringLiteral("Сервер отозвал доступ по этой лицензии.");
        case Status::feature_missing: return QStringLiteral("Лицензия не включает Apology для Windows.");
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
        case Status::unavailable:
            if (result.code=="NETWORK_TIMEOUT") return QStringLiteral("Время ожидания ответа сервера истекло.");
            if (result.code=="SERVICE_UNAVAILABLE")
                return QStringLiteral("Сервер лицензий Apology временно недоступен. Повторите попытку позже.");
            return QStringLiteral("Сервер лицензий недоступен. Проверьте подключение к интернету.");
        case Status::invalid_response:
        case Status::invalid_signature: return QStringLiteral("Не удалось подтвердить ответ сервера лицензий.");
        case Status::not_due: return {};
        }
        return {};
    }

    static QString formatDate(std::int64_t seconds) {
        return QLocale(QLocale::Russian).toString(QDateTime::fromSecsSinceEpoch(seconds),QLocale::ShortFormat);
    }

    static QString timeRemaining(std::int64_t seconds) {
        const auto minutes = (seconds + 59) / 60;
        if (minutes <= 0) return QStringLiteral("Истекло");
        if (minutes >= 1440) return QStringLiteral("%1 д. %2 ч.").arg(minutes/1440).arg(minutes/60%24);
        if (minutes >= 60) return QStringLiteral("%1 ч. %2 мин.").arg(minutes/60).arg(minutes%60);
        return QStringLiteral("%1 мин.").arg(minutes);
    }

    void updateDialog() {
        if (!dialog || !statusLabel) return;
        const bool pending = initialization.valid() || network.valid();
        const bool admitted = allows(Feature::core);
        QString description = pending ? QStringLiteral("Проверяем лицензию через интернет…")
            : networkStatus ? message(*networkStatus) : QString{};
        if (!pending && admitted && networkStatus && networkStatus->status != Status::allowed)
            description += QStringLiteral("\nТекущий сеанс продолжается.");
        statusLabel->setText(description);
        const auto expiry = details ? details->license_expires_at : std::nullopt;
        const auto unknown = QStringLiteral("—");
        const auto perpetual = QStringLiteral("Бессрочная");
        expirationLabel->setText(expiry ? formatDate(*expiry) : details ? perpetual : unknown);
        remainingLabel->setText(expiry ? timeRemaining(*expiry-QDateTime::currentSecsSinceEpoch())
                                      : details ? perpetual : unknown);
        checkTimeLabel->setText(details ? formatDate(*details->checked_at) : unknown);
        offlineLabel->setText(admitted ? QStringLiteral("До конца срока текущего разрешения")
                                      : QStringLiteral("Для запуска нужен интернет"));
        activateButton->setEnabled(client && !pending && input->text().trimmed().size()==36);
        refreshButton->setEnabled(client && !pending);
        refreshButton->setText(!admitted && networkStatus && networkStatus->status != Status::not_activated
            ? QStringLiteral("Повторить проверку") : QStringLiteral("Проверить сейчас"));
        closeButton->setText(admitted ? QStringLiteral("Закрыть") : QStringLiteral("Выйти"));
    }

    void exchange(bool activation) {
        if (!client || network.valid()) return;
        try {
            if (activation) {
                auto key = input->text().trimmed().toLatin1();
                input->clear();
                network = client->activate(std::string(key.constData(),std::size_t(key.size())));
                SecureZeroMemory(key.data(),std::size_t(key.size()));
            } else network = client->refresh_for_launch();
        } catch (...) {
            networkStatus = Result(Status::storage_error);
        }
        updateDialog();
    }

    void acceptResult(Result result) {
        rights.publish(result);
        if (result.checked_at) details = result;
        if (result.status == Status::allowed && !allows(Feature::core))
            result.status = Status::feature_missing;
        networkStatus = std::move(result);
        updateAdmission();
        if (closeOnAdmission && dialog && allows(Feature::core)) dialog->accept();
    }

    void updateAdmission() {
        const auto features = rights.features();
        if (features == appliedFeatures) return;
        if (!features && networkStatus && networkStatus->status == Status::allowed)
            networkStatus = Result(Status::expired);
        appliedFeatures = features;
        if (changed) changed();
    }

    void poll() {
        if (ready(initialization)) {
            try {
                auto startup = initialization.get();
                client.emplace(std::move(startup.client));
                if (startup.details.checked_at) details = std::move(startup.details);
                acceptResult(std::move(startup.online));
            } catch (...) {
                networkStatus = Result(Status::storage_error);
            }
        }
        if (ready(network)) {
            try { acceptResult(network.get()); }
            catch (...) { networkStatus = Result(Status::storage_error); }
        }
        updateAdmission();
        updateDialog();
        if (!initialization.valid() && !network.valid() && (!dialog || !dialog->isVisible())) {
            if (appliedFeatures) timer.setInterval(1000);
            else timer.stop();
        }
    }

    apology::licensing::Rights rights;
    std::uint32_t appliedFeatures = 0;
    QTimer timer;
    std::optional<Client> client;
    std::future<Startup> initialization;
    std::future<Result> network;
    std::optional<Result> details, networkStatus;
    bool closeOnAdmission = false;
    QPointer<QDialog> dialog;
    QPointer<QLabel> statusLabel, expirationLabel, remainingLabel, offlineLabel, checkTimeLabel;
    QPointer<QLineEdit> input;
    QPointer<QPushButton> activateButton, refreshButton, closeButton;
};
