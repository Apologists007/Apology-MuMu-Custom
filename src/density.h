#pragma once

#include <QIntValidator>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>

class AndroidDensity final : public QObject {
    Q_OBJECT

public:
    static AndroidDensity &instance() {
        static auto *controller = new AndroidDensity(qApp);
        return *controller;
    }

    bool isBusy() const { return busy; }
    int activeValue() const { return active; }
    QString statusText() const { return status; }

    void run(int value = 0) {
        if (busy) return;
        requested = value;
        readingBack = value == 0;
        busy = true;
        status = QStringLiteral("Проверяю DPI Android…");
        emit changed(false);
        startAdb(value);
    }

signals:
    void changed(bool readBack);

private:
    explicit AndroidDensity(QObject *parent) : QObject(parent) {
        auto *timeout = new QTimer(this);
        timeout->setSingleShot(true);
        connect(timeout, &QTimer::timeout, &adb, &QProcess::kill);
        connect(&adb, &QProcess::started, timeout, [timeout] { timeout->start(5000); });
        connect(&adb, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) failed();
        });
        connect(&adb, &QProcess::finished, this, [this, timeout](int code, QProcess::ExitStatus status) {
            timeout->stop();
            const auto output = QString::fromUtf8(adb.readAllStandardOutput());
            const auto errors = adb.readAllStandardError();
            if (code || status != QProcess::NormalExit || !errors.isEmpty()) {
                failed();
            } else if (!readingBack) {
                readingBack = true;
                startAdb();
            } else {
                finishRead(output);
            }
        });
        adb.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
            args->flags |= CREATE_NO_WINDOW;
        });
    }

    void finishRead(const QString &output) {
        static const QRegularExpression physicalPattern(QStringLiteral("Physical density: ([0-9]+)"));
        static const QRegularExpression overridePattern(QStringLiteral("Override density: ([0-9]+)"));
        const int physical = physicalPattern.match(output).captured(1).toInt();
        const int override = overridePattern.match(output).captured(1).toInt();
        if (physical <= 0) {
            failed();
            return;
        }

        active = override ? override : physical;
        auto message = QStringLiteral("Активный DPI  ·  %1").arg(active);
        if (requested && requested != active) {
            message = QStringLiteral("Android не подтвердил изменение. Активный DPI  ·  %1").arg(active);
        } else if (requested) {
            QSettings profiles(profileFile(), QSettings::IniFormat);
            profiles.setValue("density/selectedPreset", requested);
            profiles.sync();
            if (profiles.status() != QSettings::NoError)
                message = QStringLiteral("DPI %1 применён, но не удалось сохранить выбор.").arg(active);
        }
        status = message;
        busy = false;
        emit changed(true);
    }

    void failed() {
        status = QStringLiteral("DPI не подтверждён. Дождись запуска Android и повтори.");
        busy = false;
        emit changed(false);
    }

    void startAdb(int value = 0) {
        QStringList args{"-s", "127.0.0.1:16673", "shell", "wm", "density"};
        if (value) args.append(QString::number(value));
        const auto programFiles = qEnvironmentVariable("ProgramFiles");
        adb.start(programFiles + "/XANTARES/XANTARESRuntime/nx_main/adb.exe", args);
    }

    QProcess adb;
    int requested = 0;
    bool readingBack = true;
    bool busy = false;
    int active = 0;
    QString status;
};


class AndroidDensityRow final : public QWidget {
public:
    explicit AndroidDensityRow(QWidget *parent) : QWidget(parent), density(AndroidDensity::instance()) {
        setObjectName("XanAndroidDensity");
        styleSettingsRow(this);
        setStyleSheet(styleSheet() + QStringLiteral("QPushButton[dpiPreset=true] { padding:0 8px; }"));
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(4);
        layout->addWidget(new QLabel(QStringLiteral("DPI ANDROID"), this));

        auto *choices = new QHBoxLayout;
        choices->setSpacing(14);
        for (int value : {200, 240, 360}) {
            auto *button = new QPushButton(QStringLiteral("%1 DPI").arg(value), this);
            button->setObjectName(QStringLiteral("Density%1").arg(value));
            button->setProperty("dpiPreset", true);
            button->setCheckable(true);
            button->setAutoDefault(false);
            button->setFixedSize(96, 32);
            button->setCursor(Qt::PointingHandCursor);
            choices->addWidget(button);
            presets.append({button, value});
            connect(button, &QPushButton::clicked, this, [this, value] {
                custom->setText(QString::number(value));
                refreshControls();
            });
        }
        choices->addStretch();
        layout->addLayout(choices);
        layout->addSpacing(4);

        auto *row = new QHBoxLayout;
        row->addWidget(new QLabel(QStringLiteral("Свой DPI"), this));
        custom = new QLineEdit(this);
        custom->setObjectName("CustomDensity");
        custom->setAccessibleName(QStringLiteral("Свой DPI Android"));
        custom->setPlaceholderText("72–1024");
        custom->setFixedWidth(68);
        custom->setAlignment(Qt::AlignCenter);
        custom->setStyleSheet(QStringLiteral(R"(
            QLineEdit#CustomDensity, QLineEdit#CustomDensity:focus {
                background-color:rgba(255,255,255,10);
                border:0;
                border-radius:8px;
                padding:0 4px;
            }
        )"));
        auto *validator = new QIntValidator(72, 1024, custom);
        validator->setLocale(QLocale::c());
        custom->setValidator(validator);
        row->addWidget(custom);

        apply = new QPushButton(QStringLiteral("Применить DPI"), this);
        apply->setObjectName("ApplyDensity");
        apply->setAutoDefault(false);
        row->addWidget(apply);
        row->addStretch();
        layout->addLayout(row);

        state = new QLabel(this);
        state->setMinimumHeight(16);
        state->setWordWrap(true);
        state->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        state->setProperty("feedback", true);
        layout->addWidget(state);

        QSettings profiles(profileFile(), QSettings::IniFormat);
        const auto legacyPresets = profiles.value("density/presets").toStringList();
        const int saved = profiles.value("density/selectedPreset", legacyPresets.value(legacyPresets.size() - 1)).toInt();
        const int initial = density.activeValue() > 0 ? density.activeValue() : saved;
        if (initial > 0) custom->setText(QString::number(initial));

        connect(custom, &QLineEdit::textChanged, this, [this] { refreshControls(); });
        connect(apply, &QPushButton::clicked, this, [this] {
            const int value = selectedValue();
            if (value > 0) density.run(value);
        });
        connect(&density, &AndroidDensity::changed, this, [this](bool readBack) {
            if (readBack) custom->setText(QString::number(density.activeValue()));
            state->setText(density.statusText());
            refreshControls();
        });
        state->setText(density.statusText());
        refreshControls();
    }

protected:
    void showEvent(QShowEvent *event) override {
        QWidget::showEvent(event);
        density.run();
    }

private:
    int selectedValue() const {
        return custom->hasAcceptableInput() ? custom->text().toInt() : 0;
    }

    void refreshControls() {
        const int selected = selectedValue();
        const bool busy = density.isBusy();
        for (const auto &[button, value] : presets) {
            button->setChecked(value == selected);
            button->setEnabled(!busy);
        }
        custom->setEnabled(!busy);
        apply->setEnabled(!busy && selected > 0);
    }

    AndroidDensity &density;
    QList<QPair<QPushButton *, int>> presets;
    QLineEdit *custom;
    QPushButton *apply;
    QLabel *state;
};
