#include <doctest/doctest.h>
#include <algorithm>
#include <iostream>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include "ScriptTaskTimingModel.h"

namespace {
using Row=std::array<int64_t,4>;
// Literal observations for phase 0..49, independently reviewable golden table.
constexpr std::array<Row,50> expected{{
    {250,1150,2000,2900},{249,1149,1999,2899},{248,1148,1998,2898},{247,1147,1997,2897},
    {246,1146,1996,2896},{245,1145,1995,2895},{244,1144,1994,2894},{243,1143,1993,2893},
    {242,1142,1992,2892},{241,1141,1991,2891},{240,1140,1990,2890},{239,1139,1989,2889},
    {238,1138,1988,2888},{237,1137,1987,2887},{236,1136,1986,2886},{235,1135,1985,2885},
    {234,1134,1984,2884},{233,1133,1983,2883},{232,1132,1982,2882},{231,1131,1981,2881},
    {230,1130,1980,2880},{229,1129,1979,2879},{228,1128,1978,2878},{227,1127,1977,2877},
    {226,1126,1976,2876},{225,1125,1975,2875},{224,1124,1974,2874},{223,1123,1973,2873},
    {222,1122,1972,2872},{221,1121,1971,2871},{270,1170,2020,2920},{269,1169,2019,2919},
    {268,1168,2018,2918},{267,1167,2017,2917},{266,1166,2016,2916},{265,1165,2015,2915},
    {264,1164,2014,2914},{263,1163,2013,2913},{262,1162,2012,2912},{261,1161,2011,2911},
    {260,1160,2010,2910},{259,1159,2009,2909},{258,1158,2008,2908},{257,1157,2007,2907},
    {256,1156,2006,2906},{255,1155,2005,2905},{254,1154,2004,2904},{253,1153,2003,2903},
    {252,1152,2002,2902},{251,1151,2001,2901}
}};
constexpr std::array<int64_t,50> heavyFirst{{250,249,248,247,246,245,244,243,242,241,240,
    289,288,287,286,285,284,283,282,281,280,279,278,277,276,275,274,273,272,271,
    270,269,268,267,266,265,264,263,262,261,260,259,258,257,256,255,254,253,252,251}};
constexpr std::array<int64_t,50> heavySecond{{650,649,648,647,646,645,644,643,642,641,
    640,639,638,637,636,635,634,633,632,631,630,629,628,627,626,625,624,623,622,621,
    620,619,618,617,616,615,614,613,612,611,610,609,608,657,656,655,654,653,652,651}};
constexpr std::array<int64_t,50> katana{{150,199,198,197,196,195,194,193,192,191,190,
    189,188,187,186,185,184,183,182,181,180,179,178,177,176,175,174,173,172,171,
    170,169,168,167,166,165,164,163,162,161,160,159,158,157,156,155,154,153,152,151}};
std::array<double,3> stats(std::vector<int64_t> values) {
    std::sort(values.begin(),values.end());
    return {double(values.front()), (values[(values.size()-1)/2]+values[values.size()/2])/2., double(values.back())};
}
}

TEST_CASE("Task timing Bedrock phase sweep pins every nested and parallel stage") {
    for(int phase=0;phase<50;++phase) {
        CAPTURE(phase);
        auto chain=taskmodel::run(false,phase,0,{600,8000,7000,8000},true);
        for(int i=0;i<4;++i) CHECK(chain[i]==expected[phase][i]);
        CHECK(taskmodel::run(false,phase,0,{600},false)[0]==expected[phase][0]);
        auto heavy=taskmodel::run(false,phase,0,{700,4000},false);
        CHECK(heavy[0]==heavyFirst[phase]); CHECK(heavy[1]==heavySecond[phase]);
        CHECK(taskmodel::run(false,phase,0,{300},false)[0]==katana[phase]);
    }
}

TEST_CASE("Task timing Java reference phase sweep reports all stages and paired skew") {
    struct Scenario {char const* name; std::vector<int> delays; bool nested;};
    for(auto scenario:std::vector<Scenario>{{"trident2",{600,8000,7000,8000},true},
        {"light",{600},false},{"heavy1",{700,4000},false},{"katana",{300},false}}) {
        std::vector<std::vector<int64_t>> b(scenario.delays.size()),j(b.size()),diff(b.size());
        for(int phase=0;phase<50;++phase) {
            auto once=taskmodel::run(false,phase,0,scenario.delays,scenario.nested);
            for(size_t i=0;i<b.size();++i)b[i].push_back(once[i]);
            for(int end=0;end<50;++end) {
                auto twice=taskmodel::run(true,phase,end,scenario.delays,scenario.nested);
                for(size_t i=0;i<b.size();++i) { REQUIRE(twice[i]>=0); j[i].push_back(twice[i]); diff[i].push_back(once[i]-twice[i]); }
            }
        }
        for(size_t i=0;i<b.size();++i) {
            std::cout<<"taskmodel scenario="<<scenario.name<<" stage="<<i+1;
            for(auto const& [name,v]:std::array<std::pair<char const*,std::vector<int64_t>>,3>{{{"B",b[i]},{"J",j[i]},{"B-J",diff[i]}}}) {
                auto s=stats(v); std::cout<<" "<<name<<"="<<s[0]<<"/"<<s[1]<<"/"<<s[2];
            }
            std::cout<<"\n";
        }
        if(scenario.nested) {
            CHECK(stats(j[3])==std::array<double,3>{1981,2055,2099});
            CHECK(stats(diff[3])==std::array<double,3>{800,850,934});
        }
    }
}

TEST_CASE("Task timing Java source checkpoints reconcile 0.4.54 single delay table") {
    for(auto row:std::array<std::array<int,3>,7>{{{300,150,110},{600,250,160},{700,250,200},
        {4000,650,450},{6000,750,550},{7000,850,600},{8000,900,650}}}) {
        CHECK(taskmodel::run(false,0,10,{row[0]},false)[0]==row[1]);
        CHECK(taskmodel::run(true,0,10,{row[0]},false)[0]==row[2]);
    }
}

TEST_CASE("Task timing two pumps matches Java TEMP semantics at 0 10 25 40 ms END offsets") {
    for(int end:{0,10,25,40}) for(int phase=0;phase<50;++phase) {
        for(auto delays:std::vector<std::vector<int>>{{600,8000,7000,8000},{100},{300},{600},{700,4000},{8000}}) {
            bool nested=delays.size()==4;
            CHECK(taskmodel::run(false,phase,end,delays,nested,2)==taskmodel::run(true,phase,end,delays,nested,2));
        }
        for(int period:{100,75,50,400}) for(int mode:{1,2}) {
            auto b=taskmodel::burst(false,phase,end,period,mode);
            CHECK(b==taskmodel::burst(true,phase,end,period,mode));
            REQUIRE(b.size()==4);
            CHECK(b.back()>=3*period); CHECK(b.back()<=3*period+50);
        }
    }
    for(int mode:{1,2}) {
        for(auto delays:std::vector<std::vector<int>>{{100},{300},{600},{700},{4000},{8000},{600,8000,7000,8000}}) {
            for(int end: mode==1 ? std::vector<int>{0} : std::vector<int>{0,10,25,40}) {
                std::vector<std::vector<int64_t>> values(delays.size());
                for(int phase=0;phase<50;++phase) {
                    auto row=taskmodel::run(false,phase,end,delays,delays.size()==4,mode);
                    for(size_t i=0;i<row.size();++i)values[i].push_back(row[i]);
                }
                for(size_t i=0;i<values.size();++i) {
                    auto s=stats(values[i]);
                    std::cout<<"pumpmodel mode="<<mode<<" end="<<end<<" delay="<<delays[i]<<" stage="<<i+1
                        <<" stats="<<s[0]<<"/"<<s[1]<<"/"<<s[2]<<"\n";
                    if(mode==2 && end==0 && delays.size()==4 && i==3) CHECK(s==std::array<double,3>{2050,2074.5,2099});
                }
            }
        }
        for(int period:{100,75,50,400}) {
            std::vector<int64_t> totals,gaps;
            for(int phase=0;phase<50;++phase) {
                auto row=taskmodel::burst(false,phase,0,period,mode);
                totals.push_back(row.back());for(size_t i=1;i<row.size();++i)gaps.push_back(row[i]-row[i-1]);
            }
            auto t=stats(totals),g=stats(gaps);
            std::cout<<"pumpburst mode="<<mode<<" period="<<period<<" total="<<t[0]<<"/"<<t[1]<<"/"<<t[2]
                <<" gap="<<g[0]<<"/"<<g[1]<<"/"<<g[2]<<"\n";
        }
    }
}

TEST_CASE("Two pump nested positive delays wait for the next snapshot and real elapsed") {
    for(int end:{0,10,25,40}) {
        int64_t now=1000;int parent=0,child=0;
        tacz::gun::CycleTasks tasks([&]{return now;});
        tasks.add([&] {++parent;tasks.add([&]{++child;return false;},1,0,1,tacz::gun::CycleTasks::Kind::Async);return false;},1,0,1,tacz::gun::CycleTasks::Kind::Async);
        now=1050;tasks.tick();CHECK(parent==1);CHECK(child==0);
        now+=end;tasks.tick();CHECK(child==(end>0 ? 1 : 0));
        now=1100;tasks.tick();CHECK(child==1);
    }
}

TEST_CASE("Two pump preserves 256 admission pending shots cancelShots and clear semantics") {
    using Tasks=tacz::gun::CycleTasks;
    for(auto kind:{Tasks::Kind::Shot,Tasks::Kind::Async}) {
        int64_t now=1000;int calls=0;Tasks tasks([&]{return now;});
        for(size_t i=0;i<Tasks::Limit;++i) REQUIRE(tasks.add([&]{++calls;return false;},100,0,1,kind));
        CHECK_FALSE(tasks.add([]{return true;},0,0,1,kind));
        CHECK(tasks.pendingShots()==(kind==Tasks::Kind::Shot));
        now=1050;tasks.tick();CHECK(calls==0);tasks.tick();CHECK(calls==256);
        CHECK_FALSE(tasks.pendingShots());CHECK(tasks.size()==0);
    }
    int64_t now=1000;int shots=0,async=0;Tasks tasks([&]{return now;});
    tasks.add([&]{++shots;return true;},100,100,-1,Tasks::Kind::Shot);
    tasks.add([&]{++async;return true;},100,100,-1,Tasks::Kind::Async);
    now=1050;tasks.tick();tasks.cancelShots();CHECK_FALSE(tasks.pendingShots());
    tasks.tick();CHECK(shots==0);CHECK(async>0);tasks.clear();now=1200;tasks.tick();tasks.tick();CHECK(tasks.size()==0);
}

TEST_CASE("Task pump Java source oracle CSV covers production and independent reference") {
    // Optional external evidence stream; Java source is compiled separately, never copied.
    auto path=std::getenv("TACZ_TASK_PUMP_CSV");
    std::ofstream csv;if(path)csv.open(path);
    for(int mode:{1,2}) for(int end:{0,10,25,40}) for(int phase=0;phase<50;++phase) {
        std::vector<std::vector<int>> scenarios{{600,8000,7000,8000},{100},{300},{600},{700,4000},{8000}};
        for(size_t scenario=0;scenario<scenarios.size();++scenario) {
            auto b=taskmodel::run(false,phase,end,scenarios[scenario],scenario==0,mode);
            auto j=taskmodel::run(true,phase,end,scenarios[scenario],scenario==0,mode,true);
            CHECK(b==j);
            if(csv)for(size_t stage=0;stage<b.size();++stage)csv<<mode<<","<<end<<","<<phase<<",delay,"<<scenario<<","<<stage<<","<<b[stage]<<"\n";
        }
        for(int period:{100,75,50,400}) {
            auto b=taskmodel::burst(false,phase,end,period,mode);
            CHECK(b==taskmodel::burst(true,phase,end,period,mode));
            if(csv)for(size_t stage=0;stage<b.size();++stage)csv<<mode<<","<<end<<","<<phase<<",burst,"<<period<<","<<stage<<","<<b[stage]<<"\n";
        }
    }
}
