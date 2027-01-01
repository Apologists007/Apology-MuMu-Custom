#pragma once

#include <QGridLayout>
#include <QDoubleSpinBox>
#include <QWheelEvent>
#include <QSlider>
#include <QStyleOptionSlider>
#include <QRegularExpression>
#include <QScrollArea>
#include <QTabBar>
#include <algorithm>
#include <cmath>

inline bool isStandoffTab(const QString &name) {
    static const QRegularExpression title(
        QStringLiteral(R"(^standoff\s*2(?:\s*[(\[].*[)\]])?$)"), QRegularExpression::CaseInsensitiveOption);
    return name.trimmed().compare("com.axlebolt.standoff2",Qt::CaseInsensitive)==0 ||
           title.match(name.trimmed()).hasMatch();
}

class SensitivitySlider final : public QSlider {
public:
    explicit SensitivitySlider(QWidget *parent) : QSlider(Qt::Horizontal,parent) {
        setMinimumHeight(28);
        setFocusPolicy(Qt::StrongFocus);
    }
protected:
    void mousePressEvent(QMouseEvent *event) override {
        if (event->button()==Qt::LeftButton) {
            QStyleOptionSlider option;
            initStyleOption(&option);
            const auto handle=style()->subControlRect(QStyle::CC_Slider,&option,QStyle::SC_SliderHandle,this);
            if (!handle.contains(event->pos())) {
                const auto groove=style()->subControlRect(QStyle::CC_Slider,&option,QStyle::SC_SliderGroove,this);
                setValue(QStyle::sliderValueFromPosition(minimum(),maximum(),
                    event->pos().x()-groove.x()-handle.width()/2,groove.width()-handle.width(),option.upsideDown));
            }
        }
        QSlider::mousePressEvent(event);
    }
    void wheelEvent(QWheelEvent *event) override {
        if (hasFocus()) QSlider::wheelEvent(event);
        else event->ignore();
    }
};

class SensitivityField final : public QDoubleSpinBox {
public:
    explicit SensitivityField(QWidget *parent) : QDoubleSpinBox(parent) {
        setLocale(QLocale::c());
        setFocusPolicy(Qt::StrongFocus);
    }
protected:
    void mousePressEvent(QMouseEvent *event) override {
        QDoubleSpinBox::mousePressEvent(event);
        if (event->button()==Qt::LeftButton) selectAll();
    }
    QValidator::State validate(QString &text,int &pos) const override {
        text.replace(',', '.');
        return QDoubleSpinBox::validate(text,pos);
    }
    double valueFromText(const QString &text) const override {
        return QDoubleSpinBox::valueFromText(QString(text).replace(',', '.'));
    }
    void wheelEvent(QWheelEvent *event) override {
        if (hasFocus()) QDoubleSpinBox::wheelEvent(event);
        else event->ignore();
    }
};

inline QComboBox *schemeSelector(QWidget *editor) {
    return editor ? editor->findChild<QComboBox *>("KeymapSchemeSelector") : nullptr;
}

inline QWidget *keymapEditor(QWidget *widget) {
    for (auto *parent = widget; parent; parent = parent->parentWidget()) {
        if (qstrcmp(parent->metaObject()->className(), "bs::ui::KeymapEditor") == 0)
            return parent;
    }
    for (auto *window : QApplication::topLevelWidgets()) {
        if (window->isVisible() &&
            qstrcmp(window->metaObject()->className(), "bs::ui::KeymapEditor") == 0 &&
            schemeSelector(window))
            return window;
    }
    return nullptr;
}

inline QString activeGameName() {
    for (auto *widget : QApplication::allWidgets()) {
        if (widget->objectName() != "XantaresTabs" || !widget->isVisible()) continue;
        if (auto *tabs = qobject_cast<QTabBar *>(widget))
            return tabs->tabText(tabs->currentIndex());
        if (auto *tabs = widget->findChild<QTabBar *>())
            return tabs->tabText(tabs->currentIndex());
    }
    return {};
}

struct SensitivityAxis {
    QPointer<QWidget> slider;
    QPointer<QLabel> reading;

    double value() const { return reading ? reading->text().toDouble() : 0; }
    bool apply(double value) const {
        return slider && QMetaObject::invokeMethod(slider, "valueChanged",
                                                   Qt::DirectConnection, Q_ARG(double, value)) &&
            qAbs(this->value() - value) < 0.0005;
    }
};

inline SensitivityAxis sensitivityAxis(QWidget *control) {
    SensitivityAxis axis;
    if (!control) return axis;
    for (auto *child : control->findChildren<QWidget *>()) {
        if (qstrcmp(child->metaObject()->className(), "bs::ui::Slider") == 0 &&
            child->metaObject()->indexOfSignal("valueChanged(double)") >= 0)
            axis.slider = child;
        if (auto *label = qobject_cast<QLabel *>(child)) {
            bool ok = false;
            label->text().toDouble(&ok);
            if (ok) axis.reading = label;
        }
    }
    return axis;
}

inline bool nativeAxesMatch(double x, double y) {
    const QSettings native(QStringLiteral(
        "HKEY_CURRENT_USER\\SOFTWARE\\XANTARES\\PenResponse\\com.axlebolt.standoff2"),
        QSettings::NativeFormat);
    bool xOk = false, yOk = false;
    const double storedX = native.value("RatioX").toDouble(&xOk);
    const double storedY = native.value("RatioY").toDouble(&yOk);
    return xOk && yOk && qAbs(storedX - x) < 0.0005 && qAbs(storedY - y) < 0.0005;
}

struct SensitivityPreset {
    const char *label;
    double x;
    double y;
    const char *use;
};

inline constexpr SensitivityPreset sensitivityPresets[] = {
    {"Стандартный", 1.0, 1.0, "Исходные значения"},
    {"Точный аим", 0.80, 0.80, "Мелкие поправки по обеим осям"},
    {"Трекинг", 0.95, 0.85, "Плавное сопровождение с более спокойной вертикалью"},
    {"Флик", 1.20, 1.05, "Быстрый перевод по горизонтали"},
};

inline QPointF sensitivityPresetAxes(QPointF baseline, int index) {
    if (index == 0) return baseline;
    const auto scaled = [](double base, double factor) {
        return std::clamp(std::round(base * factor * 1000) / 1000, 0.2, 2.0);
    };
    const auto &preset = sensitivityPresets[index];
    return {scaled(baseline.x(), preset.x), scaled(baseline.y(), preset.y)};
}

struct SensitivityValues {
    double sensitivity = 0;
    double x = 0;
    double y = 0;

    bool valid() const {
        return std::isfinite(sensitivity) && std::isfinite(x) && std::isfinite(y) &&
               sensitivity >= 0.01 && sensitivity <= 10 && x > 0 && x <= 4 && y > 0 && y <= 4;
    }

    bool matches(const SensitivityValues &other) const {
        return qAbs(sensitivity - other.sensitivity) < 0.0005 &&
               qAbs(x - other.x) < 0.0005 && qAbs(y - other.y) < 0.0005;
    }
};

inline SensitivityValues readNativeSensitivity() {
    QSettings native(QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\XANTARES\\PenResponse\\com.axlebolt.standoff2"),
                     QSettings::NativeFormat);
    native.sync();
    const auto read=[&native](const char *name) {
        return native.value(name).toString().trimmed().replace(',', '.').toDouble();
    };
    return {read("Sensitivity"),read("RatioX"),read("RatioY")};
}

inline bool saveNativeSensitivity(const SensitivityValues &values) {
    if (!values.valid()) return false;
    QSettings native(QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\XANTARES\\PenResponse\\com.axlebolt.standoff2"),
                     QSettings::NativeFormat);
    native.setValue("Sensitivity",QString::number(values.sensitivity,'f',3));
    native.setValue("RatioX",QString::number(values.x,'f',3));
    native.setValue("RatioY",QString::number(values.y,'f',3));
    native.sync();
    return native.status()==QSettings::NoError && readNativeSensitivity().matches(values);
}

inline bool sendNativeSensitivity(QWidget *nativeEditor, const SensitivityValues &values) {
    if (!nativeEditor || !values.valid()) return false;
    return QMetaObject::invokeMethod(nativeEditor, "cameraResponseChanged", Qt::DirectConnection,
        Q_ARG(QString, QStringLiteral("com.axlebolt.standoff2")), Q_ARG(double, values.sensitivity),
        Q_ARG(double, values.x), Q_ARG(double, values.y));
}

enum class SensitivityResult { Failed, Saved, Applied };

inline QWidget *cameraEditor(QWidget *main) {
    // Some hosts keep the editor as an independent tool window until first use.
    QWidget *candidate=nullptr;
    int count=0;
    for (auto *widget : QApplication::allWidgets()) {
        if (widget->metaObject()->indexOfMethod("cameraResponseChanged(QString,double,double,double)")<0 ||
            !widget->inherits("bs::ui::KeymapEditor")) continue;
        if (main->isAncestorOf(widget) || widget->parentWidget()==main) return widget;
        if (!widget->parentWidget()) {candidate=widget; ++count;}
    }
    return count==1 ? candidate : nullptr;
}

inline SensitivityResult updateSensitivity(QWidget *editor,const SensitivityValues &values,
        bool (*persist)(const SensitivityValues &)=saveNativeSensitivity) {
    if (!values.valid() || !persist(values)) return SensitivityResult::Failed;
    return sendNativeSensitivity(editor,values) ? SensitivityResult::Applied : SensitivityResult::Saved;
}

inline void addSensitivityPresets(QWidget *control) {
    auto *popup = control->parentWidget();
    while (popup && popup->objectName() != "KeymapElementSettings")
        popup = popup->parentWidget();
    if (!popup) return;
    const auto xAxis = sensitivityAxis(popup->findChild<QWidget *>("CameraResponse_RatioX"));
    const auto yAxis = sensitivityAxis(popup->findChild<QWidget *>("CameraResponse_RatioY"));
    if (!xAxis.slider || !yAxis.slider || xAxis.value() <= 0 || yAxis.value() <= 0) return;
    auto *editor = keymapEditor(control);
    const auto *scheme = schemeSelector(editor);
    const auto game = activeGameName();
    if (!scheme || !isStandoffTab(game)) return;
    auto *tiles = editor->findChild<QWidget *>("KeymapOriginalTiles");
    if (!tiles) return;
    auto *scroll = qobject_cast<QScrollArea *>(tiles->parentWidget()->parentWidget());
    if (!scroll) return;
    auto *side = scroll->parentWidget();
    auto *sideLayout = qobject_cast<QBoxLayout *>(side->layout());
    if (!sideLayout || sideLayout->indexOf(scroll) < 0) return;
    if (auto *old = side->findChild<QWidget *>("ApologySensitivityPresets"))
        delete old;

    QSettings settings(profileFile(), QSettings::IniFormat);
    const QString key = QStringLiteral("standoff2/standardAxes");
    if (!settings.contains(key)) {
        settings.setValue(key, QPointF(xAxis.value(), yAxis.value()));
        settings.sync();
        if (settings.status() != QSettings::NoError) return;
    }
    const auto baseline = settings.value(key).toPointF();
    if (!(baseline.x() > 0 && baseline.y() > 0)) return;

    auto *panel = new QWidget(side);
    panel->setObjectName("ApologySensitivityPresets");
    QObject::connect(control, &QObject::destroyed, panel, &QObject::deleteLater);
    auto *layout = new QGridLayout(panel);
    layout->setContentsMargins(0, 3, 0, 0);
    layout->setSpacing(5);
    auto *feedback = new QLabel(QStringLiteral("Чувствительность X / Y"), panel);
    feedback->setProperty("apologyHeading", true);
    feedback->setProperty("feedback", true);
    layout->addWidget(feedback, 0, 0, 1, 2);
    for (int i = 0; i < 4; ++i) {
        const auto &preset = sensitivityPresets[i];
        const auto axes = sensitivityPresetAxes(baseline, i);
        const double x = axes.x();
        const double y = axes.y();
        auto *button = new QPushButton(QString::fromUtf8(preset.label), panel);
        button->setToolTip(QStringLiteral("%1\nX %2  ·  Y %3")
            .arg(QString::fromUtf8(preset.use)).arg(x, 0, 'f', 3).arg(y, 0, 'f', 3));
        layout->addWidget(button, 1 + i / 2, i % 2);
        QObject::connect(button, &QPushButton::clicked, panel,
            [control = QPointer(control), xAxis, yAxis, x, y, feedback] {
                if (!control || !control->isVisible() || !xAxis.slider || !yAxis.slider) {
                    feedback->setText(QStringLiteral("Открой «Прицел и стрельба»."));
                    return;
                }
                const double previousX = xAxis.value();
                const double previousY = yAxis.value();
                if (xAxis.apply(x) && yAxis.apply(y) && nativeAxesMatch(x, y)) {
                    feedback->setText(QStringLiteral("X %1  ·  Y %2").arg(x, 0, 'f', 3).arg(y, 0, 'f', 3));
                } else {
                    const bool restoredX = xAxis.apply(previousX);
                    const bool restoredY = yAxis.apply(previousY);
                    feedback->setText(restoredX && restoredY && nativeAxesMatch(previousX, previousY)
                        ? QStringLiteral("Сохранить не удалось. X/Y восстановлены.")
                        : QStringLiteral("Проверь X/Y в штатных настройках."));
                }
            });
    }
    sideLayout->insertWidget(sideLayout->indexOf(scroll), panel);
}
