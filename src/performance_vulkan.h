#pragma once
#include <QAbstractItemView>
#include <QComboBox>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QWheelEvent>
#include <functional>
#include "../reshade-6.9.1-apology/source/vulkan/apology_motion_control.hpp"

namespace performance {

// Let the enclosing F6 scroll area handle the wheel without changing a setting.
template<class T> class VulkanField final : public T {
public:
    using T::T;
protected:
    void wheelEvent(QWheelEvent *event) override { event->ignore(); }
};

inline QWidget *vulkanControls(QWidget *parent,std::function<DWORD()> renderer) {
    auto *panel=new QWidget(parent);
    auto *grid=new QGridLayout(panel);
    grid->setContentsMargins(0,0,0,0);
    grid->setVerticalSpacing(4);
    grid->setColumnStretch(1,1);
    auto *mode=new VulkanField<QComboBox>(panel);
    mode->setObjectName("PerformanceGraphics");
    mode->addItems({QStringLiteral("Выкл."),QStringLiteral("Чёткое движение"),QStringLiteral("Стабильная картинка")});
    auto *motion=new VulkanField<QComboBox>(panel);
    motion->setObjectName("PerformanceMotionBlur");
    motion->addItems({QStringLiteral("Выкл."),QStringLiteral("Слабое"),QStringLiteral("Среднее"),QStringLiteral("Сильное")});
    auto *blend=new QPushButton(panel);
    blend->setAutoDefault(false);
    blend->setCheckable(true);
    blend->setObjectName("PerformanceBlend");
    auto *strength=new VulkanField<QSlider>(Qt::Horizontal,panel);
    strength->setObjectName("PerformanceBlendStrength");
    strength->setRange(1,90);
    auto *amount=new QLabel(panel);
    auto *status=new QLabel(panel);
    status->setWordWrap(true);
    status->setObjectName("PerformanceVulkanStatus");
    const auto field=[=](int row,const QString &name,QWidget *widget) {
        auto *label=new QLabel(name,panel);
        label->setBuddy(widget);
        grid->addWidget(label,row,0);
        grid->addWidget(widget,row,1);
    };
    field(0,QStringLiteral("Графика · Vulkan"),mode);
    field(1,QStringLiteral("Смешивание кадров"),blend);
    grid->addWidget(amount,2,0);
    amount->setBuddy(strength);
    grid->addWidget(strength,2,1);
    field(3,QStringLiteral("Motion Blur"),motion);
    grid->addWidget(status,4,0,1,2);

    const auto refresh=[=] {
        apology_motion::control session(renderer());
        const auto s=session.read();
        const bool ready=session.valid() && !session.failed();
        const QSignalBlocker b1(mode),b2(motion),b3(blend),b4(strength);
        mode->setEnabled(ready);
        motion->setEnabled(ready && !s.blend);
        blend->setEnabled(ready);
        strength->setEnabled(ready);
        if (!mode->view()->isVisible()) mode->setCurrentIndex(s.graphics);
        if (!motion->view()->isVisible()) motion->setCurrentIndex(s.blur);
        blend->setChecked(s.blend);
        blend->setText(s.blend ? QStringLiteral("Вкл.") : QStringLiteral("Выкл."));
        amount->setVisible(s.blend);
        strength->setVisible(s.blend);
        if (!strength->isSliderDown()) strength->setValue(s.strength);
        amount->setText(QStringLiteral("Сила · %1%").arg(s.strength));
        QString message;
        if (!ready)
            message=session.failed() ? QStringLiteral("Эффекты недоступны для этого вывода.") :
                                       QStringLiteral("Ожидание игры с Vulkan");
        else if (s.blend)
            message=s.graphics==apology_motion::stable ?
                QStringLiteral("Смесь активна. Временное сглаживание и Motion Blur на паузе.") :
                QStringLiteral("Смесь активна. Motion Blur на паузе.");
        status->setText(message);
        status->setVisible(!message.isEmpty());
    };
    const auto bind=[=](auto *widget,auto signal,auto setter) {
        QObject::connect(widget,signal,panel,[=](auto value) {
            apology_motion::control session(renderer());
            if (session.valid() && !session.failed()) (session.*setter)(value);
            refresh();
        });
    };
    bind(mode,&QComboBox::currentIndexChanged,&apology_motion::control::set_graphics);
    bind(motion,&QComboBox::currentIndexChanged,&apology_motion::control::set_level);
    bind(blend,&QPushButton::clicked,&apology_motion::control::set_blend);
    bind(strength,&QSlider::valueChanged,&apology_motion::control::set_strength);
    auto *timer=new QTimer(panel);
    QObject::connect(timer,&QTimer::timeout,panel,[=] {
        if (panel->isVisible() && !strength->isSliderDown()) refresh();
    });
    timer->start(750);
    refresh();
    return panel;
}
}
