#pragma once

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QColorDialog>
#include "crosshair_layer.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QInputDialog>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QTimer>
#include <QSettings>
#include <QStandardPaths>
#include <QMessageBox>
#include <QMimeData>
#include <memory>
#include <functional>
#include <windows.h>

inline QString profileFile() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
        + "/XantaresSettingsLab/profiles.ini";
}

inline void styleSettingsRow(QWidget *row) {
    row->setStyleSheet(QStringLiteral(R"(
        QLabel {color:#e2e2e7; background:transparent; font-size:13px;}
        QPushButton, QToolButton, QLineEdit, QComboBox, QSpinBox {
            color:#f4f4f6; background:#25252b; border:1px solid #505057;
            border-radius:6px; font-size:13px; padding:0 8px; min-height:30px;
        }
        QPushButton:hover, QToolButton:hover, QToolButton:focus, QComboBox:hover, QLineEdit:focus, QSpinBox:focus {
            border-color:#86cbbb;
        }
        QPushButton:disabled, QComboBox:disabled {color:#88888e; border-color:#39393f;}
        QPushButton[accent="true"] {color:#cef6ea; background:#263c37; border-color:#609789;}
        QComboBox QAbstractItemView {
            background:#25252b; color:#f4f4f6; selection-background-color:#31524b;
        }
        QLabel[feedback="true"] {color:#b3e6d9;}
    )"));
}

class ClipboardSnapshot {
public:
    ClipboardSnapshot() : clipboard(QApplication::clipboard()),
                          before(GetClipboardSequenceNumber()) {
        observer=QObject::connect(clipboard,&QClipboard::dataChanged,clipboard,
                                  [this] {qtChanged=true;},Qt::DirectConnection);
        if (const auto *mime = clipboard->mimeData()) {
            data = std::make_unique<QMimeData>();
            for (const auto &format : mime->formats())
                data->setData(format, mime->data(format));
        }
    }

    bool changed() const { return qtChanged || before != GetClipboardSequenceNumber(); }

    ~ClipboardSnapshot() {
        QObject::disconnect(observer);
        if (!changed()) return;
        if (data && !data->formats().isEmpty())
            clipboard->setMimeData(data.release());
        else
            clipboard->clear();
    }

private:
    QClipboard *clipboard;
    DWORD before;
    QMetaObject::Connection observer;
    bool qtChanged=false;
    std::unique_ptr<QMimeData> data;
};

class CrosshairProfiles final : public QWidget {
public:
    CrosshairProfiles(QWidget *content, QAbstractButton *nativeExport,
                      QAbstractButton *nativeImport, QAbstractButton *nativeApply,
                      reticle::Layer &layer, std::function<int(const QJsonObject &)> rendererCheck={})
        : QWidget(content), exportButton(nativeExport), importButton(nativeImport),
          applyButton(nativeApply), settings(profileFile(), QSettings::IniFormat), layer(layer), rendererCheck(std::move(rendererCheck)) {
        setObjectName("XanCrosshairProfiles");
        styleSettingsRow(this);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(6);
        layout->setSizeConstraint(QLayout::SetNoConstraint);

        galleryPane = new QWidget(this);
        auto *galleryLayout = new QVBoxLayout(galleryPane);
        galleryLayout->setContentsMargins(0, 0, 0, 0);
        galleryLayout->setSpacing(8);
        auto *header = new QHBoxLayout;
        header->addWidget(new QLabel(QStringLiteral("ГАЛЕРЕЯ ПРИЦЕЛОВ"), galleryPane));
        header->addStretch();
        auto *add = new QPushButton(QStringLiteral("Добавить прицел"), galleryPane);
        add->setObjectName("AddCrosshairProfile");
        add->setProperty("accent", true);
        add->setAutoDefault(false);
        header->addWidget(add);
        galleryLayout->addLayout(header);
        auto *colors=new QHBoxLayout;
        auto *mode=new QComboBox(galleryPane);
        mode->setObjectName("CrosshairColorMode");
        mode->addItems({QStringLiteral("Цвет профиля"),QStringLiteral("RGB · анимация"),
                        QStringLiteral("Разноцветный")});
        mode->setCurrentIndex(layer.appearance().mode);
        colors->addWidget(mode);
        auto *palette=new QWidget(galleryPane);
        auto *swatches=new QHBoxLayout(palette);
        swatches->setContentsMargins(0,0,0,0);
        swatches->setSpacing(3);
        const QStringList labels{QStringLiteral("Левый луч"),QStringLiteral("Правый луч"),
                                 QStringLiteral("Верхний луч"),QStringLiteral("Нижний луч"),QStringLiteral("Точка")};
        for (int i=0;i<labels.size();++i) {
            auto *swatch=new QToolButton(palette);
            swatch->setObjectName("ReticleSwatch");
            swatch->setToolTip(labels[i]);
            swatch->setAccessibleName(labels[i]);
            swatch->setFixedSize(23,24);
            paintSwatch(swatch,layer.appearance().colors[i]);
            swatches->addWidget(swatch);
            connect(swatch,&QToolButton::clicked,this,[this,swatch,i] {
                auto value=this->layer.appearance();
                const auto color=QColorDialog::getColor(value.colors[i],this,swatch->toolTip(),
                                                        QColorDialog::DontUseNativeDialog);
                if (!color.isValid()) return;
                value.colors[i]=color;
                paintSwatch(swatch,color);
                changeStyle(value);
            });
        }
        colors->addWidget(palette);
        palette->setVisible(mode->currentIndex()==reticle::Multiple);
        connect(mode,&QComboBox::currentIndexChanged,this,[this,palette](int index) {
            palette->setVisible(index==reticle::Multiple);
            auto value=this->layer.appearance();
            value.mode=reticle::Mode(index);
            changeStyle(value);
        });
        colors->addStretch();
        auto *off=new QPushButton(QStringLiteral("Выкл."),galleryPane);
        off->setObjectName("DisableCrosshair");
        off->setToolTip(QStringLiteral("Выключить прицел"));
        colors->addWidget(off);
        connect(off,&QPushButton::clicked,this,[this] {selectConfig({});});
        galleryLayout->addLayout(colors);

        empty = new QLabel(QStringLiteral("Прицелов пока нет. Добавь первый прицел."), galleryPane);
        empty->setWordWrap(true);
        galleryLayout->addWidget(empty);
        scroll = new QScrollArea(galleryPane);
        scroll->setObjectName("CrosshairGalleryScroll");
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setMinimumSize(0, 0);
        scroll->setStyleSheet(QStringLiteral(
            "QScrollArea#CrosshairGalleryScroll, QWidget#CrosshairGalleryCards {background:transparent;border:0;}"));
        cards = new QWidget;
        cards->setObjectName("CrosshairGalleryCards");
        grid = new QGridLayout(cards);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(8);
        grid->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        scroll->setWidget(cards);
        scroll->viewport()->setAutoFillBackground(false);
        scroll->viewport()->installEventFilter(this);
        galleryLayout->addWidget(scroll, 1);
        layout->addWidget(galleryPane, 1);

        editorPane = new QWidget(this);
        auto *editRow = new QHBoxLayout(editorPane);
        editRow->setContentsMargins(0, 0, 0, 0);
        auto *back = new QPushButton(QStringLiteral("К галерее"), editorPane);
        back->setObjectName("BackToCrosshairGallery");
        back->setAutoDefault(false);
        editRow->addWidget(back);
        editRow->addStretch();
        auto *save = new QPushButton(QStringLiteral("Сохранить прицел"), editorPane);
        save->setObjectName("SaveCrosshairProfile");
        save->setProperty("accent", true);
        save->setAutoDefault(false);
        editRow->addWidget(save);
        layout->addWidget(editorPane);

        feedback = new QLabel(this);
        feedback->setTextFormat(Qt::PlainText);
        feedback->setProperty("feedback", true);
        feedback->setFixedHeight(16);
        layout->addWidget(feedback);
        connect(add, &QPushButton::clicked, this, [this] { showEditor(); });
        connect(back, &QPushButton::clicked, this, [this] { showGallery(); });
        connect(save, &QPushButton::clicked, this, [this] { saveProfile(); });
        content->installEventFilter(this);
        showGallery();
    }

private:
    static constexpr int tileWidth = 148;
    struct NativeWidget {
        QPointer<QWidget> widget;
        bool retainSize;
    };

    QVariantMap profiles() {
        settings.sync();
        return settings.value("crosshairs").toMap();
    }

    void positionGallery() {
        if (editing || !parentWidget()) return;
        const auto margins = parentWidget()->layout()->contentsMargins();
        setGeometry(parentWidget()->contentsRect().marginsRemoved(margins));
        raise();
    }

    void hideNativeWidget(QWidget *widget) {
        for (const auto &entry : hiddenNative) {
            if (entry.widget == widget) {
                widget->hide();
                return;
            }
        }
        auto policy = widget->sizePolicy();
        hiddenNative.append({widget, policy.retainSizeWhenHidden()});
        policy.setRetainSizeWhenHidden(true);
        widget->setSizePolicy(policy);
        widget->hide();
    }

    void hideNativeWidgets() {
        for (auto *widget : parentWidget()->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) {
            if (widget == this) continue;
            widget->installEventFilter(this);
            if (widget->isHidden()) continue;
            hideNativeWidget(widget);
        }
    }

    void showGallery() {
        if (editing) {
            finishEditor();
            parentWidget()->layout()->removeWidget(this);
            editing = false;
        }
        hideNativeWidgets();
        editorPane->hide();
        galleryPane->show();
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        refresh();
        positionGallery();
        show();
        raise();
    }

    void showEditor() {
        if (editing) return;
        restoreLayer=layer.appearance().mode!=reticle::Original;
        if (!layer.current().isEmpty()) {
            const auto original=layer.current();
            layer.select({});
            if (!submitConfig(QJsonDocument(original))) {
                if (!reticle::nativeConfig().value("Enabled").toBool(true)) layer.select(original);
                feedback->setText(QStringLiteral("Не удалось открыть профиль в редакторе."));
                return;
            }
        }
        editing = true;
        galleryPane->hide();
        editorPane->show();
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        parentWidget()->layout()->addWidget(this);
        for (const auto &entry : hiddenNative) {
            if (!entry.widget) continue;
            auto policy = entry.widget->sizePolicy();
            policy.setRetainSizeWhenHidden(entry.retainSize);
            entry.widget->setSizePolicy(policy);
            entry.widget->show();
        }
        hiddenNative.clear();
        feedback->clear();
    }

    bool eventFilter(QObject *target, QEvent *event) override {
        if (target == parentWidget()) {
            if (event->type()==QEvent::Hide && editing) finishEditor();
            if (event->type() == QEvent::Resize && !editing)
                QTimer::singleShot(0, this, [this] { positionGallery(); });
            else if (event->type() == QEvent::Show)
                QTimer::singleShot(0, this, [this] {
                    if (editing) showGallery();
                    else {
                        hideNativeWidgets();
                        positionGallery();
                    }
                });
        } else if (target == scroll->viewport() && event->type() == QEvent::Resize) {
            QTimer::singleShot(0, this, [this] { reflow(); });
        } else if (!editing && event->type() == QEvent::Show) {
            if (auto *widget = qobject_cast<QWidget *>(target)) {
                if (widget->parentWidget() == parentWidget() && widget != this) {
                    hideNativeWidget(widget);
                }
            }
        }
        return false;
    }

    void reflow() {
        const int gap = grid->spacing();
        const int columns = qBound(1, (scroll->viewport()->width() + gap) / (tileWidth + gap), 3);
        if (columns == currentColumns) return;
        currentColumns = columns;
        for (int i = 0; i < tiles.size(); ++i) {
            grid->removeWidget(tiles.at(i));
            grid->addWidget(tiles.at(i), i / columns, i % columns);
        }
    }

    void refresh() {
        while (auto *item = grid->takeAt(0)) {
            if (auto *widget = item->widget()) {
                widget->hide();
                widget->deleteLater();
            }
            delete item;
        }
        tiles.clear();
        currentColumns = 0;
        const auto saved = profiles();
        for (auto it = saved.cbegin(); it != saved.cend(); ++it) {
            const auto name = it.key();
            const auto payload = it.value().toString();
            if (!valid(payload)) continue;
            auto *tile = new QWidget(cards);
            tile->setObjectName("CrosshairGalleryTile");
            tile->setFixedSize(tileWidth, 112);
            auto *layout = new QVBoxLayout(tile);
            layout->setContentsMargins(4, 2, 4, 2);
            layout->setSpacing(4);
            auto *caption = new QHBoxLayout;
            caption->setSpacing(4);
            auto *label = new QLabel(tile);
            label->setText(label->fontMetrics().elidedText(name, Qt::ElideRight, 108));
            label->setTextFormat(Qt::PlainText);
            label->setToolTip(name);
            caption->addWidget(label, 1);
            auto *remove = new QToolButton(tile);
            remove->setObjectName("DeleteCrosshairProfile");
            remove->setText(QStringLiteral("×"));
            remove->setAccessibleName(QStringLiteral("Удалить %1").arg(name));
            remove->setToolTip(remove->accessibleName());
            remove->setStyleSheet(QStringLiteral(
                "QToolButton#DeleteCrosshairProfile {padding:0;min-height:0;max-height:20px;}"));
            remove->setFixedSize(24, 22);
            caption->addWidget(remove);
            layout->addLayout(caption);

            auto *card = new QToolButton(tile);
            card->setObjectName("ApplyCrosshairProfile");
            card->setToolButtonStyle(Qt::ToolButtonIconOnly);
            card->setAccessibleName(QStringLiteral("Применить %1").arg(name));
            card->setToolTip(card->accessibleName());
            card->setIcon(QIcon(preview(QJsonDocument::fromJson(payload.toUtf8()).object())));
            card->setIconSize(QSize(132, 76));
            card->setStyleSheet(QStringLiteral("QToolButton#ApplyCrosshairProfile {padding:1px;}"));
            card->setFixedSize(140, 80);
            card->setCursor(Qt::PointingHandCursor);
            layout->addWidget(card);
            connect(card, &QToolButton::clicked, this, [this, name] { applyProfile(name); });
            connect(remove, &QToolButton::clicked, this, [this, name] { removeProfile(name); });
            tiles.append(tile);
        }
        empty->setVisible(tiles.isEmpty());
        reflow();
    }

    static void paintSwatch(QToolButton *button,const QColor &color) {
        button->setStyleSheet(QStringLiteral(
            "QToolButton#ReticleSwatch {background:%1;min-height:0;padding:0;border-radius:5px;}").arg(color.name()));
    }

    void changeStyle(const reticle::Style &style) {
        const auto previous=layer.appearance().mode;
        if (!layer.setStyle(style)) {
            feedback->setText(QStringLiteral("Не удалось сохранить цвета."));
            return;
        }
        refresh();
        if (previous==style.mode) return;
        if (style.mode==reticle::Original) {
            const auto config=layer.current();
            if (!config.isEmpty()) selectConfig(config);
        } else if (layer.current().isEmpty()) {
            const auto current=pendingNative.isEmpty() ? reticle::nativeConfig() : pendingNative;
            if (current.value("Enabled").toBool()) selectConfig(current);
            else feedback->setText(QStringLiteral("Выбери прицел в галерее."));
        }
    }

    QPixmap preview(const QJsonObject &config) const {
        QPixmap tile(132,76);
        tile.fill(Qt::transparent);
        QPainter painter(&tile);
        QLinearGradient background(0,0,132,76);
        background.setColorAt(0,QColor("#373740"));
        background.setColorAt(1,QColor("#56565d"));
        painter.setPen(Qt::NoPen);
        painter.setBrush(background);
        painter.drawRoundedRect(tile.rect(),6,6);
        painter.translate(66,38);
        const double extent=qAbs(config.value("Gap").toDouble())+config.value("Length").toDouble()
            +config.value("Thickness").toDouble()/2+config.value("OutlineThickness").toDouble();
        const double zoom=qMin(3.,34./qMax(1.,extent));
        painter.scale(zoom,zoom);
        reticle::draw(painter,config,layer.appearance(),165);
        return tile;
    }

    bool writeProfiles(const QVariantMap &values) {
        settings.setValue("crosshairs", values);
        settings.sync();
        if (settings.status() == QSettings::NoError) return true;
        feedback->setText(QStringLiteral("Не удалось записать файл профилей."));
        return false;
    }

    static bool valid(const QString &payload) {
        const auto json = QJsonDocument::fromJson(payload.toUtf8());
        const auto config = json.object();
        return payload.size() < 16000 && config.contains("Color") &&
               config.value("Thickness").isDouble() && config.value("Length").isDouble();
    }

    void saveProfile() {
        if (!exportButton || !exportButton->isEnabled()) return;
        QInputDialog dialog(this);
        dialog.setWindowTitle(QStringLiteral("Сохранить прицел"));
        dialog.setLabelText(QStringLiteral("Название профиля"));
        dialog.setOkButtonText(QStringLiteral("Сохранить"));
        dialog.setCancelButtonText(QStringLiteral("Отмена"));
        dialog.setInputMode(QInputDialog::TextInput);
        if (auto *field = dialog.findChild<QLineEdit *>()) field->setMaxLength(32);
        styleSettingsRow(&dialog);
        dialog.setStyleSheet(dialog.styleSheet() + QStringLiteral("QDialog {background:#202026;}"));
        if (dialog.exec() != QDialog::Accepted) return;
        const QString label = dialog.textValue().trimmed().left(32);
        if (label.isEmpty()) {
            feedback->setText(QStringLiteral("Введи название профиля."));
            return;
        }
        auto values = profiles();
        if (values.contains(label) &&
            QMessageBox::question(this, QStringLiteral("Профиль прицела"),
                                  QStringLiteral("Заменить профиль «%1»?").arg(label)) != QMessageBox::Yes)
            return;
        QString payload;
        {
            ClipboardSnapshot clipboard;
            exportButton->click();
            if (clipboard.changed()) payload = QApplication::clipboard()->text();
        }
        if (!valid(payload)) {
            feedback->setText(QStringLiteral("Клиент не вернул параметры прицела."));
            return;
        }
        values.insert(label, payload);
        if (!writeProfiles(values)) return;
        showGallery();
        feedback->setText(QStringLiteral("Профиль сохранён."));
    }

    static QJsonDocument activeConfig() {
        return QJsonDocument(reticle::nativeConfig());
    }

    bool submitConfig(const QJsonDocument &config) {
        if (!importButton || !applyButton || !importButton->isEnabled() || !applyButton->isEnabled())
            return false;
        ClipboardSnapshot clipboard;
        QApplication::clipboard()->setText(QString::fromUtf8(config.toJson(QJsonDocument::Compact)));
        importButton->click();
        // Registry equality does not acknowledge delivery to HD-Player.
        if (applyButton) applyButton->click();
        return activeConfig() == config;
    }

    void verifyRenderer(const QJsonDocument &requested,quint64 generation,int attempts) {
        if (generation!=selectionGeneration || activeConfig()!=requested) return;
        const int state=rendererCheck ? rendererCheck(requested.object()) : -1;
        if (state==1) {
            feedback->setText(QStringLiteral("Прицел применён движком."));
        } else if (state<0 || attempts==0) {
            feedback->setText(state<0 ? QStringLiteral("Прицел сохранён в настройках клиента.")
                                     : QStringLiteral("Движок не подтвердил переключение прицела."));
        } else {
            feedback->setText(QStringLiteral("Проверка прицела в движке…"));
            QTimer::singleShot(60,this,[this,requested,generation,attempts] {
                if (generation!=selectionGeneration) return;
                if (attempts==16 && activeConfig()==requested && applyButton) applyButton->click();
                verifyRenderer(requested,generation,attempts-1);
            });
        }
    }

    void finishProfile(const QJsonDocument &target,quint64 generation) {
        pendingNative={};
        if (!submitConfig(target)) {
            feedback->setText(QStringLiteral("Клиент не подтвердил параметры прицела."));
            return;
        }
        verifyRenderer(target,generation,37);
    }

    void waitUntilCleared(const QJsonDocument &blank,const QJsonDocument &target,quint64 generation,int attempts) {
        if (generation!=selectionGeneration || activeConfig()!=blank) return;
        const int acknowledged=rendererCheck(blank.object());
        if (acknowledged==1 || acknowledged<0) {
            finishProfile(target,generation);
        } else if (attempts>0) {
            QTimer::singleShot(40,this,[this,blank,target,generation,attempts] {
                if (generation!=selectionGeneration || activeConfig()!=blank) return;
                if (attempts==32 && applyButton) applyButton->click();
                waitUntilCleared(blank,target,generation,attempts-1);
            });
        } else {
            // Keep the selected profile even if rendering is suspended. The next native
            // refresh will apply it once presentation resumes.
            finishProfile(target,generation);
        }
    }

    void finishEditor() {
        if (!restoreLayer) return;
        restoreLayer=false;
        selectConfig(reticle::nativeConfig());
    }

    void selectConfig(QJsonObject config) {
        const auto generation=++selectionGeneration;
        pendingNative={};
        if (config.value("Length").toDouble()<=0) config.insert("ShowCross",false);
        if (layer.appearance().mode==reticle::Original && config.contains("Enabled")) {
            if (!layer.current().isEmpty()) layer.select({});
            applyNative(config,generation);
            return;
        }

        auto native=reticle::nativeConfig();
        if (native.value("Enabled").toBool()) {
            native.insert("Enabled",false);
            if (!submitConfig(QJsonDocument(native))) {
                feedback->setText(QStringLiteral("Не удалось отключить штатный прицел."));
                return;
            }
        }
        if (!layer.select(config)) {
            feedback->setText(QStringLiteral("Не удалось сохранить выбор прицела."));
            return;
        }
        feedback->setText(layer.current().isEmpty() ? QStringLiteral("Прицел выключен.")
                                                   : QStringLiteral("Прицел выбран."));
    }

    void applyNative(const QJsonObject &config,quint64 generation) {
        const QJsonDocument requested(config);
        if (!rendererCheck || !config.value("Enabled").toBool() || rendererCheck(config)!=0) {
            finishProfile(requested,generation);
            return;
        }

        pendingNative=config;
        auto blank=config;
        blank.insert("Enabled",false);
        blank.insert("ShowCross",false);
        blank.insert("ShowCenterDot",false);
        blank.insert("OutlineEnabled",false);
        blank.insert("Opacity",0);
        const QJsonDocument cleared(blank);
        if (!submitConfig(cleared)) {
            finishProfile(requested,generation);
            return;
        }
        feedback->setText(QStringLiteral("Очистка игрового прицела…"));
        waitUntilCleared(cleared,requested,generation,60);
    }

    void applyProfile(const QString &label) {
        const auto payload=profiles().value(label).toString();
        if (!valid(payload)) {
            feedback->setText(QStringLiteral("Не удалось загрузить профиль."));
            return;
        }
        selectConfig(QJsonDocument::fromJson(payload.toUtf8()).object());
    }

    bool removeProfile(const QString &label) {
        if (label.isEmpty() ||
            QMessageBox::question(this, QStringLiteral("Профиль прицела"),
                                  QStringLiteral("Удалить профиль «%1»?").arg(label)) != QMessageBox::Yes)
            return false;
        auto values = profiles();
        values.remove(label);
        if (!writeProfiles(values)) return false;
        refresh();
        feedback->setText(QStringLiteral("Профиль удалён."));
        return true;
    }

    QPointer<QAbstractButton> exportButton, importButton, applyButton;
    QSettings settings;
    bool editing = false;
    bool restoreLayer=false;
    reticle::Layer &layer;
    QJsonObject pendingNative;
    quint64 selectionGeneration=0;
    std::function<int(const QJsonObject &)> rendererCheck;
    int currentColumns = 0;
    QList<NativeWidget> hiddenNative;
    QList<QWidget *> tiles;
    QWidget *galleryPane;
    QWidget *editorPane;
    QWidget *cards;
    QGridLayout *grid;
    QScrollArea *scroll;
    QLabel *empty;
    QLabel *feedback;
};
