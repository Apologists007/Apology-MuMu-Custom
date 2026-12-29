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
        setObjectName("ApologyResolutionPanel");
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(9);
        layout->setSizeConstraint(QLayout::SetNoConstraint);
        auto *title = new QLabel(QStringLiteral("Разрешение"), this);
        title->setProperty("apologyHeading", true);
        layout->addWidget(title);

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
        int top = qMax(0, origin.y());
        for (const auto &field : {widthField, heightField})
            if (field) top = qMax(top, field->mapTo(parentWidget(), QPoint(0, field->height())).y());
        setGeometry(left, top, qMax(right - left, 0), qMin(sizeHint().height(), qMax(parentWidget()->height() - top, 0)));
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
