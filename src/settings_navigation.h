#pragma once

#include <QBoxLayout>
#include <QPointer>
#include <QPushButton>
#include <QStackedWidget>

namespace apology_settings {

inline QBoxLayout *navigationLayout(QLayout *layout, QWidget *anchor) {
    if (!layout) return nullptr;
    for (int i=0; i<layout->count(); ++i) {
        auto *item=layout->itemAt(i);
        if (item->widget()==anchor) return qobject_cast<QBoxLayout *>(layout);
        if (auto *nested=navigationLayout(item->layout(),anchor)) return nested;
    }
    return nullptr;
}

struct Navigation {
    QWidget *frame;
    QAbstractButton *anchor;
    QStackedWidget *pages;
    QBoxLayout *layout;

    explicit Navigation(QWidget *shown)
        : frame(shown->objectName()=="OriginalSettingsFrame" ? shown :
                shown->findChild<QWidget *>("OriginalSettingsFrame")),
          anchor(frame ? frame->findChild<QAbstractButton *>("SettingsNav0") : nullptr),
          pages(nullptr), layout(nullptr) {
        if (!anchor || !anchor->parentWidget()) return;
        auto *engine=frame->findChild<QWidget *>("EngineSettingsPage");
        pages=engine ? qobject_cast<QStackedWidget *>(engine->parentWidget()) : nullptr;
        layout=navigationLayout(anchor->parentWidget()->layout(),anchor);
    }

    explicit operator bool() const { return pages && layout; }

    QPushButton *add(QWidget *page, const QString &label, const QString &id) const {
        auto *sidebar=anchor->parentWidget();
        auto *action=new QPushButton(label,sidebar);
        action->setObjectName(id);
        action->setCheckable(true);
        action->setAutoDefault(false);
        action->setFixedHeight(qMax(anchor->minimumHeight(),40));
        action->setSizePolicy(anchor->sizePolicy());

        int last=layout->indexOf(anchor);
        QList<QPointer<QAbstractButton>> nativeButtons;
        for (int i=0; i<layout->count(); ++i) {
            auto *button=qobject_cast<QAbstractButton *>(layout->itemAt(i)->widget());
            if (!button || !button->objectName().startsWith("SettingsNav")) continue;
            last=i;
            if (!button->property("apologySettingsExtension").toBool()) nativeButtons.append(button);
        }
        action->setProperty("apologySettingsExtension",true);
        page->setProperty("apologySettingsExtension",true);
        layout->insertWidget(last+1,action);
        pages->addWidget(page);
        QObject::connect(action,&QPushButton::clicked,page,[stack=pages,page,action] {
            stack->setCurrentWidget(page);
            action->setChecked(true);
        });
        QObject::connect(pages,&QStackedWidget::currentChanged,page,[stack=pages,page,action] {
            action->setChecked(stack->currentWidget()==page);
        });
        if (!pages->property("apologySettingsNavigation").toBool()) {
            pages->setProperty("apologySettingsNavigation",true);
            const QPointer<QWidget> footer=frame->findChild<QWidget *>("SettingsFooterStack");
            QObject::connect(pages,&QStackedWidget::currentChanged,pages,
                [stack=pages,footer,nativeButtons,active=false,restoreFooter=false](int) mutable {
                    const auto *current=stack->currentWidget();
                    const bool extension=current && current->property("apologySettingsExtension").toBool();
                    if (active==extension) return;
                    active=extension;
                    for (const auto &button : nativeButtons) if (button) {
                        button->setProperty("apologyExtensionPageActive",active);
                        button->update();
                    }
                    if (!footer) return;
                    if (active) {
                        restoreFooter=!footer->isHidden();
                        footer->hide();
                    } else if (restoreFooter) {
                        footer->show();
                    }
                });
        }
        return action;
    }
};

}
