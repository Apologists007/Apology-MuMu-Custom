#include <QApplication>
#include <QStandardPaths>
#include <QTextStream>
#include "../src/panel.h"
#include "../src/sensitivity.h"
#include "../src/appearance.h"
#include "../src/quickmenu.h"
#include "density.moc"

int main(int argc,char **argv) {
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc,argv);
    using namespace performance;
    using namespace performance::benchmark;
    QTemporaryDir tmp;
    if (!tmp.isValid()) return 1;
    const auto path=tmp.filePath("fixture.csv");
    auto fixture=[&](bool ambiguous,bool corrupt,bool absolute=false) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly|QIODevice::Truncate)) return false;
        QTextStream stream(&file);
        stream.setLocale(QLocale::c());
        stream<<"Application,ProcessID,SwapChainAddress,TimeInSeconds,msBetweenPresents,Dropped,msBetweenDisplayChange,msUntilDisplayed";
        if (absolute) stream<<",QPCTime";
        stream<<'\n';
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        for (int i=0;i<=1200;++i) {
            stream<<"HD-Player.exe,42,0xA,"<<i*.01<<","<<(corrupt&&i==30?40:10)<<",0,10,"<<(absolute?5:0);
            if (absolute) stream<<','<<1000+frequency.QuadPart*i/100;
            stream<<'\n';
            if (absolute) continue;
            if (ambiguous) stream<<"HD-Player.exe,42,0xB,"<<i*.01<<",10,0,10,0\n";
            stream<<"other.exe,99,0xC,"<<i*.01<<",10,0,10,0\n";
        }
        return true;
    };
    if (!fixture(false,false)) return 2;
    auto trace=readTrace(path,42,12);
    if (trace.submitted.count!=1200 || trace.submitted.fps!=100 || trace.submitted.low1!=100 ||
        valid(trace.submitted.low01) || trace.displayed.fps!=100 || trace.graph.isEmpty()) return 3;
    if (!fixture(true,false) || valid(readTrace(path,42,12).submitted.fps)) return 4;
    if (!fixture(false,true) || valid(readTrace(path,42,12).submitted.fps)) return 5;
    if (!fixture(false,false,true)) return 10;
    const auto clipped=readTrace(path,42,12,1000);
    if (clipped.submitted.count!=1200 || clipped.displayed.count!=1199) {
        QTextStream(stderr)<<"QPC clip: "<<clipped.submitted.count<<" Present, "
            <<clipped.displayed.count<<" displayed; "<<clipped.status<<Qt::endl;
        return 11;
    }
    Report report;
    Sample sample;
    sample.set(CpuLoad,50,"50%");
    sample.set(GpuTemp,40,"40");
    sample.gpuKey="a";
    report.add(1,sample);
    sample.gpuKey="b";
    report.add(2,sample);
    auto json=report.json();
    if (fromJson(json["hardware"].toObject()[QString::number(CpuLoad)].toObject()["avg"])!=50 ||
        valid(fromJson(json["hardware"].toObject()[QString::number(GpuTemp)].toObject()["avg"]))) return 6;
    if (!storeReport(json)) return 7;
    const auto id=report.id;
    struct Cleanup {QString path;~Cleanup(){QFile::remove(path);}} cleanup{historyDir()+"/"+id+".json"};
    if (loadReport(id)["id"].toString()!=id) return 8;
    json["name"]="renamed";
    if (!storeReport(json) || loadReport(id)["name"].toString()!="renamed") return 9;
    HistoryPane pane(nullptr);pane.show();app.processEvents();pane.reload();
    QTextStream(stderr)<<"performance benchmark CSV, report and history: OK"<<Qt::endl;
    return 0;
}
