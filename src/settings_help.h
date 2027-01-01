#pragma once
#include <QHBoxLayout>
#include <QToolButton>
#include <QToolTip>

namespace settings_help {

inline void describe(QToolButton *icon,const QString &name,const QString &body) {
    icon->setAccessibleName(QStringLiteral("Подсказка · ")+name);
    icon->setAccessibleDescription(body);
    icon->setToolTip(QStringLiteral("<div style='width:310px'><b>%1</b><br>%2</div>")
                     .arg(name.toHtmlEscaped(),body.toHtmlEscaped()));
    icon->setToolTipDuration(30000);
}

inline QToolButton *button(QWidget *parent,const QString &name,const QString &body) {
    auto *icon=new QToolButton(parent);
    icon->setObjectName("ApologyHelp");
    icon->setText("?");
    icon->setFixedSize(22,22);
    icon->setCursor(Qt::PointingHandCursor);
    icon->setFocusPolicy(Qt::StrongFocus);
    icon->setStyleSheet(QStringLiteral(
        "QToolButton#ApologyHelp{padding:0;margin:0;border:1px solid #897464;"
        "border-radius:11px;background:#211c20;color:#f1d8bc;font:bold 14px 'Segoe UI';}"
        "QToolButton#ApologyHelp:hover,QToolButton#ApologyHelp:focus{border-color:#ffe6cb;background:#493937;}"));
    describe(icon,name,body);
    QObject::connect(icon,&QToolButton::clicked,icon,[icon] {
        QToolTip::showText(icon->mapToGlobal(QPoint(0,icon->height())),icon->toolTip(),icon,icon->rect(),30000);
    });
    return icon;
}

inline QHBoxLayout *beside(QWidget *field,const QString &name,const QString &body) {
    auto *row=new QHBoxLayout;
    row->setContentsMargins(0,0,0,0);
    row->setSpacing(5);
    row->addWidget(field,1);
    row->addWidget(button(field->parentWidget(),name,body));
    return row;
}

inline QString section(const QString &name) {
    if (name=="Чувствительность")
        return QStringLiteral("Общая скорость влияет на обе оси, X и Y задают их отдельно. Сохрани исходный набор в A. В B измени только старт и сравни короткие доводки на тренировке при тех же DPI и FPS.");
    if (name=="Прицел")
        return QStringLiteral("Меняет метку в центре экрана. Выбери контрастный цвет и проверь только размер на светлой и тёмной стенах. Сочетай с тонкой обводкой, чтобы видеть дальнюю цель.");
    if (name=="Спаммер")
        return QStringLiteral("Отправляет заготовленные фразы по клавише. Проверь одну фразу без повтора в закрытой комнате. Выбери свободную клавишу и проверь, что она не включает запись.");
    if (name=="Графика и FPS")
        return QStringLiteral("Здесь меняются эффекты и отображение статистики. Сделай замер без эффектов, затем повтори маршрут с одним эффектом. Сравни интервалы кадров в истории и проверь шлейфы на поворотах.");
    if (name=="Запись")
        return QStringLiteral("Сохраняет видео игры. Запиши короткий поворот и проверь файл со звуком. Повтори с другой частотой записи при том же разрешении и сравни FPS игры и размер файла.");
    if (name=="Звуки")
        return QStringLiteral("Добавляет звуки клавиш и мыши. Прослушай один набор и отрегулируй его громкость вместе со звуком игры, чтобы не заглушать шаги. Эквалайзер Android находится в общих настройках.");
    if (name=="Тренировки")
        return QStringLiteral("Открывает Apology Training. Повтори одно упражнение с тем же оружием и дистанцией, меняя только один параметр. Сравни точность и время, затем проверь результат в игре.");
    return {};
}

} // namespace settings_help
