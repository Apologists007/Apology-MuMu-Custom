#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>
#include <string>
#include <vector>

namespace performance::benchmark {
inline constexpr double missing=std::numeric_limits<double>::quiet_NaN();
inline bool valid(double v) { return std::isfinite(v); }
inline bool interval(double v) { return valid(v) && v>0; }

struct Aggregate {
    double sum=0, peak=missing;
    std::size_t count=0;
    void add(double v) {
        if (!valid(v)) return;
        sum+=v;
        peak=count ? std::max(peak,v) : v;
        ++count;
    }
    double mean() const { return count ? sum/count : missing; }
};
struct FrameStats {
    std::size_t count=0;
    double fps=missing,p95=missing,p99=missing,low1=missing,low01=missing,freezes=missing;
};
inline FrameStats summarize(std::vector<double> data) {
    data.erase(std::remove_if(data.begin(),data.end(),[](double v){return !interval(v);}),data.end());
    FrameStats result;
    result.count=data.size();
    if (data.empty()) return result;
    std::sort(data.begin(),data.end());
    const auto sum=std::accumulate(data.begin(),data.end(),0.0);
    result.fps=1000.0*data.size()/sum;
    auto percentile=[&](std::size_t percent) {return data[(percent*data.size()+99)/100-1];};
    auto low=[&](std::size_t n) {
        return 1000.0*n/std::accumulate(data.end()-n,data.end(),0.0);
    };
    if (data.size()>=100) {
        result.p95=percentile(95);
        result.p99=percentile(99);
    }
    // At least ten observations in each slow tail.
    if (data.size()>=1000) result.low1=low((data.size()+99)/100);
    if (data.size()>=10000) result.low01=low((data.size()+999)/1000);
    result.freezes=double(data.end()-std::lower_bound(data.begin(),data.end(),100.0));
    return result;
}
inline double percentDelta(double before,double after) {
    return valid(before)&&valid(after)&&before!=0 ? 100.0*(after-before)/std::abs(before) : missing;
}
inline std::vector<std::string> csv(const std::string &line) {
    std::vector<std::string> out;
    std::string field;
    bool quoted=false;
    for (std::size_t i=0;i<line.size();++i) {
        const char c=line[i];
        if (c=='"') {
            if (quoted && i+1<line.size() && line[i+1]=='"') {field+='"';++i;}
            else quoted=!quoted;
        } else if (c==',' && !quoted) {out.push_back(field);field.clear();}
        else if (c!='\r') field+=c;
    }
    if (quoted) return {};
    out.push_back(field);
    return out;
}
} // namespace performance::benchmark
