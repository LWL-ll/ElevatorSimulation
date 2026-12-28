#include "elevsim/sim.hpp"

#include <cmath>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace elevsim;

namespace {
void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}
SimulationResult run(Config c, const std::string& algorithm, const std::vector<Arrival>& arrivals) {
    return Simulator(c,makeStrategy(algorithm,c.alpha)).run(arrivals);
}
void verify(const SimulationResult& r, const Config& c) {
    const auto& m = r.metrics;
    check(m.generated == m.completed+m.waitingAtEnd+m.ridingAtEnd,"Passenger conservation");
    check(m.utilization >= 0 && m.utilization <= 1.0,"Seat utilization in range");
    check(m.completionRate >= 0 && m.completionRate <= 1.0,"Completion rate in range");
    for (const auto& p : r.passengers) {
        if (p.boardedAt >= 0) {
            check(p.boardedAt >= p.request.time,"Nonnegative wait");
            check(p.assignedCar >= 0 && p.assignedCar < c.cars,"Valid assigned car");
        }
        if (p.exitedAt >= 0) {
            check(p.boardedAt >= 0 && p.exitedAt >= p.boardedAt,"Valid ride time");
            check(p.state == PassengerState::Completed,"Completion state");
        }
    }
}
}

int main() {
    int passed = 0;
    auto test = [&](const std::string& name, auto body) {
        body(); ++passed; std::cout << "PASS " << name << '\n';
    };
    try {
        Config c; c.cars=1; c.floors=5; c.horizon=20;
        test("single rider hand calculation", [&] {
            auto r=run(c,"eta",{{0,1,3}});
            check(r.metrics.completed==1,"Complete one rider");
            check(r.passengers[0].boardedAt==0,"Board immediately at lobby");
            check(r.passengers[0].exitedAt==10,"Expected 4 s door + 6 s travel");
            check(r.metrics.distanceFloors==2 && r.metrics.stops==2,"Distance and stop accounting");
        });
        test("capacity and partially served hall call", [&] {
            Config x=c; x.capacity=1;
            auto r=run(x,"delay",{{0,1,3},{0,1,2},{0,1,4}});
            verify(r,x); check(r.metrics.completed==3,"All riders served");
            check(r.passengers[0].boardedAt==0 && r.passengers[1].boardedAt>0,"FIFO capacity constraint");
            check(r.passengers[2].boardedAt>r.passengers[1].boardedAt,"No lost remainder");
        });
        test("full car can pick up after unloading at the same stop", [&] {
            Config x=c; x.capacity=1;
            CarSnapshot car;
            car.capacity=1; car.floor=2; car.nextFloor=2; car.destinations={2};
            check(car.hasCapacity(),"A ready car releases a seat at its current floor");
            car.floor=1; car.nextFloor=1;
            check(!car.hasCapacity(),"A ready car is full before reaching the drop-off floor");
            car.phase=Phase::Moving; car.nextFloor=2; car.direction=Direction::Up; car.remaining=1;
            check(!car.hasCapacity(),"A moving car has not released the seat yet");
            car.phase=Phase::Door; car.nextFloor=1;
            check(!car.hasCapacity(),"A door-phase car does not count a future drop-off");
            for (const std::string strategy:{"rr","nc","eta","delay"}) {
                auto r=run(x,strategy,{{0,1,2},{6,2,3}});
                verify(r,x);
                check(r.metrics.completed==2 && r.passengers[0].exitedAt==7,"First rider unloads at 7 s");
                check(r.passengers[1].boardedAt==7 && r.passengers[1].exitedAt==14,
                      "Second rider boards at the same stop and unloads at 14 s");
                check(r.metrics.stops==3,"Avoid a second stop on the same floor");
            }
        });
        test("opposite-direction pickup at terminal", [&] {
            auto r=run(c,"nc",{{0,4,2}});
            check(r.metrics.completed==1 && r.passengers[0].boardedAt==9 && r.passengers[0].exitedAt==19,
                  "Must reverse at terminal and transport down");
        });
        test("same-floor opposite-direction hall calls", [&] {
            auto r=run(c,"rr",{{0,3,1},{0,3,5},{0,3,2},{0,3,4}});
            verify(r,c); check(r.metrics.completed==4,"Both hall directions served");
        });
        test("known route ETA and delay penalty", [&] {
            Config x=c; x.cars=2;
            RoutePredictor predictor(x);
            CarSnapshot a; a.id=0; a.floor=2; a.nextFloor=2; a.direction=Direction::Up; a.calls={{4,Direction::Up}};
            CarSnapshot b; b.id=1; b.floor=5; b.nextFloor=5;
            HallKey h{3,Direction::Up};
            auto before=predictor.predict(a),after=predictor.predict(a,h);
            check(before.at({4,Direction::Up})==6 && after.at(h)==3 && after.at({4,Direction::Up})==10,"Expected added stop delay of four seconds");
            std::vector<CarSnapshot> cars{a,b};
            ETAStrategy eta; DelayAwareETAStrategy delay(1.0), zero(0.0);
            check(eta.select(h,cars,predictor)==0,"ETA picks near car");
            check(delay.select(h,cars,predictor)==1,"Delay-aware avoids added delay");
            check(zero.select(h,cars,predictor)==eta.select(h,cars,predictor),"Alpha 0 equals ETA");
        });
        test("moving and door residual time in predictor", [&] {
            RoutePredictor p(c); CarSnapshot car; car.floor=2; car.nextFloor=3; car.direction=Direction::Up;
            car.phase=Phase::Moving; car.remaining=1; car.destinations={5};
            check(p.predict(car,HallKey{3,Direction::Down}).at({3,Direction::Down})==17,"Remaining movement, drop stop, reverse");
            car.phase=Phase::Door;car.floor=2;car.remaining=2; car.destinations.clear();
            check(p.predict(car,HallKey{2,Direction::Up}).at({2,Direction::Up})==2,"Remaining door time");
        });
        test("reproducible random traffic", [&] {
            auto x=TrafficGenerator::generate(c), y=TrafficGenerator::generate(c);
            check(x.size()==y.size(),"Arrival count repeatable");
            for (std::size_t i=0;i<x.size();++i) check(x[i].time==y[i].time && x[i].origin==y[i].origin && x[i].destination==y[i].destination,"Arrival sequence repeatable");
        });
        test("zero traffic and no division errors", [&] {
            Config x=c; x.arrivalRate=0;
            auto r=run(x,"delay",TrafficGenerator::generate(x));
            check(r.metrics.generated==0 && r.metrics.completed==0 && r.metrics.averageWait==0 && r.metrics.completionRate==1,"Empty scenario");
        });
        test("all policies paired workloads, direction and capacity stress", [&] {
            Config x; x.horizon=300; x.arrivalRate=25; x.capacity=2; x.cars=2;
            for (auto traffic:{Traffic::UpPeak,Traffic::DownPeak,Traffic::Mixed,Traffic::Interfloor}) {
                x.traffic=traffic; auto arrivals=TrafficGenerator::generate(x);
                for (const std::string strategy:{"rr","nc","eta","delay"}) {
                    auto r=run(x,strategy,arrivals); verify(r,x);
                    check(r.metrics.completed==static_cast<int>(arrivals.size()),"No passenger lost in stress case");
                    Config z=x;z.alpha=0; auto estimate=run(z,"eta",arrivals); auto dz=run(z,"delay",arrivals);
                    check(estimate.metrics.averageWait==dz.metrics.averageWait,"Alpha-zero end-to-end equivalence");
                }
            }
        });
        test("drain limit reports unfinished passengers", [&] {
            Config x=c; x.horizon=1;x.maxDrain=1;
            auto r=run(x,"rr",{{0,5,1}});
            verify(r,x);check(r.metrics.completed==0 && r.metrics.waitingAtEnd==1,"Censoring is visible");
        });
        test("invalid configuration and arrivals rejected", [&] {
            bool rejected=false;try {Config x=c;x.cars=0;Simulator s(x,makeStrategy("rr",1));}catch(const std::invalid_argument&){rejected=true;}
            check(rejected,"Invalid car count must throw");
            rejected=false;try {run(c,"eta",{{0,2,2}});}catch(const std::invalid_argument&){rejected=true;}
            check(rejected,"Same origin and destination must throw");
        });
        test("CSV export and trace", [&] {
            std::ostringstream trace, people;
            auto r=Simulator(c,makeStrategy("rr",1)).run({{0,1,2}},&trace);
            exportPassengers(people,r.passengers);
            check(trace.str().find("time,car,floor") == 0 && trace.str().find("MOVING")!=std::string::npos,"Trace header and movement");
            check(people.str().find("completed")!=std::string::npos,"Passenger CSV status");
        });
        std::cout << "All " << passed << " tests passed.\n";
        return 0;
    } catch(const std::exception& e) {
        std::cerr << "FAIL after " << passed << " tests: " << e.what() << '\n';
        return 1;
    }
}
