#include "elevsim/sim.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <numeric>
#include <stdexcept>
#include <tuple>

namespace elevsim {
namespace {
struct Row {
    std::string experiment, scenario, strategy, split;
    Config config;
    Metrics metrics;
};
struct Summary {
    Row example;
    std::vector<Metrics> samples;
};

std::ofstream outputFile(const std::filesystem::path& path) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error("Cannot write " + path.string());
    return out;
}
void writeRaw(std::ostream& out, const Row& r) {
    const auto& c = r.config;
    const auto& m = r.metrics;
    out << r.experiment << ',' << r.scenario << ',' << r.split << ',' << r.strategy << ',' << c.alpha << ','
        << name(c.traffic) << ',' << c.seed << ',' << c.floors << ',' << c.cars << ',' << c.capacity << ','
        << c.arrivalRate << ',' << c.horizon << ',' << m.generated << ',' << m.boarded << ',' << m.completed << ','
        << m.completedByHorizon << ',' << m.waitingAtEnd << ',' << m.ridingAtEnd << ',' << m.simSeconds << ','
        << m.averageWait << ',' << m.averageRide << ',' << m.p95Wait << ',' << m.maxWait << ','
        << m.longWaitRate << ',' << m.completionRate << ',' << m.distanceFloors << ',' << m.stops << ','
        << m.utilization << ',' << m.peakWaiting << ',' << m.dispatchAttempts << ',' << m.dispatchMicros << ','
        << m.runtimeMillis << '\n';
}
template<typename Getter>
double average(const std::vector<Metrics>& rows, Getter getValue) {
    double sum = 0;
    for (const auto& m : rows) sum += std::invoke(getValue, m);
    return rows.empty() ? 0.0 : sum / rows.size();
}
template<typename Getter>
double standardDeviation(const std::vector<Metrics>& rows, Getter getValue) {
    if (rows.size() < 2) return 0.0;
    const double avg = average(rows, getValue);
    double sum = 0.0;
    for (const auto& m : rows) {
        const double deviation = std::invoke(getValue, m) - avg;
        sum += deviation * deviation;
    }
    return std::sqrt(sum / (rows.size()-1));
}
std::string rateLabel(double v) {
    return std::to_string(static_cast<int>(v));
}
}

void runExperiments(const std::string& outputDirectory, int seedCount, int horizon) {
    if (seedCount < 1 || seedCount > 100 || horizon < 60 || horizon > 43200)
        throw std::invalid_argument("Experimental seeds must be 1..100 and horizon 60..43200");
    namespace fs = std::filesystem;
    const fs::path dir(outputDirectory);
    fs::create_directories(dir);
    auto raw = outputFile(dir / "runs.csv");
    auto workload = outputFile(dir / "workloads.csv");
    raw << std::fixed << std::setprecision(6);
    raw << "experiment,scenario,split,strategy,alpha,traffic,seed,floors,cars,capacity,rate_per_min,horizon_s,"
           "generated,boarded,completed,completed_by_horizon,waiting_end,riding_end,sim_s,awt_s,art_s,p95_wait_s,"
           "max_wait_s,long_wait_rate,completion_rate,distance_floors,stops,seat_utilization,peak_waiting,"
           "dispatch_attempts,dispatch_us,runtime_ms\n";
    workload << "experiment,scenario,split,seed,time,origin,destination\n";
    std::vector<Row> rows;
    const std::vector<std::string> strategies{"rr", "nc", "eta", "delay"};
    Config base;
    base.horizon = horizon;
    // Each scenario/seed has a single immutable workload shared by every configuration
    // of its dispatch strategy (and exported for exact replay / audit).
    auto runGroup = [&](const std::string& experiment, const std::string& scenario, const std::string& split,
                        Config config, const std::vector<std::string>& algorithms,
                        const std::vector<double>& alphas, int seedStart, int repetitions) {
        std::cout << experiment << " / " << scenario << " / " << split << " ..." << std::flush;
        const std::size_t first = rows.size();
        for (int n = 0; n < repetitions; ++n) {
            config.seed = static_cast<std::uint32_t>(seedStart + n);
            auto arrivals = TrafficGenerator::generate(config);
            for (const auto& a : arrivals) workload << experiment << ',' << scenario << ',' << split << ','
                << config.seed << ',' << a.time << ',' << a.origin << ',' << a.destination << '\n';
            for (const auto& strategy : algorithms) {
                for (double alpha : alphas) {
                    Config trial = config;
                    trial.alpha = alpha;
                    Simulator sim(trial, makeStrategy(strategy, alpha));
                    auto result = sim.run(arrivals);
                    Row r{experiment, scenario, strategy, split, trial, result.metrics};
                    writeRaw(raw, r);
                    rows.push_back(std::move(r));
                }
            }
        }
        raw.flush(); workload.flush();
        std::cout << " " << rows.size()-first << " runs\n";
    };
    const int firstSeed = 101;
    runGroup("E02", "baseline", "test", base, strategies, {1.0}, firstSeed, seedCount);
    for (Traffic traffic : {Traffic::UpPeak, Traffic::DownPeak, Traffic::Mixed, Traffic::Interfloor}) {
        Config c = base; c.traffic = traffic;
        runGroup("E03", name(traffic), "test", c, strategies, {1.0}, firstSeed, seedCount);
    }
    for (double rate : {3.0, 8.0, 15.0}) {
        Config c = base; c.arrivalRate = rate;
        runGroup("E04", "rate_" + rateLabel(rate), "test", c, strategies, {1.0}, firstSeed, seedCount);
    }
    for (int cars : {1, 2, 3, 4, 5}) {
        Config c = base; c.cars = cars;
        runGroup("E05", "cars_" + std::to_string(cars), "test", c, strategies, {1.0}, firstSeed, seedCount);
    }
    for (int floors : {5, 10, 20, 30}) {
        Config c = base; c.floors = floors;
        runGroup("E06", "floors_" + std::to_string(floors), "test", c, strategies, {1.0}, firstSeed, seedCount);
    }
    for (int capacity : {4, 8, 12, 16}) {
        Config c = base; c.capacity = capacity;
        runGroup("E07", "capacity_" + std::to_string(capacity), "test", c, strategies, {1.0}, firstSeed, seedCount);
    }
    const std::vector<double> alphaCandidates{0.0, 0.25, 0.5, 1.0, 2.0};
    const int calibrationSeeds = std::min(5, seedCount);
    const std::size_t beforeCalibration = rows.size();
    runGroup("E08", "alpha_calibration", "calibration", base, {"delay"}, alphaCandidates, 1, calibrationSeeds);
    // Choose solely on calibration seeds; penalize unfinished requests before AWT.
    double chosenAlpha = 1.0;
    std::tuple<int, double, double> best{std::numeric_limits<int>::max(), 1e100, 1e100};
    for (double alpha : alphaCandidates) {
        int unresolved = 0; double awt = 0, p95 = 0;
        for (std::size_t i = beforeCalibration; i < rows.size(); ++i) if (rows[i].config.alpha == alpha) {
            unresolved += rows[i].metrics.waitingAtEnd + rows[i].metrics.ridingAtEnd;
            awt += rows[i].metrics.averageWait; p95 += rows[i].metrics.p95Wait;
        }
        auto score = std::make_tuple(unresolved, awt / calibrationSeeds, p95 / calibrationSeeds);
        if (score < best) { best = score; chosenAlpha = alpha; }
    }
    runGroup("E08", "alpha_holdout", "test", base, {"delay"}, alphaCandidates, firstSeed, seedCount);
    // Fixed alpha=1 is benchmarked in E02-E07 independently of calibration.
    Config stress = base; stress.horizon = std::min(86400, horizon * 2); stress.arrivalRate = 15;
    stress.floors = 20;
    runGroup("E09", "long_high_load", "test", stress, strategies, {1.0}, firstSeed, seedCount);
    for (int scale : {1, 2, 3}) {
        Config c = base; c.floors = 10 * scale; c.cars = 2 + scale; c.arrivalRate = 8 + 4*(scale-1);
        runGroup("E10", "scale_" + std::to_string(scale), "test", c, strategies, {1.0}, firstSeed, seedCount);
    }

    std::map<std::tuple<std::string,std::string,std::string,std::string,double>, Summary> grouped;
    for (const auto& r : rows) {
        auto key = std::make_tuple(r.experiment, r.scenario, r.split, r.strategy, r.config.alpha);
        auto it = grouped.try_emplace(key, Summary{r, {}}).first;
        it->second.samples.push_back(r.metrics);
    }
    auto out = outputFile(dir / "summary.csv");
    out << std::fixed << std::setprecision(6);
    out << "experiment,scenario,split,strategy,alpha,traffic,floors,cars,capacity,rate_per_min,horizon_s,repetitions,"
           "mean_generated,mean_awt_s,sd_awt_s,mean_art_s,mean_p95_wait_s,mean_max_wait_s,mean_long_wait_rate,"
           "mean_completion_rate,mean_distance_floors,mean_stops,mean_seat_utilization,mean_peak_waiting,"
           "mean_unresolved,mean_dispatch_us,mean_runtime_ms,"
           "sd_generated,sd_art_s,sd_p95_wait_s,sd_max_wait_s,sd_long_wait_rate,sd_completion_rate,"
           "sd_distance_floors,sd_stops,sd_seat_utilization,sd_peak_waiting,sd_unresolved,sd_dispatch_us,sd_runtime_ms\n";
    for (const auto& entry : grouped) {
        const auto& g = entry.second;
        const auto& r = g.example; const auto& c = r.config; const auto& v = g.samples;
        out << r.experiment << ',' << r.scenario << ',' << r.split << ',' << r.strategy << ',' << c.alpha << ','
            << name(c.traffic) << ',' << c.floors << ',' << c.cars << ',' << c.capacity << ',' << c.arrivalRate << ','
            << c.horizon << ',' << v.size() << ',' << average(v,&Metrics::generated) << ','
            << average(v,&Metrics::averageWait) << ',' << standardDeviation(v,&Metrics::averageWait) << ',' << average(v,&Metrics::averageRide) << ','
            << average(v,&Metrics::p95Wait) << ',' << average(v,&Metrics::maxWait) << ','
            << average(v,&Metrics::longWaitRate) << ',' << average(v,&Metrics::completionRate) << ','
            << average(v,&Metrics::distanceFloors) << ',' << average(v,&Metrics::stops) << ','
            << average(v,&Metrics::utilization) << ',' << average(v,&Metrics::peakWaiting) << ','
            << average(v,&Metrics::waitingAtEnd)+average(v,&Metrics::ridingAtEnd) << ','
            << average(v,&Metrics::dispatchMicros) << ',' << average(v,&Metrics::runtimeMillis) << ','
            << standardDeviation(v,&Metrics::generated) << ',' << standardDeviation(v,&Metrics::averageRide) << ','
            << standardDeviation(v,&Metrics::p95Wait) << ',' << standardDeviation(v,&Metrics::maxWait) << ','
            << standardDeviation(v,&Metrics::longWaitRate) << ',' << standardDeviation(v,&Metrics::completionRate) << ','
            << standardDeviation(v,&Metrics::distanceFloors) << ',' << standardDeviation(v,&Metrics::stops) << ','
            << standardDeviation(v,&Metrics::utilization) << ',' << standardDeviation(v,&Metrics::peakWaiting) << ','
            << standardDeviation(v,[](const Metrics& m) { return m.waitingAtEnd + m.ridingAtEnd; }) << ','
            << standardDeviation(v,&Metrics::dispatchMicros) << ',' << standardDeviation(v,&Metrics::runtimeMillis) << '\n';
    }
    auto manifest = outputFile(dir / "manifest.txt");
    manifest << "ElevatorSimulation paired experiments\n"
             << "Runs: " << rows.size() << "\nSummary rows: " << grouped.size()
             << "\nTest seeds: 101.." << 100+seedCount << "\nCalibration seeds: 1.." << calibrationSeeds
             << "\nBase horizon (s): " << horizon << "\nFloor travel (s): " << base.travelSeconds
             << "\nDoor dwell (s): " << base.doorSeconds << "\nMax drain (s): " << base.maxDrain
             << "\nCalibration-selected alpha: " << chosenAlpha
             << "\nMain benchmark: alpha=1.0 fixed in advance; E08 holdout reports every alpha."
             << "\nDispatch timestamps are measured in the current environment and are not deterministic."
             << "\nE01 is covered by the separate unit test executable.\n";
    std::cout << "Finished " << rows.size() << " runs. Calibration-selected alpha=" << chosenAlpha << '\n';
    std::cout << "Results: " << dir.string() << "\n";
}

} // namespace elevsim
