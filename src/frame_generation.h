#pragma once

#include "../reshade-6.9.1-apology/source/vulkan/apology_frame_generation_control.hpp"
#include "crosshair_layer.h"

#include <QComboBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <functional>

namespace apology_fg
{
    struct rates {
        double original = -1;
        double generated = -1;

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
        case status::native_at_refresh:
            return QStringLiteral("Частота исходных кадров уже заполняет развёртки дисплея.");
        default:
            return QStringLiteral("Ожидает два исходных кадра.");
        }
    }

    class Pane final : public QWidget {
    public:
        Pane(QWidget *parent, std::function<DWORD()> player_pid) :
            QWidget(parent), player_pid(std::move(player_pid))
        {
            setObjectName("PerformanceFrameGeneration");
            auto *layout = new QVBoxLayout(this);
            auto *modeLabel = new QLabel(QStringLiteral("Режим генерации"), this);
            modeBox = new QComboBox(this);
            modeBox->setObjectName("PerformanceFrameGenerationMode");
            modeBox->addItem(QStringLiteral("Выкл."), int(mode::off));
            modeBox->addItem(QStringLiteral("Авто"), int(mode::automatic));
            modeBox->addItem(QStringLiteral("2×"), int(mode::double_rate));
            modeLabel->setBuddy(modeBox);
            layout->addWidget(modeLabel);
            layout->addWidget(modeBox);

            auto *help = new QLabel(QStringLiteral(
                "Авто добавляет кадры Ghostframe в свободные интервалы дисплея. "
                "2× подаёт исходные кадры с частотой до половины развёртки и добавляет по одному промежуточному. "
                "На 180 Гц цель — 90 исходных и 90 сгенерированных кадров в секунду. "
                "«FPS вывода» в оверлее складывает обе группы кадров, принятых Vulkan."), this);
            help->setWordWrap(true);
            layout->addWidget(help);
            state = new QLabel(this);
            state->setWordWrap(true);
            layout->addWidget(state);
            skips = new QLabel(this);
            skips->setWordWrap(true);
            layout->addWidget(skips);
            layout->addStretch();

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
                        session->set_crosshair_radius(DWORD(qCeil(qBound(24., halfExtent + 5, 128.))));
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
            modeBox->setEnabled(bool(session));
            const auto selected = session ? session->selected_mode() : mode::off;
            modeBox->setCurrentIndex(modeBox->findData(int(selected)));
            state->setText(session ? description(*session) :
                QStringLiteral("Доступно после запуска игры с совместимым Vulkan-выводом."));
            const auto counts = session ? session->totals() : control::counters{};
            skips->setVisible(bool(session));
            skips->setText(QStringLiteral("Пропуски с запуска — нет буфера %1, занята очередь %2.")
                .arg(counts.no_image).arg(counts.busy));
        }

        std::function<DWORD()> player_pid;
        QComboBox *modeBox;
        QLabel *state;
        QLabel *skips;
        QTimer update;
    };
}
