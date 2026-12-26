#pragma once

#include <QComboBox>
#include <QSignalBlocker>
#include <QSpinBox>
#include "input_response_native.h"

namespace input_response {

enum Mode { Default, Balanced, Fast, ShortSettle, Custom };

struct Options {
    Mode mode=Default;
    Timings custom{20,12};

    Timings timings() const {
        switch (mode) {
        case Balanced: return {20,14};
        case Fast: return {12,8};
        case ShortSettle: return {20,6};
        case Custom: return custom;
        case Default: return {};
        }
        return {};
    }
};

class Controller final : public QObject {
public:
    explicit Controller(const QString &file=profileFile()) : settings(file,QSettings::IniFormat) {
        const auto saved=settings.value("inputResponse/options").toMap();
        options.mode=Mode(qBound(0,saved.value("mode").toInt(),int(Custom)));
        const Timings custom{saved.value("frame").toInt(),saved.value("settle").toInt()};
        if (custom.valid()) options.custom=custom;
        const auto baseline=settings.value("inputResponse/originalSensitivity").toList();
        if (baseline.size()==3)
            original={baseline[0].toDouble(),baseline[1].toDouble(),baseline[2].toDouble()};
        snapshotSensitivity();
        retry.setSingleShot(true);
        connect(&retry,&QTimer::timeout,this,[this] {applyAfterLaunch();});
    }

    ~Controller() override {engine.restore();}

    const Options &current() const {return options;}
    SensitivityValues originalSensitivity() const {return original;}

    void snapshotSensitivity() {
        if (original.valid()) return;
        const auto baseline=readNativeSensitivity();
        if (!baseline.valid()) return;
        const QString key="inputResponse/originalSensitivity";
        settings.setValue(key,QVariantList{baseline.sensitivity,baseline.x,baseline.y});
        settings.sync();
        if (settings.status()==QSettings::NoError) original=baseline;
    }

    void gameContext(bool selected) {
        retry.stop();
        if (!selected) {
            active=false;
            engine.restore();
            return;
        }
        active=true;
        if (options.mode==Default) return;
        attempts=5;
        applyAfterLaunch();
    }

    bool choose(const Options &wanted) {
        if (wanted.mode!=Default && (!active || !wanted.timings().valid())) return false;
        retry.stop();
        if (wanted.mode==Default ? !engine.restore() : !engine.apply(wanted.timings())) return false;
        const QString key="inputResponse/options";
        const QVariant previous=settings.value(key);
        settings.setValue(key,QVariantMap{{"mode",int(wanted.mode)},{"frame",wanted.custom.frame},
                                          {"settle",wanted.custom.settle}});
        settings.sync();
        if (settings.status()!=QSettings::NoError) {
            if (previous.isValid()) settings.setValue(key,previous);
            else settings.remove(key);
            if (options.mode==Default) engine.restore();
            else if (active) engine.apply(options.timings());
            return false;
        }
        options=wanted;
        return true;
    }

    QString status() {
        if (!active || !engine.attach()) return QStringLiteral("Тайминги HD-Player недоступны.");
        const auto actual=engine.memory().read();
        if (!actual) return QStringLiteral("HD-Player не подтвердил тайминги.");
        const QString values=QStringLiteral("В движке %1 / %2 мс").arg(actual->frame).arg(actual->settle);
        if (options.mode!=Default && !(*actual==options.timings()))
            return values+QStringLiteral(" · отличаются от профиля");
        return values;
    }

private:
    void applyAfterLaunch() {
        if (!active || options.mode==Default) return;
        if (!engine.apply(options.timings()) && --attempts>0) retry.start(500);
    }

    QSettings settings;
    Engine engine;
    QTimer retry;
    Options options;
    SensitivityValues original;
    int attempts=0;
    bool active=false;
};

class Pane final : public QWidget {
public:
    Pane(QWidget *parent,Controller &response,std::function<bool()> restoreSensitivity)
        : QWidget(parent), response(response) {
        setObjectName("QuickInputResponse");
        auto *layout=new QVBoxLayout(this);
        layout->setContentsMargins(0,0,0,0);
        layout->setSpacing(6);
        auto *row=new QHBoxLayout;
        row->addWidget(new QLabel(QStringLiteral("Отклик"),this));
        mode=new QComboBox(this);
        mode->setObjectName("QuickResponsePreset");
        mode->addItems({"Default","Balanced","Fast","Short Settle","Custom"});
        mode->setItemData(Default,QStringLiteral("Автоматический отклик движка"),Qt::ToolTipRole);
        for (int index=Balanced;index<=ShortSettle;++index) {
            const auto recommendation=Options{Mode(index)}.timings();
            mode->setItemData(index,QStringLiteral("GameFrameMs %1 мс · PanStrokeSettleMs %2 мс")
                .arg(recommendation.frame).arg(recommendation.settle),Qt::ToolTipRole);
        }
        row->addWidget(mode,1);
        auto *restore=new QPushButton(QStringLiteral("Вернуть исходную сенсу"),this);
        restore->setObjectName("QuickRestoreOriginalSensitivity");
        restore->setToolTip(QStringLiteral("Восстановить сохранённые S, X и Y и включить Default."));
        restore->setEnabled(response.originalSensitivity().valid());
        row->addWidget(restore);
        layout->addLayout(row);

        timings=new QWidget(this);
        auto *timingRow=new QHBoxLayout(timings);
        timingRow->setContentsMargins(0,0,0,0);
        frame=addTiming(timingRow,"GameFrameMs",8,25);
        settle=addTiming(timingRow,"PanStrokeSettleMs",2,17);
        apply=new QPushButton(QStringLiteral("Применить"),this);
        apply->setObjectName("QuickApplyResponse");
        apply->setAutoDefault(false);
        timingRow->addWidget(apply);
        layout->addWidget(timings);
        status=new QLabel(this);
        status->setObjectName("QuickResponseStatus");
        status->setProperty("feedback",true);
        status->setWordWrap(true);
        layout->addWidget(status);
        syncControls();
        status->setText(response.status());

        connect(mode,&QComboBox::activated,this,[this](int index) {
            auto wanted=this->response.current();
            wanted.mode=Mode(index);
            commit(wanted);
        });
        connect(apply,&QPushButton::clicked,this,[this] {
            auto wanted=this->response.current();
            if (wanted.mode==Custom) wanted.custom={frame->value(),settle->value()};
            commit(wanted);
        });
        connect(restore,&QPushButton::clicked,this,[this,restoreSensitivity=std::move(restoreSensitivity)] {
            auto wanted=this->response.current();
            wanted.mode=Default;
            if (!commit(wanted)) return;
            if (!restoreSensitivity())
                status->setText(QStringLiteral("Default применён. Восстановление S/X/Y не подтверждено."));
            else status->setText(QStringLiteral("Восстановлены Default и исходные S/X/Y."));
        });
    }

private:
    QSpinBox *addTiming(QHBoxLayout *row,const QString &name,int minimum,int maximum) {
        row->addWidget(new QLabel(name,this));
        auto *field=new QSpinBox(this);
        field->setObjectName(QStringLiteral("Quick")+name);
        field->setRange(minimum,maximum);
        field->setSuffix(QStringLiteral(" мс"));
        field->setAlignment(Qt::AlignCenter);
        field->setKeyboardTracking(false);
        row->addWidget(field,1);
        return field;
    }

    void syncControls() {
        const auto &saved=response.current();
        const QSignalBlocker block(mode);
        mode->setCurrentIndex(saved.mode);
        const Timings displayed=saved.mode==Default ? saved.custom : saved.timings();
        frame->setValue(displayed.frame);
        settle->setValue(displayed.settle);
        timings->setVisible(saved.mode!=Default);
        frame->setEnabled(saved.mode==Custom);
        settle->setEnabled(saved.mode==Custom);
    }

    bool commit(const Options &wanted) {
        const bool success=response.choose(wanted);
        syncControls();
        status->setText(success ? response.status()
            : QStringLiteral("Изменение таймингов не подтверждено. ")+response.status());
        return success;
    }

    Controller &response;
    QComboBox *mode=nullptr;
    QWidget *timings=nullptr;
    QSpinBox *frame=nullptr;
    QSpinBox *settle=nullptr;
    QPushButton *apply=nullptr;
    QLabel *status=nullptr;
};

} // namespace input_response
