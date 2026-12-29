#include "../src/performance_benchmark_core.h"
#include <cassert>
#include <cmath>
#include <iostream>

int main() {
    using namespace performance::benchmark;
    const auto empty=summarize({0,-1,missing});
    assert(!valid(empty.fps) && !valid(empty.freezes) && empty.count==0);
    auto fast=summarize(std::vector<double>(100,5));
    assert(fast.fps==200 && fast.p95==5 && fast.p99==5 && !valid(fast.low1) && !valid(fast.low01));
    std::vector<double> frames(10000,5);
    for (int i=0;i<100;++i) frames[i]=20;
    for (int i=0;i<10;++i) frames[i]=100;
    const auto result=summarize(frames);
    assert(result.count==10000 && result.freezes==10 && result.low01==10);
    assert(std::abs(result.low1-1000./28.)<1e-9);
    assert(result.p95==5 && result.p99==5);
    assert(std::abs(result.fps-1000./5.23)<1e-9);
    assert(percentDelta(100,120)==20 && percentDelta(100,80)==-20 && !valid(percentDelta(0,1)));
    Aggregate a;a.add(missing);a.add(0);a.add(50);assert(a.count==2 && a.mean()==25 && a.peak==50);
    const auto fields=csv("abc,\"name, GPU\",\"a\"\"b\",0\r");
    assert(fields.size()==4 && fields[1]=="name, GPU" && fields[2]=="a\"b" && fields[3]=="0");
    assert(csv("\"broken").empty());
    std::cout<<"performance benchmark core: OK\n";
}
