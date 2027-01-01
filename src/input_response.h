#pragma once

#include <QComboBox>
#include <QSignalBlocker>
#include <QSpinBox>
#include "input_response_native.h"
#include "settings_help.h"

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

struct Profile {
    SensitivityValues axes;
    Options response;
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

    std::optional<Profile> profile(int index) const {
        auto data=settings.value(QStringLiteral("inputResponse/slot%1").arg(index)).toList();
        if (data.size()!=6) return {};
        bool ok=false;
        const int mode=data[3].toInt(&ok);
        if (!ok || mode<Default || mode>Custom) return {};
        Profile p{{data[0].toDouble(),data[1].toDouble(),data[2].toDouble()},
                  {Mode(mode),{data[4].toInt(),data[5].toInt()}}};
        if (!p.axes.valid() || !p.response.custom.valid()) return {};
        return p;
    }

    bool saveProfile(int index,const SensitivityValues &v) {
        if (!v.valid()) return false;
        settings.setValue(QStringLiteral("inputResponse/slot%1").arg(index),
            QVariantList{v.sensitivity,v.x,v.y,int(options.mode),options.custom.frame,options.custom.settle});
        settings.sync();
        return settings.status()==QSettings::NoError;
    }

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

    std::optional<Timings> actual() {
        return active && engine.attach() ? engine.memory().read() : std::nullopt;
    }

    QString status() {
        if (!active) return QStringLiteral("Для настройки отклика открой Standoff 2.");
        if (!engine.attach()) return engine.error();
        const auto actual=engine.memory().read();
        if (!actual) return QStringLiteral("HD-Player не подтвердил тайминги.");
        const QString values=QStringLiteral("В движке · интервал %1 мс · старт %2 мс").arg(actual->frame).arg(actual->settle);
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
    Pane(QWidget *parent,Controller &response,std::function<bool()> restoreSensitivity,
         std::function<SensitivityValues()> currentAxes={},
         std::function<bool(const SensitivityValues &)> setAxes={})
        : QWidget(parent), response(response) {
        setObjectName("QuickInputResponse");
        auto *layout=new QVBoxLayout(this);
        layout->setContentsMargins(9,8,9,7);
        layout->setSpacing(6);
        auto *row=new QHBoxLayout;
        row->addWidget(new QLabel(QStringLiteral("Отклик"),this));
        mode=new QComboBox(this);
        mode->setObjectName("QuickResponsePreset");
        mode->addItems({"Default","Balanced","Fast","Short Settle","Custom"});
        mode->setItemData(Custom,QStringLiteral("Свой интервал и старт · вступают в силу по кнопке «Применить»"),Qt::ToolTipRole);
        mode->setItemData(Default,QStringLiteral("Автоматический отклик движка"),Qt::ToolTipRole);
        for (int index=Balanced;index<=ShortSettle;++index) {
            const auto recommendation=Options{Mode(index)}.timings();
            mode->setItemData(index,QStringLiteral("GameFrameMs %1 мс · PanStrokeSettleMs %2 мс")
                .arg(recommendation.frame).arg(recommendation.settle),Qt::ToolTipRole);
        }
        row->addLayout(settings_help::beside(mode,"Отклик движка",
            "Default возвращает управление движку. Balanced и Fast меняют оба интервала, Short Settle сокращает старт при том же интервале, что Balanced. Для чистого теста выбери Custom и меняй одно число. Фактическая пара указана внизу."),1);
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
        auto *starts=new QHBoxLayout;
        starts->addWidget(new QLabel(QStringLiteral("Старт поворота"),this));
        for (int ms : {3,9,17}) {
            auto *button=new QPushButton(QStringLiteral("%1 мс").arg(ms),this);
            button->setObjectName(QStringLiteral("QuickStart%1").arg(ms));
            button->setAutoDefault(false);
            starts->addWidget(button,1);
            connect(button,&QPushButton::clicked,this,[this,ms] {
                auto actual=this->response.actual();
                if (!actual) {status->setText(this->response.status()); return;}
                commit({Custom,{actual->frame,ms}});
            });
        }
        starts->addWidget(settings_help::button(this,"Старт поворота",
            "Меняет только окно накопления в начале касания. 3 мс могут дать резкий старт, 17 мс — заметный первый скачок. Сравни с 9 мс серией коротких движений с остановкой при одинаковых S/X/Y. На длинном повороте скорость сохраняется."));
        layout->addLayout(starts);
        if (currentAxes && setAxes) {
            auto *profiles=new QHBoxLayout;
            auto *slot=new QComboBox(this);
            slot->setObjectName("QuickProfileSlot");
            slot->addItems({"A","B","C"});
            auto *save=new QPushButton(QStringLiteral("Запомнить"),this);
            auto *load=new QPushButton(QStringLiteral("Загрузить"),this);
            save->setObjectName("QuickProfileSave");
            load->setObjectName("QuickProfileLoad");
            profiles->addWidget(new QLabel(QStringLiteral("Сенса и отклик"),this));
            profiles->addWidget(slot,1);
            profiles->addWidget(save);
            profiles->addWidget(load);
            profiles->addWidget(settings_help::button(this,"Наборы A / B / C",
                "«Запомнить» заменяет набор в выбранном слоте. Сохраняются S, X, Y и отклик. DPI и игровая сенса остаются прежними. Сравни A и B на одном маршруте, меняя только старт."));
            layout->addLayout(profiles);
            connect(save,&QPushButton::clicked,this,[this,slot,currentAxes] {
                if (mode->currentIndex()==Custom &&
                    (this->response.current().mode!=Custom ||
                    !(this->response.current().custom==Timings{frame->value(),settle->value()}))) {
                    status->setText(QStringLiteral("Сначала примени свои тайминги."));
                    return;
                }
                const auto v=currentAxes();
                status->setText(this->response.saveProfile(slot->currentIndex(),v)
                    ? QStringLiteral("Набор %1 сохранён · S %2 · X %3 · Y %4 · %5")
                        .arg(slot->currentText()).arg(v.sensitivity).arg(v.x).arg(v.y).arg(mode->currentText())
                    : QStringLiteral("Не удалось сохранить набор."));
            });
            connect(load,&QPushButton::clicked,this,[this,slot,setAxes] {
                const auto saved=this->response.profile(slot->currentIndex());
                if (!saved) {status->setText(QStringLiteral("В этом слоте нет сохранённого набора.")); return;}
                const Options previous=this->response.current();
                if (!commit(saved->response)) return;
                if (!setAxes(saved->axes)) {
                    const bool rolledBack=commit(previous);
                    status->setText(rolledBack ? QStringLiteral("Ошибка S/X/Y. Отклик возвращён.")
                                               : QStringLiteral("Ошибка S/X/Y. Проверь отклик."));
                }
            });
        }
        status=new QLabel(this);
        status->setObjectName("QuickResponseStatus");
        status->setProperty("feedback",true);
        status->setWordWrap(true);
        layout->addWidget(status);
        syncControls();
        status->setText(response.status());

        connect(mode,&QComboBox::activated,this,[this](int index) {
            auto wanted=this->response.current();
            if (index==Custom) {
                syncControls(Custom);
                if (const auto current=this->response.actual()) {
                    frame->setValue(current->frame);
                    settle->setValue(current->settle);
                }
                status->setText(QStringLiteral("Задай интервал и старт, затем нажми «Применить»."));
                return;
            }
            wanted.mode=Mode(index);
            commit(wanted);
        });
        connect(apply,&QPushButton::clicked,this,[this] {
            auto wanted=this->response.current();
            if (mode->currentIndex()==Custom) wanted.mode=Custom;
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
        row->addWidget(new QLabel(name=="GameFrameMs" ? QStringLiteral("Интервал") : QStringLiteral("Старт"),this));
        auto *field=new QSpinBox(this);
        field->setObjectName(QStringLiteral("Quick")+name);
        field->setRange(minimum,maximum);
        field->setSuffix(QStringLiteral(" мс"));
        field->setAlignment(Qt::AlignCenter);
        field->setKeyboardTracking(false);
        row->addWidget(field,1);
        const bool interval=name=="GameFrameMs";
        row->addWidget(settings_help::button(this,name,interval ?
            "Интервал планировщика действий, 8–25 мс. Сравни 12 и 20 мс сериями нажатий с поворотом. Оставь старт и FPS прежними. Следи за пропусками и ритмом касаний. Частота мыши не меняется." :
            "Первые 2–17 мс некоторых касаний движок может суммировать движения. Уменьши только это число и проверь доводку после остановки. Следи за дрожанием и перелётом цели."));
        return field;
    }

    void syncControls(int selection=-1) {
        const auto &saved=response.current();
        const QSignalBlocker block(mode);
        if (selection<0) selection=saved.mode;
        mode->setCurrentIndex(selection);
        const Timings displayed=selection==Default || selection==Custom ? saved.custom : saved.timings();
        frame->setValue(displayed.frame);
        settle->setValue(displayed.settle);
        timings->setVisible(selection!=Default);
        frame->setEnabled(selection==Custom);
        settle->setEnabled(selection==Custom);
    }

    bool commit(const Options &wanted) {
        const bool success=response.choose(wanted);
        if (success || wanted.mode!=Custom || mode->currentIndex()!=Custom) syncControls();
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
