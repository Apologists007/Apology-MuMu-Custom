#pragma once

#include "blood_gothic_art.h"
#include <QAbstractButton>
#include <QColor>
#include <QEvent>
#include <QFont>
#include <QFrame>
#include <QPainter>
#include <QPainterPath>
#include <QProxyStyle>
#include <QSet>
#include <QSlider>
#include <QStyleOption>
#include <QVariantAnimation>
#include <QWidget>
#include <cmath>

struct ApologyPalette {
    QColor accent;
    QColor metal;
};

inline const QStringList apologyThemes{
    "Obsidian", "Dragon Blood", "Royal Gold", "Amethyst", QStringLiteral("Custom · Свои цвета")
};

inline ApologyPalette apologyPalette(int index, QColor primary, QColor secondary) {
    switch (index) {
    case 1: return {QColor("#cd7882"), QColor("#70404a")};
    case 2: return {QColor("#c6a979"), QColor("#746044")};
    case 3: return {QColor("#b69bd6"), QColor("#584269")};
    case 4: return {primary, secondary};
    default: return {QColor("#c9c7d1"), QColor("#64616f")};
    }
}

namespace gothic {

inline QColor mix(const QColor &base, const QColor &tint, double amount) {
    return QColor(qRound(base.red() + (tint.red() - base.red()) * amount),
                  qRound(base.green() + (tint.green() - base.green()) * amount),
                  qRound(base.blue() + (tint.blue() - base.blue()) * amount));
}

inline QColor ink(const QColor &accent) {
    return mix(QColor("#eee7f4"), accent, .48);
}

inline QColor surface(const ApologyPalette &colors, double tint = .10) {
    const double strength = qMin(1., 135. / qMax(1, colors.metal.value()));
    return mix(QColor("#100e16"), colors.metal, tint * strength);
}

inline QColor edge(const ApologyPalette &colors) {
    auto result = mix(QColor("#777080"), colors.metal, .64);
    result.setAlpha(colors.metal.alpha());
    return result;
}

inline QPalette qtPalette(QPalette palette, const ApologyPalette &colors) {
    palette.setColor(QPalette::Window, surface(colors, .14));
    palette.setColor(QPalette::Button, surface(colors, .25));
    palette.setColor(QPalette::Base, surface(colors));
    palette.setColor(QPalette::AlternateBase, surface(colors, .17));
    palette.setColor(QPalette::Highlight, surface(colors, .62));
    palette.setColor(QPalette::HighlightedText, QColor("#fffaff"));
    for (const auto role : {QPalette::WindowText, QPalette::ButtonText, QPalette::Text}) {
        palette.setColor(role, QColor("#eee9f2"));
        palette.setColor(QPalette::Disabled, role, QColor("#9d94a5"));
    }
    return palette;
}

inline QFont heading(int pixels) {
    QFont font("Georgia");
    font.setPixelSize(pixels);
    font.setLetterSpacing(QFont::AbsoluteSpacing, pixels >= 23 ? 1.4 : .45);
    return font;
}

inline QFrame *separator(QWidget *parent) {
    auto *line = new QFrame(parent);
    line->setProperty("apologySeparator", true);
    line->setFixedHeight(1);
    return line;
}

inline QPainterPath bevel(const QRectF &r, qreal cut) {
    QPainterPath path;
    if (r.isEmpty()) return path;
    cut = qMin(cut, qMin(r.width(), r.height()) / 2);
    path.moveTo(r.left() + cut, r.top());
    path.lineTo(r.right(), r.top());
    path.lineTo(r.right(), r.bottom() - cut);
    path.lineTo(r.right() - cut, r.bottom());
    path.lineTo(r.left(), r.bottom());
    path.lineTo(r.left(), r.top() + cut);
    path.closeSubpath();
    return path;
}

inline QPolygonF diamond(QPointF center, qreal x, qreal y) {
    return {center + QPointF(0, -y), center + QPointF(x, 0),
            center + QPointF(0, y), center - QPointF(x, 0)};
}

inline void frame(QPainter &p, const QRectF &r, const ApologyPalette &colors, qreal size = 15) {
    if (r.width() < 2 || r.height() < 2) return;
    if (drawWindowArt(p, r, colors.accent, qBound(26., size * 2., 55.))) return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(edge(colors), 1));
    p.setBrush(Qt::NoBrush);
    p.drawPath(bevel(r, 6));
    const QRectF inset = r.adjusted(4, 4, -4, -4);
    const qreal length = qMin(size, qMin(inset.width(), inset.height()) / 3);
    if (length >= 5) {
        p.setPen(QPen(ink(colors.accent), 1));
        p.setBrush(ink(colors.accent));
        for (QPointF corner : {inset.topLeft(), inset.topRight(), inset.bottomLeft(), inset.bottomRight()}) {
            const qreal x = corner.x() < r.center().x() ? 1 : -1;
            const qreal y = corner.y() < r.center().y() ? 1 : -1;
            const QPointF tip = corner + QPointF(x * 3, y * 3);
            const QPolygonF wing{corner + QPointF(0, y * length), corner + QPointF(0, y * 4),
                                 corner + QPointF(x * 4, 0), corner + QPointF(x * length, 0)};
            p.drawPolyline(wing);
            p.drawPolygon(diamond(tip + QPointF(x * 3, y * 3), 1.4, 1.4));
        }
    }
    p.restore();
}

inline void rule(QPainter &p, QPointF left, QPointF right, const ApologyPalette &colors) {
    if (right.x() - left.x() < 14) return;
    p.save();
    const QPointF middle = (left + right) / 2;
    const qreal width = qMin(192., right.x() - left.x());
    if (drawArt(p, Sprite::decorative_separator, QRectF(middle.x() - width / 2, middle.y() - 5, width, 10), colors.accent)) {
        p.restore();
        return;
    }
    p.setPen(QPen(edge(colors), 1));
    p.drawLine(left, middle - QPointF(6, 0));
    p.drawLine(middle + QPointF(6, 0), right);
    p.setPen(Qt::NoPen);
    p.setBrush(ink(colors.accent));
    p.drawPolygon(diamond(middle, 3, 2));
    p.restore();
}

enum class PlateFace { Button, Tab, Sidebar };

inline void plate(QPainter &p, QRectF rect, const ApologyPalette &colors,
                  bool selected, bool hover, bool focus, bool enabled = true, bool glow = true,
                  PlateFace face = PlateFace::Button, qreal sweep = 0) {
    const QRectF r = rect.adjusted(1.5, 1.5, -1.5, -1.5);
    if (r.isEmpty()) return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const QColor light = ink(colors.accent);
    const auto path = bevel(r, 7);
    if (enabled && hover && glow) {
        auto halo = light;
        halo.setAlpha(42);
        p.setPen(QPen(halo, 3));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    }
    Sprite art = selected ? Sprite::button_long_active : Sprite::button_long_normal;
    if (face == PlateFace::Tab) art = selected ? Sprite::tab_top_active : Sprite::tab_top_normal;
    else if (face == PlateFace::Sidebar) art = selected ? Sprite::sidebar_item_active : Sprite::sidebar_item_normal;
    else if (r.width() <= r.height() * 1.25) art = Sprite::button_square;
    const qreal oldOpacity = p.opacity();
    p.setOpacity(oldOpacity * (enabled ? 1 : .53));
    if (drawArt(p, art, r, colors.accent)) {
        p.setOpacity(oldOpacity);
        if (enabled && (focus || (hover && glow))) {
            QColor highlight = light;
            highlight.setAlpha(focus ? 110 : 68);
            p.setPen(QPen(highlight, 1));
            p.drawLine(r.topLeft() + QPointF(10, 2), r.topRight() + QPointF(-10, 2));
        }
        if (enabled && sweep > 0 && sweep < 1) {
            p.setClipPath(path);
            const qreal x = r.left() + r.width() * sweep;
            QColor shine = light;
            shine.setAlpha(qRound(42 * std::sin(3.14159265 * sweep)));
            QLinearGradient shimmer(x - 22, 0, x + 22, 0);
            shimmer.setColorAt(0, Qt::transparent);
            shimmer.setColorAt(.5, shine);
            shimmer.setColorAt(1, Qt::transparent);
            p.fillRect(r, shimmer);
        }
        p.restore();
        return;
    }
    p.setOpacity(oldOpacity);
    QLinearGradient fill(r.topLeft(), r.bottomLeft());
    fill.setColorAt(0, enabled ? surface(colors, selected ? .53 : hover ? .43 : .29) : surface(colors, .15));
    fill.setColorAt(1, surface(colors, selected ? .28 : .12));
    p.setBrush(fill);
    p.setPen(QPen(enabled && (hover || focus || selected) ? light : edge(colors), 1));
    p.drawPath(path);
    if (selected && enabled && r.width() > 19) {
        p.setPen(QPen(light, 1));
        p.drawLine(r.bottomLeft() + QPointF(6, -2), r.bottomRight() + QPointF(-9, -2));
    }
    p.restore();
}

// Qt keeps the control rectangles, labels, shortcuts and hit testing. This style paints their chrome.
class Style final : public QProxyStyle {
public:
    explicit Style(QStyle *base) : QProxyStyle(base) {}

    void setTheme(const ApologyPalette &palette, bool highlight, bool motion = false) {
        colors = palette;
        glow = highlight;
        animated = motion;
        if (!animated || !glow)
            for (auto *effect : hoverEffects) effect->stop();
    }

    void polish(QWidget *widget) override {
        QProxyStyle::polish(widget);
        if (qobject_cast<QAbstractButton *>(widget)) widget->installEventFilter(this);
    }

    void unpolish(QWidget *widget) override {
        widget->removeEventFilter(this);
        if (auto *animation = hoverAnimation(widget)) animation->stop();
        QProxyStyle::unpolish(widget);
    }

    QSize sizeFromContents(ContentsType element, const QStyleOption *option, const QSize &size,
                           const QWidget *widget = nullptr) const override {
        auto result = QProxyStyle::sizeFromContents(element, option, size, widget);
        if (element == CT_PushButton) result = result.expandedTo(size + QSize(24, 10));
        if (element == CT_TabBarTab) result = result.expandedTo(size + QSize(12, 10));
        return result;
    }

    int pixelMetric(PixelMetric metric, const QStyleOption *option = nullptr,
                    const QWidget *widget = nullptr) const override {
        if (metric == PM_IndicatorWidth && widget && widget->property("apologySwitch").toBool()) return 30;
        if (metric == PM_IndicatorWidth || metric == PM_IndicatorHeight ||
            metric == PM_ExclusiveIndicatorWidth || metric == PM_ExclusiveIndicatorHeight) return 16;
        if (metric == PM_ButtonShiftHorizontal || metric == PM_ButtonShiftVertical) return 0;
        return QProxyStyle::pixelMetric(metric, option, widget);
    }

    QIcon standardIcon(StandardPixmap id, const QStyleOption *option = nullptr,
                       const QWidget *widget = nullptr) const override {
        Sprite art;
        switch (id) {
        case SP_DialogCloseButton:
        case SP_DialogCancelButton:
        case SP_TitleBarCloseButton: art = Sprite::icon_close; break;
        case SP_DialogSaveButton: art = Sprite::icon_save; break;
        case SP_DialogOpenButton: art = Sprite::icon_folder; break;
        case SP_DialogDiscardButton:
        case SP_TrashIcon: art = Sprite::icon_delete; break;
        default: return QProxyStyle::standardIcon(id, option, widget);
        }
        const QIcon image = artIcon(art, colors.accent);
        return image.isNull() ? QProxyStyle::standardIcon(id, option, widget) : image;
    }

    void drawControl(ControlElement element, const QStyleOption *option, QPainter *p,
                     const QWidget *widget = nullptr) const override {
        const auto state = option->state;
        const bool enabled = state & State_Enabled;
        const bool hover = enabled && (state & State_MouseOver);
        const bool focus = enabled && (state & State_HasFocus);
        if (element == CE_PushButton || element == CE_PushButtonBevel) {
            if (const auto *button = qstyleoption_cast<const QStyleOptionButton *>(option)) {
                const bool selected = (state & (State_On | State_Sunken)) ||
                    (widget && widget->property("accent").toBool());
                const bool defaultButton = button->features & QStyleOptionButton::DefaultButton;
                plate(*p, button->rect, colors, selected, hover, focus || defaultButton, enabled, glow,
                      PlateFace::Button, hoverPhase(widget));
                if (element == CE_PushButtonBevel) return;
                auto label = *button;
                label.rect = subElementRect(SE_PushButtonContents, button, widget);
                if (selected && enabled) label.palette.setColor(QPalette::ButtonText, ink(colors.accent));
                QProxyStyle::drawControl(CE_PushButtonLabel, &label, p, widget);
                return;
            }
        }
        if (element == CE_TabBarTabShape) {
            plate(*p, option->rect, colors, state & State_Selected, hover, focus, enabled, glow, PlateFace::Tab);
            return;
        }
        if (element == CE_TabBarTabLabel && enabled && (state & State_Selected)) {
            if (const auto *tab = qstyleoption_cast<const QStyleOptionTab *>(option)) {
                auto label = *tab;
                label.palette.setColor(QPalette::WindowText, ink(colors.accent));
                QProxyStyle::drawControl(element, &label, p, widget);
                return;
            }
        }
        QProxyStyle::drawControl(element, option, p, widget);
    }

    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *p,
                       const QWidget *widget = nullptr) const override {
        const auto state = option->state;
        const bool enabled = state & State_Enabled;
        const bool hover = enabled && (state & State_MouseOver);
        const bool focus = enabled && (state & State_HasFocus);
        if (element == PE_PanelButtonTool) {
            plate(*p, option->rect, colors, state & (State_On | State_Sunken), hover, focus, enabled, glow,
                  PlateFace::Button, hoverPhase(widget));
            return;
        }
        if (element == PE_IndicatorCheckBox || element == PE_IndicatorRadioButton ||
            element == PE_IndicatorItemViewItemCheck) {
            const bool on = state & (State_On | State_NoChange);
            const bool mixed = state & State_NoChange;
            const bool toggle = element == PE_IndicatorCheckBox && widget && widget->property("apologySwitch").toBool();
            const QRectF box(option->rect);
            const QPointF center = box.center();
            const QColor light = enabled ? ink(colors.accent) : colors.metal;
            p->save();
            p->setRenderHint(QPainter::Antialiasing);
            const auto sprite = toggle ? (on ? Sprite::toggle_on : Sprite::toggle_off) :
                                         (on && !mixed ? Sprite::checkbox_checked : Sprite::checkbox_unchecked);
            const qreal opacity = p->opacity();
            p->setOpacity(opacity * (enabled ? 1 : .55));
            if (toggle && option->direction == Qt::RightToLeft) {
                p->translate(2 * center.x(), 0);
                p->scale(-1, 1);
            }
            if (drawArt(*p, sprite, box, colors.accent)) {
                if (mixed) {
                    p->setPen(QPen(light, 1));
                    p->drawLine(center - QPointF(3,0), center + QPointF(3,0));
                }
                p->restore();
                return;
            }
            p->setOpacity(opacity);
            p->setPen(QPen(on || hover || focus ? light : edge(colors), 1));
            p->setBrush(surface(colors, on ? .42 : .06));
            if (toggle) {
                const QRectF track(box.left() + 1, center.y() - 6, box.width() - 2, 12);
                p->drawPath(bevel(track, 4));
                const bool right = on != (option->direction == Qt::RightToLeft);
                const QPointF thumb(right ? track.right() - 7 : track.left() + 7, center.y());
                p->setBrush(on ? light : colors.metal);
                p->drawPolygon(diamond(thumb, 3.5, 3.5));
            } else {
                const qreal radius = qMin(7., qMin(box.width(), box.height()) / 2 - 1);
                p->drawPolygon(diamond(center, radius, radius));
                if (on) {
                    p->setPen(Qt::NoPen);
                    p->setBrush(light);
                    p->drawPolygon(diamond(center, 3.5, mixed ? 1.4 : 3.5));
                }
            }
            p->restore();
            return;
        }
        if (element == PE_FrameFocusRect) {
            p->save();
            p->setPen(QPen(ink(colors.accent), 1, Qt::DotLine));
            p->setBrush(Qt::NoBrush);
            p->drawRect(option->rect.adjusted(0, 0, -1, -1));
            p->restore();
            return;
        }
        if (element == PE_IndicatorArrowDown || element == PE_IndicatorArrowUp ||
            element == PE_IndicatorArrowLeft || element == PE_IndicatorArrowRight ||
            element == PE_IndicatorSpinUp || element == PE_IndicatorSpinDown) {
            const bool up = element == PE_IndicatorArrowUp || element == PE_IndicatorSpinUp;
            const bool left = element == PE_IndicatorArrowLeft;
            const bool right = element == PE_IndicatorArrowRight;
            const auto art = up ? Sprite::icon_arrow_up : left ? Sprite::icon_arrow_left :
                right ? Sprite::icon_arrow_right : Sprite::icon_arrow_down;
            const auto center = QRectF(option->rect).center();
            if (drawArt(*p, art, QRectF(center - QPointF(7, 7), QSizeF(14, 14)), colors.accent)) return;
            p->save();
            p->setRenderHint(QPainter::Antialiasing);
            p->translate(QRectF(option->rect).center());
            p->rotate(up ? 180 : left ? 90 : right ? -90 : 0);
            p->setPen(QPen(enabled ? ink(colors.accent) : edge(colors), 1.4));
            p->drawPolyline(QPolygonF{{-3.5,-1.5},{0,2},{3.5,-1.5}});
            p->restore();
            return;
        }
        QProxyStyle::drawPrimitive(element, option, p, widget);
    }

    void drawComplexControl(ComplexControl control, const QStyleOptionComplex *option, QPainter *p,
                            const QWidget *widget = nullptr) const override {
        const auto *slider = qstyleoption_cast<const QStyleOptionSlider *>(option);
        if (control != CC_Slider || !slider || slider->orientation != Qt::Horizontal ||
            slider->tickPosition != QSlider::NoTicks) {
            QProxyStyle::drawComplexControl(control, option, p, widget);
            return;
        }
        const QRectF groove(subControlRect(CC_Slider, slider, SC_SliderGroove, widget));
        const QRectF handle(subControlRect(CC_Slider, slider, SC_SliderHandle, widget));
        const qreal y = handle.center().y();
        const qreal first = groove.left() + handle.width() / 2;
        const qreal last = groove.right() - handle.width() / 2;
        const QColor light = slider->state & State_Enabled ? ink(colors.accent) : colors.metal;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setPen(QPen(edge(colors), 1));
        p->setBrush(surface(colors));
        if (last > first && drawArt(*p, Sprite::slider_track, QRectF(first, y - 3, last - first, 6), colors.accent, false)) {
            p->save();
            const qreal fillStart = slider->upsideDown ? handle.center().x() : first;
            const qreal fillEnd = slider->upsideDown ? last : handle.center().x();
            p->setClipRect(QRectF(fillStart, y - 4, qMax(0.,fillEnd - fillStart), 8), Qt::IntersectClip);
            drawArt(*p, Sprite::slider_track, QRectF(first, y - 3, last - first, 6), colors.accent);
            p->restore();
            drawArt(*p, Sprite::slider_endcap, QRectF(first - 4, y - 4, 8, 8));
            drawArt(*p, Sprite::slider_endcap, QRectF(last - 4, y - 4, 8, 8));
            drawArt(*p, Sprite::slider_thumb, QRectF(handle.center().x() - 8, y - 8, 16, 16), colors.accent);
            p->restore();
            return;
        }
        if (last > first) {
            p->drawRect(QRectF(first, y - 1.5, last - first, 3));
            p->drawPolygon(diamond(QPointF(first, y), 2, 3.5));
            p->drawPolygon(diamond(QPointF(last, y), 2, 3.5));
            p->setPen(QPen(light, 1));
            p->drawLine(QPointF(slider->upsideDown ? last : first, y), handle.center());
        }
        p->setBrush(surface(colors, slider->state & (State_MouseOver | State_HasFocus) ? .60 : .30));
        p->setPen(QPen(light, slider->state & State_HasFocus ? 2 : 1));
        p->drawPolygon(diamond(handle.center(), qMin(6., handle.width() / 2), qMin(8., handle.height() / 2)));
        p->restore();
    }

private:
    static QVariantAnimation *hoverAnimation(const QWidget *widget) {
        return widget ? widget->findChild<QVariantAnimation *>(QStringLiteral("BloodGothicHover"), Qt::FindDirectChildrenOnly) : nullptr;
    }

    qreal hoverPhase(const QWidget *widget) const {
        const auto *animation = animated && glow ? hoverAnimation(widget) : nullptr;
        return animation && animation->state() == QAbstractAnimation::Running ? animation->currentValue().toReal() : 0;
    }

    bool eventFilter(QObject *object, QEvent *event) override {
        auto *widget = qobject_cast<QAbstractButton *>(object);
        if (!widget) return QProxyStyle::eventFilter(object, event);
        if (event->type() == QEvent::Enter && animated && glow && widget->isVisible() && widget->isEnabled()) {
            auto *animation = hoverAnimation(widget);
            if (!animation) {
                animation = new QVariantAnimation(widget);
                animation->setObjectName("BloodGothicHover");
                animation->setDuration(145);
                animation->setStartValue(0.);
                animation->setEndValue(1.);
                hoverEffects.insert(animation);
                connect(animation, &QObject::destroyed, this, [this, animation] { hoverEffects.remove(animation); });
                connect(animation, &QVariantAnimation::valueChanged, widget, [widget] {
                    if (widget->isVisible()) widget->update();
                });
            }
            animation->start();
        } else if (event->type() == QEvent::Hide || event->type() == QEvent::Leave || event->type() == QEvent::StyleChange) {
            if (auto *animation = hoverAnimation(widget)) animation->stop();
        }
        return QProxyStyle::eventFilter(object, event);
    }

    ApologyPalette colors = apologyPalette(0, {}, {});
    bool glow = true;
    bool animated = false;
    QSet<QVariantAnimation *> hoverEffects;
};

inline QString sheet(const ApologyPalette &c) {
    return QStringLiteral(R"(
        QWidget { color:#eee9f2; font-family:"Segoe UI"; }
        QWidget:disabled { color:#9d94a5; }
        QWidget#OriginalSettingsFrame, QWidget#KeymapOriginalPanel, QWidget#KeymapElementSettings,
        QWidget#XantaresOriginalMenu, QDialog {
            background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 %3,stop:1 %4);
        }
        QDialog { border:1px solid %2; }
        QDialog, QWidget#CrosshairGalleryTile, QWidget#QuickInputResponse {
            border-image:url(:/apology/blood-panel.png) 24 24 24 24 stretch stretch;
            border-width:4px;
        }
        QWidget#OriginalSettingsHeader { background:%4; border-bottom:1px solid %2; }
        QWidget#OriginalSettingsHeader QLabel, QLabel[apologyHeading=true] {
            color:%1; font-family:"Georgia";
        }
        QLabel[apologyHeading=true] { font-size:16px; }
        QLabel#QuickSettingsTitle { font-family:"Georgia"; font-size:19px; color:%1; }
        QLabel#ApologyAppearanceTitle { font-family:"Georgia"; font-size:25px; color:%1; }
        QLabel { background:transparent; }
        QLabel[feedback=true], QLabel#ProfileStatus, QLabel#CaptureStatus { color:%1; }
        QLineEdit, QComboBox, QAbstractSpinBox, QTextEdit, QPlainTextEdit {
            background:%4; border:1px solid %2; padding:3px 8px;
            selection-background-color:%5; selection-color:#fffaff;
        }
        QLineEdit:focus, QComboBox:focus, QAbstractSpinBox:focus, QTextEdit:focus, QPlainTextEdit:focus,
        QComboBox:hover { border-color:%1; }
        QLineEdit, QComboBox, QAbstractSpinBox, QKeySequenceEdit {
            border-width:4px 9px; padding:0 1px;
            border-image:url(:/apology/blood-input.png) 8 18 8 18 stretch stretch;
        }
        QAbstractSpinBox QLineEdit, QComboBox QLineEdit, QKeySequenceEdit QLineEdit {
            border:0; border-image:none; padding:0; background:transparent;
        }
        QKeySequenceEdit { background:%4; border:1px solid %2; padding:3px 8px; }
        QKeySequenceEdit:focus { border-color:%1; }
        QComboBox { border-image:url(:/apology/blood-dropdown.png) 8 54 8 18 stretch stretch; padding-right:22px; }
        QLineEdit:focus, QComboBox:focus, QAbstractSpinBox:focus {
            border-image:none; border-width:1px; border-color:%1; padding:3px 9px;
        }
        QComboBox:focus { padding-right:30px; }
        QAbstractSpinBox QLineEdit:focus, QComboBox QLineEdit:focus, QKeySequenceEdit QLineEdit:focus {
            border:0; padding:0;
        }
        QCheckBox { spacing:8px; }
        QMenu, QComboBox QAbstractItemView, QToolTip {
            color:#eee9f2; background:%3; border:1px solid %2;
        }
        QMenu { padding:4px; }
        QMenu::item { padding:5px 22px; }
        QMenu::item:selected, QAbstractItemView::item:selected { color:%1; background:%5; }
        QMenu::separator { height:1px; background:%2; margin:4px 8px; }
        QAbstractItemView {
            background:%4; alternate-background-color:%3; border:1px solid %2;
            selection-background-color:%5; selection-color:#fffaff;
        }
        QScrollBar:vertical { width:9px; background:%4; }
        QScrollBar:horizontal { height:9px; background:%4; }
        QScrollBar::handle { background:%6; }
        QScrollBar::handle:hover { background:%1; }
        QScrollBar::handle:vertical { min-height:24px; }
        QScrollBar::handle:vertical {
            border-width:6px 0;
            border-image:url(:/apology/blood-scrollbar.png) 16 0 16 0 stretch stretch;
        }
        QScrollBar::handle:horizontal { min-width:24px; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width:0; }
        QScrollBar::add-page, QScrollBar::sub-page { background:transparent; }
        QGroupBox, QTabWidget::pane { border:1px solid %2; }
        QGroupBox { margin-top:9px; padding-top:6px; }
        QGroupBox::title { subcontrol-origin:margin; left:10px; color:%1; }
        QProgressBar { background:%4; border:1px solid %2; color:#eee9f2; text-align:center; }
        QProgressBar::chunk { background:%5; }
        QFrame[apologySeparator=true] { background:%2; border:0; }
        QWidget#CrosshairGalleryTile { background:%3; border:1px solid %2; }
        QWidget#QuickInputResponse { background:%4; border:1px solid %2; }
        QScrollArea#QuickCaptureScroll, QWidget#QuickCaptureViewport,
        QWidget#QuickCapture, QWidget#QuickSensitivity { background:transparent; border:0; }
        QTabWidget#QuickSettingsTabs::pane { border:0; background:transparent; }
        QPushButton#SwapSize { background:transparent; border:0; color:%1; }
    )").arg(ink(c.accent).name(), edge(c).name(), surface(c, .17).name(), surface(c, .04).name(),
             surface(c, .62).name(), surface(c, .34).name());
}

} // namespace gothic
