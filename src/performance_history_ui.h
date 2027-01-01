#pragma once

#include <QComboBox>
#include "settings_help.h"
#include <QHeaderView>
#include <QInputDialog>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QTableWidget>
#include <QToolTip>
#include <QSignalBlocker>
#include <QShowEvent>

namespace performance::benchmark {

class Graph final : public QWidget {
public:
    explicit Graph(QWidget *parent=nullptr) : QWidget(parent) {
        setMinimumHeight(150);setMouseTracking(true);
    }
    void setSeries(const QJsonObject &report,Metric metric) {
        values.clear();
        unit=metric==Fps?"FPS":metric==FrameTime?QStringLiteral("мс"):
            (metric==CpuTemp||metric==GpuTemp)?QStringLiteral("°C"):"%";
        auto source=report.value("samples").toArray();
        exact=false;
        if ((metric==Fps || metric==FrameTime) && !report.value("frameGraph").toArray().isEmpty()) {
            source=report.value("frameGraph").toArray();
            exact=true;
        }
        for (const auto &item:source) {
            const auto row=item.toArray();
            if (row.size()!=Count+1) continue;
            const double t=fromJson(row.at(0)),v=fromJson(row.at(int(metric)+1));
            if (valid(t) && t>=0) values.append({t,v});
        }
        end=qMax(1.,report.value("duration").toDouble());
        peak=1;
        for (const auto &p:values) if (valid(p.second)) peak=qMax(peak,p.second);
        hovered=-1;update();
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        const QRectF plot=area();
        p.fillRect(plot,QColor(15,15,22,160));
        p.setPen(palette().color(QPalette::Text));
        p.drawText(QPointF(5,17),fmt(peak,1)+" "+unit);
        p.drawText(QPointF(5,plot.bottom()),"0");
        p.drawText(QPointF(plot.left(),height()-4),"0");
        p.drawText(QRectF(plot.left(),height()-21,plot.width(),20),Qt::AlignRight,fmt(end,1)+QStringLiteral(" с"));
        p.setPen(QColor(130,130,145,100));p.drawRect(plot);
        const QColor line("#79c9c1");
        p.setPen(QPen(line,1.5));
        QPointF prev;bool has=false,any=false;
        for (const auto &v:values) {
            if (!valid(v.second)) {has=false;continue;}
            const auto point=position(v);
            if (has) p.drawLine(prev,point);
            else p.drawPoint(point);
            prev=point;has=true;any=true;
        }
        if (!any) {p.setPen(palette().color(QPalette::Text));p.drawText(plot,Qt::AlignCenter,QStringLiteral("Нет данных"));}
        if (hovered>=0 && hovered<values.size() && valid(values[hovered].second)) {
            const auto point=position(values[hovered]);
            p.setPen(QPen(QColor("#aeb9db"),1,Qt::DashLine));p.drawLine(QPointF(point.x(),plot.top()),QPointF(point.x(),plot.bottom()));
            p.setBrush(line);p.setPen(Qt::NoPen);p.drawEllipse(point,3,3);
        }
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        const auto plot=area();
        if (!plot.contains(event->position()) || values.isEmpty()) {hovered=-1;update();return;}
        const double t=(event->position().x()-plot.left())/plot.width()*end;
        int closest=-1;double distance=end;
        for (int i=0;i<values.size();++i) {
            if (!valid(values[i].second)) continue;
            const double d=std::abs(values[i].first-t);
            if (d<distance) {distance=d;closest=i;}
        }
        hovered=closest;update();
        if (closest>=0) QToolTip::showText(event->globalPosition().toPoint(),
            fmt(values[closest].first,2)+QStringLiteral(" с · ")+fmt(values[closest].second,2)+" "+unit+
            (exact?QStringLiteral(" (среднее за секунду Present)"):QStringLiteral(" (отсчёт)")),this);
    }
    void leaveEvent(QEvent *) override {hovered=-1;update();QToolTip::hideText();}
private:
    QRectF area() const {return QRectF(rect()).adjusted(55,9,-12,-23);}
    QPointF position(const QPair<double,double> &v) const {
        const auto p=area();
        return {p.left()+qBound(0.,v.first/end,1.)*p.width(),p.bottom()-qBound(0.,v.second/peak,1.)*p.height()};
    }
    QList<QPair<double,double>> values;
    double end=1,peak=1;
    QString unit;
    int hovered=-1;
    bool exact=false;
};

struct ResultRow {QString label;double value;};
inline QList<ResultRow> rows(const QJsonObject &report) {
    QList<ResultRow> result{{QStringLiteral("FPS рендера"),fromJson(report.value("rendererFps"))}};
    const auto p=report.value("present").toObject(),d=report.value("display").toObject();
    result.append({QStringLiteral("FPS Present"),fromJson(p.value("fps"))});
    result.append({QStringLiteral("FPS вывода на экран"),fromJson(d.value("fps"))});
    for (const auto &key:QList<QPair<QString,QString>>{
        {"low1","1% Low (FPS)"},{"low01","0.1% Low (FPS)"},{"p95","p95 (мс)"},{"p99","p99 (мс)"},
        {"freezes",QStringLiteral("Фризы ≥100 мс")},{"count",QStringLiteral("Валидные интервалы")}}) {
        result.append({QStringLiteral("Present: ")+key.second,fromJson(p.value(key.first))});
        result.append({QStringLiteral("Экран: ")+key.second,fromJson(d.value(key.first))});
    }
    const auto hardware=report.value("hardware").toObject();
    for (unsigned i=0;i<hardwareMetrics.size();++i) {
        const auto metric=hardwareMetrics[i];
        const auto values=hardware.value(QString::number(metric)).toObject();
        const auto label=QString::fromUtf8(settingsLabels[metric])+QStringLiteral(" (%1)").arg(QString::fromUtf8(units[i]));
        result.append({label+QStringLiteral(" · сред."),fromJson(values.value("avg"))});
        if (metric==CpuTemp || metric==GpuTemp || metric==Ram || metric==Vram)
            result.append({label+QStringLiteral(" · макс."),fromJson(values.value("max"))});
    }
    return result;
}

class HistoryPane final : public QWidget {
public:
    explicit HistoryPane(QWidget *parent) : QWidget(parent) {
        auto *layout=new QVBoxLayout(this);
        auto *select=new QHBoxLayout;
        first=new QComboBox(this);second=new QComboBox(this);
        first->setMinimumWidth(120);second->setMinimumWidth(120);
        select->addLayout(settings_help::beside(first,"Замер A",
            "Базовый прогон для графика и сравнения. Выбери маршрут без нового эффекта, проверь условия и подбери B той же длительности."),1);
        select->addLayout(settings_help::beside(second,"Замер B",
            "Второй прогон для разницы с A. Выбери тест с одним изменением. Сверь разрешение и лимит FPS в условиях, иначе разницу трудно объяснить."),1);
        auto *rename=new QPushButton(QStringLiteral("Переименовать"),this);
        auto *remove=new QPushButton(QStringLiteral("Удалить"),this);
        rename->setAutoDefault(false);remove->setAutoDefault(false);
        select->addLayout(settings_help::beside(rename,"Переименовать",
            "Меняет имя замера A. Укажи проверяемый эффект и уровень, чтобы найти его в паре с исходным тестом. Результаты сохранятся."));
        select->addLayout(settings_help::beside(remove,"Удалить",
            "Удаляет выбранный замер A из истории. Проверь название и условия. Оставь исходный прогон для сравнения с B."));
        layout->addLayout(select);
        status=new QLabel(this);status->setWordWrap(true);status->setTextFormat(Qt::PlainText);
        layout->addWidget(status);
        auto *tabs=new QTabWidget(this);layout->addWidget(tabs,1);
        table=new QTableWidget(tabs);
        table->setColumnCount(5);
        table->setHorizontalHeaderLabels({QStringLiteral("Метрика"),"A","B","Δ","Δ %"});
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->verticalHeader()->hide();table->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);
        for (int i=1;i<5;++i) table->horizontalHeader()->setSectionResizeMode(i,QHeaderView::ResizeToContents);
        tabs->addTab(table,QStringLiteral("Результат / сравнение"));
        auto *charts=new QWidget(tabs);auto *chartLayout=new QVBoxLayout(charts);
        series=new QComboBox(charts);
        for (Metric metric:{Fps,FrameTime,CpuTemp,GpuTemp,CpuLoad,GpuLoad})
            series->addItem(QString::fromUtf8(settingsLabels[metric]),int(metric));
        chartLayout->addLayout(settings_help::beside(series,"График A",
            "Показывает одну метрику по времени. Найди провал FPS, затем выбери нагрузку или температуру и проверь тот же момент. Сравни с B в таблице."));
        graph=new Graph(charts);chartLayout->addWidget(graph,1);
        tabs->addTab(charts,QStringLiteral("Графики A"));
        config=new QPlainTextEdit(tabs);config->setReadOnly(true);
        tabs->addTab(config,QStringLiteral("Условия"));
        connect(first,&QComboBox::currentIndexChanged,this,[this]{refresh();});
        connect(second,&QComboBox::currentIndexChanged,this,[this]{refresh();});
        connect(series,&QComboBox::currentIndexChanged,this,[this]{if (isVisible()) graph->setSeries(selected(first),Metric(series->currentData().toInt()));});
        connect(rename,&QPushButton::clicked,this,[this]{
            auto report=selected(first);if (report.isEmpty()) return;
            bool ok=false;
            const auto name=QInputDialog::getText(this,QStringLiteral("Имя теста"),QStringLiteral("Название"),QLineEdit::Normal,report.value("name").toString(),&ok).trimmed();
            if (!ok || name.isEmpty() || name.size()>120) return;
            report["name"]=name;
            if (!storeReport(report)) {status->setText(QStringLiteral("Ошибка сохранения"));return;}
            reload();
        });
        connect(remove,&QPushButton::clicked,this,[this]{
            const auto id=selected(first).value("id").toString();
            if (QUuid(id).isNull() || QMessageBox::question(this,QStringLiteral("Удаление"),QStringLiteral("Удалить выбранный тест A?"))!=QMessageBox::Yes) return;
            if (!QFile::remove(historyDir()+"/"+id+".json")) {status->setText(QStringLiteral("Ошибка удаления"));return;}
            reload();
        });
    }
    void reload() {
        const auto a=first->currentData(),b=second->currentData();
        records=history();
        const QSignalBlocker lockA(first),lockB(second);
        first->clear();second->clear();
        second->addItem(QStringLiteral("Без сравнения"),QString());
        for (const auto &report:records) {
            const auto name=report.value("name").toString(),id=report.value("id").toString();
            first->addItem(name,id);second->addItem(name,id);
        }
        if (first->findData(a)>=0) first->setCurrentIndex(first->findData(a));
        if (second->findData(b)>=0) second->setCurrentIndex(second->findData(b));
        refresh();
    }
protected:
    void showEvent(QShowEvent *e) override {QWidget::showEvent(e);reload();}
private:
    QJsonObject selected(QComboBox *box) const {
        return loadReport(box->currentData().toString());
    }
    void refresh() {
        if (!isVisible()) return;
        const auto a=selected(first),b=selected(second);
        if (a.isEmpty()) {
            table->setRowCount(0);
            status->setText(QStringLiteral("Нет сохранённых замеров."));config->clear();graph->setSeries({},Fps);return;
        }
        const auto ra=rows(a),rb=rows(b);
        const bool compare=!b.isEmpty();
        table->setRowCount(ra.size());
        for (int i=0;i<ra.size();++i) {
            const double before=ra[i].value,after=rb[i].value;
            const bool sameMemory=a.value("memoryType")==b.value("memoryType");
            const bool comparable=compare && (sameMemory || !ra[i].label.startsWith(QStringLiteral("VRAM")));
            const QStringList texts{ra[i].label,fmt(before),fmt(after),
                comparable&&valid(before)&&valid(after)?fmt(after-before):QStringLiteral("н/д"),
                fmt(comparable?percentDelta(before,after):missing)};
            for (int j=0;j<texts.size();++j) table->setItem(i,j,new QTableWidgetItem(texts[j]));
        }
        for (int i=2;i<5;++i) table->setColumnHidden(i,!compare);
        auto explain=[](const QJsonObject &r) {
            return r.value("name").toString()+QStringLiteral(" · ")+fmt(r.value("duration").toDouble(),1)+QStringLiteral(" с · ")+
                r.value("gpu").toString()+QStringLiteral(" · VRAM: ")+r.value("memoryType").toString()+QStringLiteral(" · renderer: ")+fmt(r.value("rendererSeconds").toDouble(),1)+QStringLiteral(" с данных\n")+r.value("trace").toString();
        };
        status->setText(explain(a)+(compare?QStringLiteral("\nB: ")+explain(b):QString()));
        graph->setSeries(a,Metric(series->currentData().toInt()));
        config->setPlainText(QStringLiteral("A:\n")+QString::fromUtf8(QJsonDocument(a.value("config").toObject()).toJson())+
            (compare?QStringLiteral("\nB:\n")+QString::fromUtf8(QJsonDocument(b.value("config").toObject()).toJson()):QString()));
    }
    QComboBox *first,*second,*series;
    QLabel *status;
    QTableWidget *table;
    QPlainTextEdit *config;
    Graph *graph;
    QList<QJsonObject> records;
};
} // namespace performance::benchmark
