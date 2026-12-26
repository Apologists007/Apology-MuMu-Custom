#pragma once

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QSettings>
#include <QTimer>
#include <QWidget>
#include <array>
#include <functional>
#include <windows.h>

namespace reticle {
enum Mode { Original, Rainbow, Multiple };

struct Style {
    Mode mode=Original;
    std::array<QColor,5> colors{QColor("#ff5068"),QColor("#31dfff"),QColor("#ffce46"),
                                QColor("#70ff9e"),QColor("#ffffff")};
};

inline QJsonObject nativeConfig() {
    QSettings native(QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\XANTARES\\NativeCppPreferences"),
                     QSettings::NativeFormat);
    native.sync();
    return QJsonDocument::fromJson(native.value("crosshair/config").toByteArray()).object();
}

inline void draw(QPainter &p,const QJsonObject &config,const Style &style,int hue) {
    const double thickness=qBound(0.,config.value("Thickness").toDouble(),128.);
    const double length=qBound(0.,config.value("Length").toDouble(),256.);
    const double gap=qBound(-256.,config.value("Gap").toDouble(),256.);
    const double outline=config.value("OutlineEnabled").toBool()
        ? qBound(0.,config.value("OutlineThickness").toDouble(),32.) : 0.;
    const double half=thickness/2;
    const bool cross=config.value("ShowCross").toBool(true) && length>0;
    const bool dot=config.value("ShowCenterDot").toBool();
    if (!thickness || (!cross && !dot)) return;

    const std::array<QRectF,5> parts{
        QRectF(-gap-length,-half,length,thickness),QRectF(gap,-half,length,thickness),
        QRectF(-half,-gap-length,thickness,length),QRectF(-half,gap,thickness,length),
        QRectF(-half,-half,thickness,thickness)
    };
    const std::array<bool,5> visible{cross,cross,cross && !config.value("TShape").toBool(),cross,dot};
    QColor base(config.value("Color").toString());
    if (!base.isValid()) base=Qt::white;
    const double opacity=qBound(0.,config.value("Opacity").toDouble(1.),1.)*base.alphaF();
    if (style.mode==Rainbow) base=QColor::fromHsv(hue,240,255);
    p.setPen(Qt::NoPen);
    p.setRenderHint(QPainter::Antialiasing);
    // Assemble the silhouette first so overlapping arms share a single opacity.
    QPainterPath fill,border;
    fill.setFillRule(Qt::WindingFill);
    border.setFillRule(Qt::WindingFill);
    for (int i=0;i<5;++i) {
        if (!visible[i]) continue;
        fill.addRect(parts[i]);
        if (outline) border.addRect(parts[i].adjusted(-outline,-outline,outline,outline));
    }
    p.setOpacity(opacity);
    if (outline) p.fillPath(border.subtracted(fill),Qt::black);
    if (style.mode!=Multiple) {
        base.setAlpha(255);
        p.fillPath(fill,base);
    } else if (!cross) {
        QLinearGradient gradient(-half,0,half,0);
        for (int i=0;i<5;++i) gradient.setColorAt(i/4.,style.colors[i]);
        p.fillPath(fill,gradient);
    } else {
        // Resolve overlaps from the centre outward, including negative gaps.
        QPainterPath covered;
        covered.setFillRule(Qt::WindingFill);
        for (int i=4;i>=0;--i) {
            if (!visible[i]) continue;
            QPainterPath arm;
            arm.addRect(parts[i]);
            p.fillPath(arm.subtracted(covered),style.colors[i]);
            covered.addRect(parts[i]);
        }
    }
}

class Surface final : public QWidget {
public:
    explicit Surface(QWidget *owner)
        : QWidget(owner,Qt::Tool|Qt::FramelessWindowHint|Qt::WindowTransparentForInput|Qt::WindowDoesNotAcceptFocus) {
        setObjectName("ApologyCrosshairSurface");
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
        clock.start();
        animation.setInterval(33);
        connect(&animation,&QTimer::timeout,this,[this] {update();});
    }
    void replace(const QJsonObject &value,const Style &paint) {
        config=value;
        style=paint;
        const double extent=qAbs(config.value("Gap").toDouble())+config.value("Length").toDouble()
            +config.value("Thickness").toDouble()/2+config.value("OutlineThickness").toDouble();
        const int side=2*qBound(16,qCeil(qBound(0.,extent,608.))+2,610);
        setFixedSize(side,side);
        if (style.mode==Rainbow && isVisible()) animation.start();
        else animation.stop();
        update();
    }
    void showEvent(QShowEvent *) override {
        if (style.mode==Rainbow) animation.start();
    }
    void hideEvent(QHideEvent *) override {animation.stop();}
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(rect(),Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.translate(width()/2.,height()/2.);
        painter.scale(1./devicePixelRatioF(),1./devicePixelRatioF());
        draw(painter,config,style,int((clock.elapsed()/15)%360));
    }
private:
    QJsonObject config;
    Style style;
    QTimer animation;
    QElapsedTimer clock;
};

class Layer final : public QObject {
public:
    explicit Layer(const QString &file) : settings(file,QSettings::IniFormat) {
        settings.beginGroup("crosshairLayer");
        style.mode=Mode(qBound(0,settings.value("mode",0).toInt(),2));
        const auto colors=settings.value("palette").toStringList();
        for (int i=0;i<5 && i<colors.size();++i)
            if (QColor(colors[i]).isValid()) style.colors[i]=QColor(colors[i]);
        selected=QJsonDocument::fromJson(settings.value("selection").toByteArray()).object();
        if (style.mode==Original || (!selected.isEmpty() && nativeConfig().value("Enabled").toBool(true))) selected={};
        retry.setSingleShot(true);
        connect(&retry,&QTimer::timeout,this,[this] {position();});
    }
    ~Layer() override {delete surface.data();}
    std::function<bool()> nativeOff;
    const Style &appearance() const {return style;}
    QJsonObject current() const {return selected;}

    bool setStyle(const Style &value) {
        style=value;
        QStringList colors;
        for (const auto &color:style.colors) colors.append(color.name());
        settings.setValue("palette",colors);
        settings.setValue("mode",int(style.mode));
        return commit();
    }
    bool select(const QJsonObject &config) {
        selected=config.value("Enabled").toBool() ? config : QJsonObject{};
        if (selected.isEmpty()) settings.remove("selection");
        else settings.setValue("selection",QJsonDocument(selected).toJson(QJsonDocument::Compact));
        return commit();
    }
    void setContext(QWidget *owner,bool visible) {
        if (owner!=window) {
            delete surface.data();
            window=owner;
        }
        active=visible;
        position();
    }
    void position() {
        retry.stop();
        if (!active || !window || selected.isEmpty() || !window->isVisible() || window->isMinimized()) {
            if (surface) surface->hide();
            return;
        }
        const HWND parent=reinterpret_cast<HWND>(window->effectiveWinId());
        RECT area{};
        EnumChildWindows(parent,[](HWND child,LPARAM data)->BOOL {
            wchar_t name[32]{};
            GetClassNameW(child,name,32);
            if (_wcsicmp(name,L"EtherealCanvas") || !IsWindowVisible(child)) return TRUE;
            auto *bounds=reinterpret_cast<RECT *>(data);
            return !GetWindowRect(child,bounds) || IsRectEmpty(bounds);
        },reinterpret_cast<LPARAM>(&area));
        if (IsRectEmpty(&area) || (nativeOff && !nativeOff())) {
            if (surface) surface->hide();
            retry.start(200);
            return;
        }
        if (!surface) {
            surface=new Surface(window);
            surface->replace(selected,style);
        }
        POINT center{(area.left+area.right)/2,(area.top+area.bottom)/2};
        ScreenToClient(parent,&center);
        const QPoint relative=QPoint(center.x,center.y)/window->devicePixelRatioF();
        surface->move(window->mapToGlobal(relative)-QPoint(surface->width()/2,surface->height()/2));
        surface->show();
    }
private:
    bool commit() {
        settings.sync();
        if (surface) surface->replace(selected,style);
        position();
        return settings.status()==QSettings::NoError;
    }
    QSettings settings;
    QPointer<QWidget> window;
    QPointer<Surface> surface;
    QTimer retry;
    QJsonObject selected;
    Style style;
    bool active=false;
};
} // namespace reticle
