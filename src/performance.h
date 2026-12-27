#pragma once

#include <QColorDialog>
#include <QFontMetrics>
#include <QGridLayout>
#include <QMutex>
#include <QWaitCondition>
#include "performance_metrics.h"
#include "performance_cpu_sensors.h"

namespace performance {

class Monitor final : public QThread {
public:
    Monitor(Options options,DWORD pid,QObject *receiver,std::function<void(Sample)> deliver)
        : options(std::move(options)), pid(pid), receiver(receiver), deliver(std::move(deliver)) {}

    void stop() {
        const QMutexLocker lock(&mutex);
        stopped=true;
        wake.wakeAll();
    }

protected:
    void run() override {
        EngineFrames frames(pid);
        WindowsCounters counters(options);
        CpuSensors cpuSensors(options);
        const bool useFrames=options.has(Fps)||options.has(FrameTime);
        for (;;) {
            {
                const QMutexLocker lock(&mutex);
                if (stopped) break;
            }
            Sample result;
            if (useFrames) frames.sample(result,options);
            else if (!pid) frames.locate();
            counters.sample(result,options,frames.gamePid());
            cpuSensors.sample(result);
            const QMutexLocker lock(&mutex);
            if (stopped) break;
            QMetaObject::invokeMethod(receiver,[deliver=deliver,result=std::move(result)]() mutable {
                deliver(std::move(result));
            },Qt::QueuedConnection);
            wake.wait(&mutex,options.interval);
        }
    }

private:
    Options options;
    DWORD pid;
    QObject *receiver;
    std::function<void(Sample)> deliver;
    QMutex mutex;
    QWaitCondition wake;
    bool stopped=false;
};

using HudRows=QList<QPair<QString,QString>>;

class Hud final : public QWidget {
public:
    explicit Hud(QWidget *owner,const Options &options)
        : QWidget(owner,Qt::Tool|Qt::FramelessWindowHint|Qt::WindowTransparentForInput|Qt::WindowDoesNotAcceptFocus),
          textColor(options.color), opacity(options.opacity) {
        setObjectName("ApologyPerformanceHud");
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
        QFont type("Segoe UI");
        type.setPixelSize(options.size);
        setFont(type);
        const QSettings settings(profileFile(),QSettings::IniFormat);
        theme=apologyPalette(qBound(0,settings.value("appearance/theme",0).toInt(),4),
            settings.value("appearance/primary",QColor("#b9c2d3")).value<QColor>(),
            settings.value("appearance/secondary",QColor("#545467")).value<QColor>());
        animate=options.rgb && settings.value("appearance/rgb",false).toBool();
        const int speed=qBound(1,settings.value("appearance/speed",32).toInt(),100);
        phasePerMs=(.002+speed*.00021)/42.;
        animation.setInterval(84);
        connect(&animation,&QTimer::timeout,this,[this] {
            if (isVisible()) update();
        });
    }

    void apply(const HudRows &next) {
        if (rows==next) return;
        rows=next;
        const auto metrics=fontMetrics();
        int keys=0,values=0;
        for (const auto &[key,value] : rows) {
            keys=qMax(keys,metrics.horizontalAdvance(key));
            values=qMax(values,metrics.horizontalAdvance(value));
        }
        resize(keys+values+38,(metrics.height()+3)*int(rows.size())+15);
        update();
    }

protected:
    void showEvent(QShowEvent *event) override {
        QWidget::showEvent(event);
        if (animate) {phase.start();animation.start();}
    }
    void hideEvent(QHideEvent *event) override {
        animation.stop();
        QWidget::hideEvent(event);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor accent=animate && phase.isValid()
            ? QColor::fromHslF(float(std::fmod(phase.elapsed()*phasePerMs,1.)),.43f,.71f)
            : theme.accent;
        const auto bounds=QRectF(rect()).adjusted(.5,.5,-.5,-.5);
        if (opacity>0) {
            QColor border=accent;
            border.setAlpha(qRound(opacity*1.65));
            painter.setPen(QPen(border,1));
            auto fill = gothic::surface(theme);
            fill.setAlpha(qRound(opacity*2.55));
            painter.setBrush(fill);
            painter.drawPath(gothic::bevel(bounds,6));
            painter.setOpacity(opacity / 100.);
            gothic::drawArt(painter, gothic::Sprite::hud_plate, bounds, accent);
            painter.setOpacity(1.);
        }
        const auto metrics=fontMetrics();
        int y=7+metrics.ascent();
        for (const auto &[key,value] : rows) {
            painter.setPen(gothic::ink(accent));
            painter.drawText(11,y,key);
            painter.setPen(textColor);
            painter.drawText(width()-11-metrics.horizontalAdvance(value),y,value);
            y+=metrics.height()+3;
        }
    }

private:
    HudRows rows;
    ApologyPalette theme;
    QColor textColor;
    int opacity;
    bool animate=false;
    double phasePerMs=0;
    QElapsedTimer phase;
    QTimer animation;
};

class Controller final : public QObject {
public:
    Controller() : options(Options::read()) {}

    ~Controller() override {
        if (monitor) {
            monitor->stop();
            monitor->wait();
            delete monitor;
        }
        delete hud;
    }

    const QKeySequence &shortcut() const { return options.shortcut; }

    void setContext(QWidget *owner,bool gameVisible) {
        window=owner;
        active=gameVisible;
        if (!active || !options.enabled || !options.mask) stop();
        else start();
    }

    void position() {
        if (!hud || !window) return;
        const auto area=window->contentsRect();
        const bool right=(options.corner & 1)!=0;
        const bool bottom=(options.corner & 2)!=0;
        const QPoint point(right?qMax(12,area.width()-hud->width()-12):12,
                           bottom?qMax(44,area.height()-hud->height()-14):44);
        hud->move(window->mapToGlobal(area.topLeft()+point));
    }

    void toggle() {
        auto changed=options;
        changed.enabled=!changed.enabled;
        if (changed.save()) options=changed;
        setContext(window,active);
    }

    QWidget *createPane(QWidget *parent,const std::function<void(bool)> &capture,
                        const std::function<QString(const QKeySequence &)> &validate,
                        const std::function<void()> &bindChanged,
                        const std::function<QString()> &hideStock) {
        auto *pane=new QWidget(parent);
        pane->setObjectName("QuickPerformance");
        auto *column=new QVBoxLayout(pane);
        column->setContentsMargins(12,10,12,8);

        auto *scroll=new QScrollArea(pane);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setStyleSheet(QStringLiteral("QScrollArea, QWidget#PerformanceFields {background:transparent;border:0;}"));
        auto *fields=new QWidget(scroll);
        fields->setObjectName("PerformanceFields");
        auto *form=new QGridLayout(fields);
        form->setContentsMargins(0,0,8,0);
        form->setVerticalSpacing(5);
        auto *enabled=new QCheckBox(QStringLiteral("Показывать оверлей в игре"),fields);
        enabled->setObjectName("PerformanceEnabled");
        enabled->setProperty("apologySwitch", true);
        enabled->setChecked(options.enabled);
        form->addWidget(enabled,0,0,1,2);

        auto *bind=new PhraseBindButton(options.shortcut.toString(QKeySequence::PortableText),true,capture,fields,false);
        bind->setObjectName("PerformanceBind");
        bind->setToolTip(QStringLiteral("Нажми на поле и затем на клавишу. Backspace очищает бинд."));
        form->addWidget(new QLabel(QStringLiteral("Бинд оверлея"),fields),0,2);
        form->addWidget(bind,0,3);

        auto *corner=new QComboBox(fields);
        corner->addItems({QStringLiteral("Слева сверху"),QStringLiteral("Справа сверху"),
                          QStringLiteral("Слева снизу"),QStringLiteral("Справа снизу")});
        corner->setCurrentIndex(options.corner);
        form->addWidget(new QLabel(QStringLiteral("Расположение"),fields),1,0);
        form->addWidget(corner,1,1);
        auto *interval=new QSpinBox(fields);
        interval->setRange(500,5000);
        interval->setSingleStep(250);
        interval->setSuffix(QStringLiteral(" мс"));
        interval->setValue(options.interval);
        form->addWidget(new QLabel(QStringLiteral("Обновление"),fields),1,2);
        form->addWidget(interval,1,3);

        auto *size=new QSpinBox(fields);
        size->setRange(9,28);
        size->setValue(options.size);
        form->addWidget(new QLabel(QStringLiteral("Размер текста"),fields),2,0);
        form->addWidget(size,2,1);
        auto *alpha=new QSpinBox(fields);
        alpha->setRange(0,100);
        alpha->setSuffix("%");
        alpha->setValue(options.opacity);
        form->addWidget(new QLabel(QStringLiteral("Непрозрачность фона"),fields),2,2);
        form->addWidget(alpha,2,3);

        auto *color=new QPushButton(QStringLiteral("Цвет текста"),fields);
        color->setAutoDefault(false);
        auto *stock=new QPushButton(QStringLiteral("Отключить штатный FPS"),fields);
        stock->setAutoDefault(false);
        form->addWidget(color,3,0,1,2);
        form->addWidget(stock,3,2,1,2);
        auto selectedColor=std::make_shared<QColor>(options.color);
        connect(color,&QPushButton::clicked,fields,[fields,selectedColor,color] {
            const QColor picked=QColorDialog::getColor(*selectedColor,fields,QStringLiteral("Цвет текста"),
                                                       QColorDialog::DontUseNativeDialog);
            if (!picked.isValid()) return;
            *selectedColor=picked;
            color->setText(QStringLiteral("Цвет текста · %1").arg(picked.name()));
        });
        auto *rgb=new QCheckBox(QStringLiteral("RGB-акценты из темы Apology"),fields);
        rgb->setChecked(options.rgb);
        form->addWidget(rgb,4,0,1,4);
        std::array<QCheckBox *,Count> flags{};
        int entry=0;
        for (int i=0;i<Count;++i) {
            if (i==ReservedMetric) continue;
            auto *flag=new QCheckBox(QString::fromUtf8(settingsLabels[i]),fields);
            flag->setObjectName(QStringLiteral("PerformanceMetric%1").arg(i));
            flag->setChecked(options.has(Metric(i)));
            if (i==CpuTemp || i==CpuWatts || i==CpuClock || i==CpuHotCore || i==CpuThrottle)
                flag->setToolTip(lastCpuStatus.isEmpty()?sensorReason():lastCpuStatus);
            else if (i==GpuTemp || i==GpuClock || i==GpuWatts || i==GpuThrottle)
                flag->setToolTip(QStringLiteral("Требуется поддерживаемый датчик NVML на активной видеокарте NVIDIA."));
            else if (i==Fps || i==FrameTime)
                flag->setToolTip(QStringLiteral("Нужен счётчик кадров поддерживаемой версии игрового рендерера."));
            flags[i]=flag;
            form->addWidget(flag,5+entry/2,2*(entry%2),1,2);
            ++entry;
        }
        auto *availability=new QLabel(lastCpuStatus.isEmpty()?sensorReason():lastCpuStatus,fields);
        availability->setWordWrap(true);
        form->addWidget(availability,5+(entry+1)/2,0,1,4);
        form->setColumnStretch(1,1);
        form->setColumnStretch(3,1);
        scroll->setWidget(fields);
        scroll->viewport()->setAutoFillBackground(false);
        column->addWidget(scroll,1);

        auto *footer=new QHBoxLayout;
        auto *save=new QPushButton(QStringLiteral("Сохранить"),pane);
        save->setObjectName("PerformanceSave");
        save->setAutoDefault(false);
        auto *status=new QLabel(pane);
        status->setWordWrap(true);
        status->setTextFormat(Qt::PlainText);
        footer->addWidget(save);
        footer->addWidget(status,1);
        column->addLayout(footer);
        connect(stock,&QPushButton::clicked,pane,[hideStock,status] {status->setText(hideStock());});
        connect(save,&QPushButton::clicked,pane,[=] {
            Options next;
            next.enabled=enabled->isChecked();
            next.rgb=rgb->isChecked();
            auto shortcutText=bind->value();
            shortcutText.replace("Win+","Meta+");
            next.shortcut=QKeySequence::fromString(shortcutText,QKeySequence::PortableText);
            if (!bind->value().isEmpty() && next.shortcut.isEmpty()) {
                status->setText(QStringLiteral("Клавиша не распознана."));
                return;
            }
            const auto problem=validate(next.shortcut);
            if (!problem.isEmpty()) {status->setText(problem); return;}
            next.corner=corner->currentIndex();
            next.interval=interval->value();
            next.size=size->value();
            next.opacity=alpha->value();
            next.color=*selectedColor;
            next.mask=0;
            for (int i=0;i<Count;++i) if (flags[i] && flags[i]->isChecked()) next.mask|=(1u<<i);
            if (!next.save()) {
                status->setText(QStringLiteral("Не удалось сохранить настройки."));
                return;
            }
            stop();
            options=next;
            bindChanged();
            setContext(window,active);
            status->setText(QStringLiteral("Настройки сохранены."));
        });
        return pane;
    }

private:
    static DWORD rendererWindow(QWidget *owner) {
        struct Match { DWORD owner=0,renderer=0; } match{GetCurrentProcessId(),0};
        const auto callback=[](HWND child,LPARAM data)->BOOL {
            auto &out=*reinterpret_cast<Match *>(data);
            wchar_t name[32]{};
            GetClassNameW(child,name,32);
            if (_wcsicmp(name,L"EtherealCanvas")) return TRUE;
            DWORD pid=0;
            GetWindowThreadProcessId(child,&pid);
            if (!pid || pid==out.owner) return TRUE;
            out.renderer=pid;
            return FALSE;
        };
        EnumChildWindows(reinterpret_cast<HWND>(owner->effectiveWinId()),callback,reinterpret_cast<LPARAM>(&match));
        return match.renderer;
    }

    void start() {
        if (monitor || !window || !active || !options.enabled || !options.mask) return;
        const auto runId=++generation;
        const bool background=options.mask & ~(1u<<RefreshRate);
        if (!background) {
            refresh({});
            return;
        }
        monitor=new Monitor(options,rendererWindow(window),this,[this,runId](Sample sample) {
            if (runId==generation && active && options.enabled) refresh(sample);
        });
        connect(monitor,&QThread::finished,this,[this,worker=monitor] {
            if (monitor==worker) monitor=nullptr;
            worker->deleteLater();
            start();
        });
        monitor->start(QThread::LowPriority);
    }

    void stop() {
        ++generation;
        if (monitor) monitor->stop();
        if (auto *old=hud.data()) {
            hud=nullptr;
            old->hide();
            delete old;
        }
    }

    void refresh(Sample sample) {
        if (!window) return;
        if (options.has(RefreshRate) && window->screen() && window->screen()->refreshRate()>0) {
            sample.values[RefreshRate]=number(window->screen()->refreshRate(),1)+QStringLiteral(" Гц");
        }
        if (!sample.cpuSensorStatus.isEmpty()) lastCpuStatus=sample.cpuSensorStatus;
        HudRows lines;
        for (int i=0;i<Count;++i) {
            if (!options.has(Metric(i)) || sample.values[i].isEmpty() || (i==Fps && sample.stockHudEnabled)) continue;
            auto value=sample.values[i];
            if (i==Fps && value.endsWith(" FPS")) value.chop(4);
            lines.append({QString::fromUtf8(labels[i]),value});
        }
        if (lines.isEmpty()) {
            if (hud) hud->hide();
            return;
        }
        if (!hud) hud=new Hud(window,options);
        hud->apply(lines);
        position();
        if (!hud->isVisible()) hud->show();
    }

    Options options;
    QPointer<QWidget> window;
    QPointer<Hud> hud;
    QString lastCpuStatus;
    Monitor *monitor=nullptr;
    quint64 generation=0;
    bool active=false;
};

} // namespace performance
