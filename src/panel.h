#pragma once

#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QVBoxLayout>

#include "crosshair.h"
#include "density.h"

class ResolutionPanel final : public QWidget {
public:
    ResolutionPanel(QWidget *page, QLineEdit *w, QLineEdit *h, QWidget *dpi)
        : QWidget(page), widthField(w), heightField(h), anchor(dpi) {
        setObjectName("XanResolutionPanel");
        setStyleSheet(R"(
            QLabel {color:#f3f3f5; background:transparent; font-size:14px;}
            QPushButton, QLineEdit {
                color:#f4f4f6; background:rgba(44,44,49,215);
                border:1px solid #49494e; border-radius:6px;
                font-size:14px; padding:0 8px;
            }
            QPushButton:hover {background:#38383f; border-color:#88888f;}
            QPushButton:pressed {background:#242429;}
            QPushButton:checked {color:#bcf6e7; background:#233d39; border-color:#67bca8;}
            QPushButton:disabled {color:#8e8e96; border-color:#39393f; background:#232328;}
            QLineEdit { background:rgba(13,13,17,180); selection-background-color:#366859; }
            QLineEdit:focus, QPushButton:focus {border:1px solid #80d3be;}
        )");
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(9);
        layout->setSizeConstraint(QLayout::SetNoConstraint);
        layout->addWidget(new QLabel(QStringLiteral("РАЗРЕШЕНИЕ"), this));

        auto *sizes = new QHBoxLayout;
        sizes->setSpacing(sizeButtonSpacing);
        for (const QSize size : {QSize(1280,1024),
                                QSize(1920,1080), QSize(1024,768)}) {
            auto *button = makeButton(label(size), "Size" + QString::number(size.width()) + "x" + QString::number(size.height()));
            button->setCheckable(true);
            sizes->addWidget(button);
            connect(button, &QPushButton::clicked, this, [this, size] { fillSize(size); });
            choices.append({button, size});
        }
        sizes->addStretch();
        layout->addLayout(sizes);
        layout->addSpacing(5);

        layout->addWidget(new AndroidDensityRow(this));
        hideNativeDensity();
        layout->addStretch();

        w->setReadOnly(true);
        h->setReadOnly(true);
        auto refresh = [this] {
            const auto size = currentSize();
            for (const auto &choice : choices)
                choice.first->setChecked(size == choice.second);
        };
        connect(w, &QLineEdit::textChanged, this, refresh);
        connect(h, &QLineEdit::textChanged, this, refresh);
        refresh();
        page->installEventFilter(this);
        positionPanel();
        show();
    }

private:
    static constexpr int sizeButtonWidth = 104;
    static constexpr int sizeButtonSpacing = 8;

    static QString label(QSize size) {
        return QStringLiteral("%1 × %2").arg(size.width()).arg(size.height());
    }

    QPushButton *makeButton(const QString &text, const QString &id) {
        auto *button = new QPushButton(text, this);
        button->setObjectName(id);
        button->setAutoDefault(false);
        button->setFixedSize(sizeButtonWidth, 34);
        button->setCursor(Qt::PointingHandCursor);
        return button;
    }

    static bool inRange(QSize size) {
        return size.width() >= 320 && size.height() >= 320 &&
               size.width() <= 7680 && size.height() <= 7680;
    }

    QSize currentSize() const {
        if (!widthField || !heightField || !widthField->hasAcceptableInput() ||
            !heightField->hasAcceptableInput()) return {};
        const QSize size(widthField->text().toInt(), heightField->text().toInt());
        return inRange(size) ? size : QSize();
    }

    void fillSize(QSize size) {
        if (!widthField || !heightField || !inRange(size)) return;
        widthField->setText(QString::number(size.width()));
        heightField->setText(QString::number(size.height()));
        for (const auto &choice : choices)
            choice.first->setChecked(currentSize() == choice.second);
    }

    void hideNativeDensity() {
        for (auto *widget : parentWidget()->findChildren<QWidget *>()) {
            if (widget == this || isAncestorOf(widget)) continue;
            const auto *button = qobject_cast<QAbstractButton *>(widget);
            const auto *label = qobject_cast<QLabel *>(widget);
            static const QRegularExpression dpiText(QStringLiteral("^\\s*\\d+\\s*DPI\\s*$"),
                                                    QRegularExpression::CaseInsensitiveOption);
            if (widget->objectName().startsWith("ResolutionDpi", Qt::CaseInsensitive) ||
                (button && dpiText.match(button->text()).hasMatch()) ||
                (label && dpiText.match(label->text()).hasMatch())) {
                widget->hide();
                widget->installEventFilter(this);
            }
        }
    }

    void positionPanel() {
        if (!anchor) return;
        const auto origin = anchor->mapTo(parentWidget(), QPoint());
        const int right = parentWidget()->width() - 12;
        const int rowWidth = 3 * sizeButtonWidth + 2 * sizeButtonSpacing;
        const int left = qBound(0, origin.x(), qMax(0, right - rowWidth));
        const int top = qMax(0, origin.y());
        setGeometry(left, top, qMax(right - left, 0), qMax(parentWidget()->height() - top, 0));
        raise();
    }

    bool eventFilter(QObject *target, QEvent *event) override {
        if (target == parentWidget()) {
            if (event->type() == QEvent::Resize || event->type() == QEvent::Show)
                QTimer::singleShot(0, this, [this] { positionPanel(); });
        } else if (event->type() == QEvent::Show) {
            if (auto *widget = qobject_cast<QWidget *>(target)) widget->hide();
        }
        return false;
    }

    QPointer<QLineEdit> widthField, heightField;
    QPointer<QWidget> anchor;
    QList<QPair<QPushButton *, QSize>> choices;
};

static void addPanel(QWidget *page, QLineEdit *width, QLineEdit *height, QWidget *dpi) {
    new ResolutionPanel(page, width, height, dpi);
}
