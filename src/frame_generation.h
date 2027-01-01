#pragma once

#include "../reshade-6.9.1-apology/source/vulkan/apology_frame_generation_control.hpp"
#include "crosshair_layer.h"
#include "profile_path.h"
#include "settings_help.h"

#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QSpinBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <array>
#include <functional>

namespace apology_fg
{
    enum hud_metric : DWORD {
        hud_original = 1 << 0,
        hud_generated = 1 << 1,
        hud_total = 1 << 2,
        hud_skips = 1 << 3,
        hud_gpu = 1 << 4,
        hud_intervals = 1 << 5,
    };

    constexpr DWORD default_hud = hud_original | hud_generated | hud_total;
    constexpr DWORD all_hud = default_hud | hud_skips | hud_gpu | hud_intervals;

    inline DWORD saved_hud()
    {
        const QSettings settings(profileFile(), QSettings::IniFormat);
        return settings.value("performance/fgHud", uint(default_hud)).toUInt() & all_hud;
    }

    struct rates {
        double original = -1;
        double generated = -1;
        control::counters skipped{};
        control::timing timing{};

        double total() const
        {
            return original >= 0 && generated >= 0 ? original + generated : -1;
        }
    };

    class rate_sampler {
    public:
        rates sample(DWORD pid)
        {
            if (pid != player) {
                player = pid;
                session.reset();
                clock.invalidate();
            }
            if (!session)
                session = open_control(pid);
            if (!session || !session->enabled()) {
                clock.invalidate();
                return {};
            }

            const auto current = session->totals();
            const auto elapsed = clock.isValid() ? clock.nsecsElapsed() : 0;
            rates result;
            result.skipped = current;
            result.timing = session->timings();
            if (elapsed > 0) {
                const auto seconds = double(elapsed) / 1e9;
                result.original = DWORD(current.original - previous.original) / seconds;
                result.generated = DWORD(current.generated - previous.generated) / seconds;
            }
            clock.start();
            previous = current;
            return result;
        }

    private:
        DWORD player = 0;
        std::unique_ptr<control> session;
        QElapsedTimer clock;
        control::counters previous{};
    };

    inline QString description(const control &session)
    {
        if (!session.enabled())
            return QStringLiteral("Генерация выключена.");
        switch (session.state()) {
        case status::active:
            return QStringLiteral("Генерация работает.");
        case status::inactive_window:
            return QStringLiteral("Ожидает возврата в игровое окно.");
        case status::overlay:
            return QStringLiteral("Пауза, пока открыто меню ReShade.");
        case status::unsupported_queue:
        case status::unsupported_present:
            return QStringLiteral("Текущий режим вывода Vulkan несовместим с FG.");
        case status::initialization_failed:
            return QStringLiteral("FG не запустилась. Подробности в ReShade.log.");
        case status::waiting_image:
            return QStringLiteral("Ожидает свободного изображения для промежуточного кадра.");
        case status::deadline:
            return QStringLiteral("Синтетический кадр пропущен по бюджету времени.");
        case status::queue_busy:
            return QStringLiteral("Очередь FG ещё занята. Исходный кадр проходит.");
        case status::native_at_refresh:
            return QStringLiteral("Частота исходных кадров уже заполняет развёртки дисплея.");
        default:
            return QStringLiteral("Ожидает два исходных кадра.");
        }
    }

    class Pane final : public QWidget {
    public:
        Pane(QWidget *parent, std::function<DWORD()> player_pid, DWORD hud,
             std::function<bool(DWORD)> save_hud) :
            QWidget(parent), player_pid(std::move(player_pid)), hud(hud), save_hud(std::move(save_hud))
        {
            setObjectName("PerformanceFrameGeneration");
            auto *layout = new QVBoxLayout(this);
            auto *modeLabel = new QLabel(QStringLiteral("Режим генерации"), this);
            modeBox = new QComboBox(this);
            modeBox->setObjectName("PerformanceFrameGenerationMode");
            modeBox->addItem(QStringLiteral("Выкл."), int(mode::off));
            modeBox->addItem(QStringLiteral("Авто"), int(mode::automatic));
            modeBox->addItem(QStringLiteral("Smooth"), int(mode::smooth));
            modeBox->addItem(QStringLiteral("Low Latency"), int(mode::low_latency));
            modeBox->addItem(QStringLiteral("Unlimited ×2"), int(mode::unlimited));
            modeLabel->setBuddy(modeBox);
            layout->addWidget(modeLabel);
            layout->addLayout(settings_help::beside(modeBox,"Режим генерации",
                "Между исходными кадрами появляются расчётные. Авто учитывает время до обновления экрана, Smooth выравнивает ритм, Low Latency бережёт отклик, ×2 пытается удвоить FPS. Сравни с выключенным при одном лимите. Следи за задержкой и искажением контуров."));

            auto *limits = new QHBoxLayout;
            preset = new QComboBox(this);
            preset->setObjectName("PerformanceFrameGenerationPreset");
            preset->addItem(QStringLiteral("Без ограничений"), 0);
            for (int fps : {60, 80, 90, 120, 180})
                preset->addItem(QStringLiteral("%1 → %2").arg(fps).arg(fps * 2), fps);
            preset->addItem(QStringLiteral("Свой"), -1);
            limit = new QSpinBox(this);
            limit->setObjectName("PerformanceFrameGenerationLimit");
            limit->setRange(0, 2000);
            limit->setSingleStep(10);
            limit->setSpecialValueText(QStringLiteral("Без лимита"));
            limit->setSuffix(QStringLiteral(" FPS"));
            limit->setKeyboardTracking(false);
            limits->addWidget(new QLabel(QStringLiteral("Лимит исходных"), this));
            limits->addLayout(settings_help::beside(preset,"Лимит исходных",
                "Готовая пара задаёт предел исходных FPS и ожидаемый вывод. В Smooth начни с половины герцовки экрана, сравни с работой без лимита. Проверь пропуски и отклик."),1);
            limits->addLayout(settings_help::beside(limit,"Свой лимит",
                "Задаёт точный предел до генерации. Уменьши его на 10 FPS при том же режиме и сравни интервалы Present. Слишком низкий предел замедлит обновление игры даже при плавном выводе."));
            layout->addLayout(limits);

            help = new QLabel(this);
            help->setWordWrap(true);
            layout->addWidget(help);
            state = new QLabel(this);
            state->setWordWrap(true);
            layout->addWidget(state);
            skips = new QLabel(this);
            skips->setWordWrap(true);
            layout->addWidget(skips);
            auto *metrics = new QGridLayout;
            const std::array<std::pair<DWORD, QString>, 6> fields{{
                {hud_original, QStringLiteral("Исходные FPS FG")},
                {hud_generated, QStringLiteral("Сгенерированные FPS")},
                {hud_total, QStringLiteral("FPS вывода Vulkan")},
                {hud_skips, QStringLiteral("Пропуски FG")},
                {hud_gpu, QStringLiteral("Время FG на GPU")},
                {hud_intervals, QStringLiteral("Интервалы Present")},
            }};
            const char *tips[]{
                "Считает реальные кадры до генерации. При том же лимите включи FG и сравни с выводом. Падение исходных FPS может ухудшить отклик.",
                "Считает добавленные кадры. Включи Авто при том же лимите, сопоставь с исходными FPS и проверь контуры на повороте.",
                "Показывает частоту подачи кадров Vulkan. Сравни с выключенной генерацией и частотой экрана. Лишние кадры дисплей может не показать.",
                "Показывает, когда генерация пропустила кадр. Снизь только лимит исходных и сравни со временем FG на GPU.",
                "Время работы видеокарты над дополнительным кадром. Сравни два режима на одной сцене. Рост вместе с пропусками указывает на нехватку времени.",
                "Показывает интервалы между подачами кадров. Сравни Smooth с Авто на одном повороте при равном лимите. Скачки могут ощущаться даже при высоком FPS."
            };
            static_assert(std::size(tips)==std::tuple_size_v<decltype(fields)>);
            for (size_t i = 0; i < fields.size(); ++i) {
                const auto &[bit, caption] = fields[i];
                auto *check = new QCheckBox(caption, this);
                check->setChecked((hud & bit) != 0);
                metrics->addLayout(settings_help::beside(check,caption,tips[i]),int(i / 2),int(i % 2));
                connect(check, &QCheckBox::toggled, this, [this, check, bit](bool enabled) {
                    const auto next = enabled ? this->hud | bit : this->hud & ~bit;
                    if (this->save_hud(next))
                        this->hud = next;
                    else {
                        const QSignalBlocker blocked(check);
                        check->setChecked((this->hud & bit) != 0);
                    }
                });
            }
            layout->addLayout(metrics);
            layout->addStretch();

            connect(preset, &QComboBox::activated, this, [this](int index) {
                const auto fps = preset->itemData(index).toInt();
                if (fps < 0) {
                    limit->setFocus();
                    return;
                }
                limit->setValue(fps);
            });
            connect(limit, &QSpinBox::valueChanged, this, [this](int fps) {
                if (const auto session = open_control(this->player_pid()))
                    session->set_source_limit(DWORD(fps));
                refresh();
            });

            connect(modeBox, &QComboBox::currentIndexChanged, this, [this](int index) {
                if (index < 0)
                    return;
                const auto selected = static_cast<mode>(modeBox->itemData(index).toInt());
                if (const auto session = open_control(this->player_pid())) {
                    if (selected != mode::off) {
                        const auto crosshair = reticle::nativeConfig();
                        const double halfExtent = qAbs(crosshair.value("Gap").toDouble()) +
                            crosshair.value("Length").toDouble() + crosshair.value("Thickness").toDouble() / 2 +
                            (crosshair.value("OutlineEnabled").toBool() ? crosshair.value("OutlineThickness").toDouble() : 0);
                        // The external Apology reticle is drawn after Vulkan. Keep only
                        // a small guard for the guest HUD unless a native reticle is baked in.
                        const double radius = crosshair.value("Enabled").toBool() ? halfExtent + 2 : 12;
                        session->set_crosshair_radius(DWORD(qCeil(qBound(12., radius, 128.))));
                    }
                    session->set_mode(selected);
                }
                refresh();
            });
            update.setInterval(500);
            connect(&update, &QTimer::timeout, this, [this] { refresh(); });
            refresh();
        }

    protected:
        void showEvent(QShowEvent *) override
        {
            refresh();
            update.start();
        }
        void hideEvent(QHideEvent *) override { update.stop(); }

    private:
        void refresh()
        {
            const auto session = open_control(player_pid());
            const QSignalBlocker blocked(modeBox);
            const QSignalBlocker blockedPreset(preset);
            const QSignalBlocker blockedLimit(limit);
            modeBox->setEnabled(bool(session));
            preset->setEnabled(bool(session));
            limit->setEnabled(bool(session));
            const auto selected = session ? session->selected_mode() : mode::off;
            modeBox->setCurrentIndex(modeBox->findData(int(selected)));
            const auto fps = session ? int(session->source_limit()) : 0;
            limit->setValue(fps);
            const int matched = preset->findData(fps);
            preset->setCurrentIndex(matched >= 0 ? matched : preset->findData(-1));
            switch (selected) {
            case mode::smooth:
                help->setText(QStringLiteral("Smooth подаёт исходные кадры до половины развёртки и выдерживает ритм пары. На 180 Гц цель — 90 + 90."));
                break;
            case mode::low_latency:
                help->setText(QStringLiteral("Low Latency отдаёт приоритет исходным кадрам и пропускает синтез при нехватке времени."));
                break;
            case mode::unlimited:
                help->setText(QStringLiteral("Unlimited ×2 пытается добавить кадр к каждому исходному независимо от герцовки. Это цель Vulkan, а не частота дисплея."));
                break;
            case mode::automatic:
                help->setText(QStringLiteral("Авто добавляет кадры в доступные интервалы дисплея и учитывает стоимость генерации."));
                break;
            default:
                help->setText(QStringLiteral("Выбери режим. Пресет действует только во время FG и не меняет лимит движка."));
                break;
            }
            state->setText(session ? description(*session) :
                QStringLiteral("Доступно после запуска игры с совместимым Vulkan-выводом."));
            const auto counts = session ? session->totals() : control::counters{};
            skips->setVisible(bool(session));
            skips->setText(QStringLiteral("Пропуски с запуска: буфер %1, очередь %2, срок %3, ошибка %4, режим %5.")
                .arg(counts.no_image).arg(counts.busy).arg(counts.deadline)
                .arg(counts.rejected).arg(counts.policy));
        }

        std::function<DWORD()> player_pid;
        DWORD hud;
        std::function<bool(DWORD)> save_hud;
        QComboBox *modeBox;
        QComboBox *preset;
        QSpinBox *limit;
        QLabel *help;
        QLabel *state;
        QLabel *skips;
        QTimer update;
    };
}
