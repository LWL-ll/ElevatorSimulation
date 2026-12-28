#include "elevsim/sim.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>

namespace {
void help() {
    std::cout << "ElevatorSimulation (C++17)\n\n"
      "elevator_sim run [--strategy rr|nc|eta|delay] [--traffic up|down|mixed|interfloor]\n"
      "  [--floors 10] [--cars 3] [--capacity 8] [--rate 8] [--horizon 1800]\n"
      "  [--travel 3] [--door 4] [--max-drain 7200] [--seed 101] [--alpha 1]\n"
      "  [--trace results/trace.csv] [--passengers results/passengers.csv]\n"
      "elevator_sim experiments [--out results] [--seeds 10] [--horizon 1800]\n"
      "elevator_sim --help\n";
}
std::ofstream openOutput(const std::string& filename) {
    std::filesystem::path path(filename);
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path);
    if (!out) throw std::runtime_error("Cannot write " + filename);
    return out;
}
int toInt(const std::string& s) {
    std::size_t n = 0; int v = std::stoi(s, &n);
    if (n != s.size()) throw std::invalid_argument("Invalid integer: " + s);
    return v;
}
double toDouble(const std::string& s) {
    std::size_t n = 0; double v = std::stod(s, &n);
    if (n != s.size()) throw std::invalid_argument("Invalid number: " + s);
    return v;
}
}

int main(int argc, char** argv) {
    try {
        std::string command = argc < 2 ? "run" : argv[1];
        if (command == "--help" || command == "-h") { help(); return 0; }
        if (command != "run" && command != "experiments") throw std::invalid_argument("Unknown command: " + command);
        std::map<std::string,std::string> args;
        const std::set<std::string> validRun{"strategy","traffic","floors","cars","capacity","rate","horizon", "travel", "door", "max-drain", "seed", "alpha", "trace", "passengers"};
        const std::set<std::string> validExperiments{"out","seeds","horizon"};
        const auto& valid = command == "run" ? validRun : validExperiments;
        for (int i = 2; i < argc; i += 2) {
            std::string key = argv[i];
            if (key.rfind("--",0) != 0 || i+1 >= argc || !valid.count(key.substr(2))) throw std::invalid_argument("Invalid option: " + key);
            if (!args.emplace(key.substr(2),argv[i+1]).second) throw std::invalid_argument("Repeated option: " + key);
        }
        auto value = [&](const std::string& key, const std::string& fallback) {
            auto it = args.find(key); return it == args.end() ? fallback : it->second;
        };
        if (command == "experiments") {
            elevsim::runExperiments(value("out", "results"), toInt(value("seeds", "10")), toInt(value("horizon", "1800")));
        } else {
            elevsim::Config c;
            c.floors = toInt(value("floors","10")); c.cars = toInt(value("cars","3"));
            c.capacity = toInt(value("capacity","8")); c.arrivalRate = toDouble(value("rate","8"));
            c.horizon = toInt(value("horizon","1800")); c.travelSeconds = toInt(value("travel","3"));
            c.doorSeconds = toInt(value("door","4")); c.maxDrain = toInt(value("max-drain","7200"));
            int seed = toInt(value("seed","101")); if (seed < 0) throw std::invalid_argument("Seed must be nonnegative");
            c.seed = static_cast<unsigned>(seed); c.alpha = toDouble(value("alpha","1"));
            c.traffic = elevsim::parseTraffic(value("traffic","mixed"));
            c.validate();
            std::string strategy = value("strategy","delay");
            elevsim::Simulator sim(c,elevsim::makeStrategy(strategy,c.alpha));
            std::ofstream trace;
            if (args.count("trace")) trace = openOutput(args.at("trace"));
            auto result = sim.run(elevsim::TrafficGenerator::generate(c), trace.is_open() ? &trace : nullptr);
            if (args.count("passengers")) {
                auto out = openOutput(args.at("passengers")); elevsim::exportPassengers(out,result.passengers);
            }
            elevsim::printSummary(std::cout,c,strategy,result.metrics);
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << '\n';
        return 1;
    }
}
