#include "elevsim/sim.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <limits>
#include <numeric>
#include <ostream>
#include <random>
#include <stdexcept>
#include <tuple>

namespace elevsim {
namespace {
Direction opposite(Direction d) {
    return d == Direction::Up ? Direction::Down : d == Direction::Down ? Direction::Up : Direction::Idle;
}
Direction directionTo(int from, int to) {
    return to > from ? Direction::Up : to < from ? Direction::Down : Direction::Idle;
}
bool contains(const std::vector<HallKey>& calls, const HallKey& key) {
    return std::find(calls.begin(), calls.end(), key) != calls.end();
}
double mean(const std::vector<int>& numbers) {
    return numbers.empty() ? 0.0 : std::accumulate(numbers.begin(), numbers.end(), 0.0) / numbers.size();
}
}

std::string name(Direction d) {
    return d == Direction::Up ? "UP" : d == Direction::Down ? "DOWN" : "IDLE";
}
std::string name(Phase p) {
    return p == Phase::Moving ? "MOVING" : p == Phase::Door ? "DOOR" : "READY";
}
std::string name(Traffic t) {
    switch (t) {
        case Traffic::UpPeak: return "up";
        case Traffic::DownPeak: return "down";
        case Traffic::Interfloor: return "interfloor";
        default: return "mixed";
    }
}
Traffic parseTraffic(const std::string& s) {
    if (s == "up") return Traffic::UpPeak;
    if (s == "down") return Traffic::DownPeak;
    if (s == "mixed") return Traffic::Mixed;
    if (s == "interfloor") return Traffic::Interfloor;
    throw std::invalid_argument("Unknown traffic: " + s);
}
void Config::validate() const {
    if (floors < 2 || floors > 100 || cars < 1 || cars > 30 || capacity < 1 || capacity > 100 ||
        travelSeconds < 1 || travelSeconds > 60 || doorSeconds < 1 || doorSeconds > 120 ||
        horizon < 1 || horizon > 86400 || maxDrain < 1 || maxDrain > 86400 ||
        !std::isfinite(arrivalRate) || arrivalRate < 0 || arrivalRate > 600 ||
        !std::isfinite(alpha) || alpha < 0 || alpha > 20) {
        throw std::invalid_argument("Invalid simulation configuration");
    }
}
bool HallKey::operator<(const HallKey& rhs) const {
    return std::tie(floor, direction) < std::tie(rhs.floor, rhs.direction);
}
bool HallKey::operator==(const HallKey& rhs) const {
    return floor == rhs.floor && direction == rhs.direction;
}
bool CarSnapshot::hasCapacity() const {
    const auto drops = phase == Phase::Ready ? std::count(destinations.begin(), destinations.end(), floor) : 0;
    return destinations.size() - static_cast<std::size_t>(drops) < static_cast<std::size_t>(capacity);
}

Action chooseAction(const CarSnapshot& car) {
    const int drops = static_cast<int>(std::count(car.destinations.begin(), car.destinations.end(), car.floor));
    const int loadAfterDrop = static_cast<int>(car.destinations.size()) - drops;
    auto ahead = [&](Direction d) {
        auto isAhead = [&](int floor) { return directionTo(car.floor, floor) == d; };
        return std::any_of(car.destinations.begin(), car.destinations.end(), isAhead) ||
               std::any_of(car.calls.begin(), car.calls.end(), [&](const HallKey& h) { return isAhead(h.floor); });
    };
    auto here = [&](Direction d) { return contains(car.calls, HallKey{car.floor, d}); };

    // Pickups only in the service direction, or after reversing at the end of a sweep.
    std::optional<HallKey> pickup;
    if (loadAfterDrop < car.capacity) {
        if (car.direction == Direction::Idle) {
            if (here(Direction::Up)) pickup = HallKey{car.floor, Direction::Up};
            else if (here(Direction::Down)) pickup = HallKey{car.floor, Direction::Down};
        } else if (here(car.direction)) {
            pickup = HallKey{car.floor, car.direction};
        } else if (loadAfterDrop == 0 && !ahead(car.direction) && here(opposite(car.direction))) {
            pickup = HallKey{car.floor, opposite(car.direction)};
        }
    }
    if (drops > 0 || pickup) {
        return {Action::Type::Service, pickup ? pickup->direction : car.direction, pickup};
    }

    if (car.direction != Direction::Idle) {
        if (ahead(car.direction)) return {Action::Type::Move, car.direction, std::nullopt};
        if (ahead(opposite(car.direction))) {
            // All passengers in a correctly simulated car travel in one direction.
            if (loadAfterDrop != 0) throw std::logic_error("Would reverse with passengers aboard");
            return {Action::Type::Move, opposite(car.direction), std::nullopt};
        }
    } else {
        int best = std::numeric_limits<int>::max();
        int target = car.floor;
        auto consider = [&](int f) {
            int distance = std::abs(f - car.floor);
            if (distance > 0 && (distance < best || (distance == best && f < target))) {
                best = distance; target = f;
            }
        };
        for (int f : car.destinations) consider(f);
        for (const auto& h : car.calls) consider(h.floor);
        if (target != car.floor) return {Action::Type::Move, directionTo(car.floor, target), std::nullopt};
    }
    return {};
}

RoutePredictor::RoutePredictor(const Config& c) : travelSeconds_(c.travelSeconds), doorSeconds_(c.doorSeconds) {}

std::map<HallKey, int> RoutePredictor::predict(CarSnapshot car, std::optional<HallKey> additional) const {
    std::map<HallKey, int> arrivals;
    if (additional && !contains(car.calls, *additional)) car.calls.push_back(*additional);
    int elapsed = car.remaining;
    if (car.phase == Phase::Moving) car.floor = car.nextFloor;
    car.phase = Phase::Ready;
    // Forecast only known hall calls and onboard destinations. Waiting passengers' actual
    // destinations and future calls are deliberately not visible to the dispatcher.
    for (int guard = 0; !car.calls.empty() && guard < 20000; ++guard) {
        Action a = chooseAction(car);
        if (a.type == Action::Type::Idle) break;
        if (a.type == Action::Type::Move) {
            car.direction = a.travel;
            car.floor += static_cast<int>(a.travel);
            elapsed += travelSeconds_;
        } else {
            car.destinations.erase(std::remove(car.destinations.begin(), car.destinations.end(), car.floor),
                                   car.destinations.end());
            if (a.pickup) {
                arrivals[*a.pickup] = elapsed;
                car.calls.erase(std::remove(car.calls.begin(), car.calls.end(), *a.pickup), car.calls.end());
            }
            car.direction = a.travel;
            elapsed += doorSeconds_;
        }
    }
    return arrivals;
}

int RoundRobinStrategy::select(const HallKey&, const std::vector<CarSnapshot>& cars, const RoutePredictor&) {
    if (cars.empty()) return -1;
    for (std::size_t k = 0; k < cars.size(); ++k) {
        std::size_t i = (cursor_ + k) % cars.size();
        if (cars[i].hasCapacity()) {
            cursor_ = (i + 1) % cars.size();
            return cars[i].id;
        }
    }
    return -1;
}
std::string RoundRobinStrategy::label() const { return "rr"; }

int NearestCarStrategy::select(const HallKey& call, const std::vector<CarSnapshot>& cars, const RoutePredictor&) {
    int selected = -1;
    int best = std::numeric_limits<int>::max();
    for (const auto& car : cars) {
        if (!car.hasCapacity()) continue;
        int distance = std::abs(car.floor - call.floor);
        if (distance < best || (distance == best && car.id < selected)) {
            selected = car.id; best = distance;
        }
    }
    return selected;
}
std::string NearestCarStrategy::label() const { return "nc"; }

int ETAStrategy::select(const HallKey& call, const std::vector<CarSnapshot>& cars, const RoutePredictor& predictor) {
    int selected = -1;
    int best = std::numeric_limits<int>::max();
    for (const auto& car : cars) {
        if (!car.hasCapacity()) continue;
        auto times = predictor.predict(car, call);
        auto it = times.find(call);
        if (it == times.end()) continue;
        if (it->second < best || (it->second == best && car.id < selected)) {
            selected = car.id; best = it->second;
        }
    }
    return selected;
}
std::string ETAStrategy::label() const { return "eta"; }

DelayAwareETAStrategy::DelayAwareETAStrategy(double alpha) : alpha_(alpha) {
    if (!std::isfinite(alpha_) || alpha_ < 0) throw std::invalid_argument("Invalid alpha");
}
int DelayAwareETAStrategy::select(const HallKey& call, const std::vector<CarSnapshot>& cars,
                                  const RoutePredictor& predictor) {
    int selected = -1;
    double best = std::numeric_limits<double>::infinity();
    for (const auto& car : cars) {
        if (!car.hasCapacity()) continue;
        const auto after = predictor.predict(car, call);
        const auto hit = after.find(call);
        if (hit == after.end()) continue;
        double penalty = 0.0;
        bool reachable = true;
        if (alpha_ > 0) {
            const auto before = predictor.predict(car);
            for (const auto& pending : car.calls) {
                auto oldTime = before.find(pending), newTime = after.find(pending);
                if (oldTime == before.end() || newTime == after.end()) { reachable = false; break; }
                penalty += std::max(0, newTime->second - oldTime->second);
            }
        }
        if (!reachable) continue;
        double score = hit->second + alpha_ * penalty;
        if (score < best || (score == best && car.id < selected)) {
            selected = car.id; best = score;
        }
    }
    return selected;
}
std::string DelayAwareETAStrategy::label() const { return "delay"; }

std::unique_ptr<DispatchStrategy> makeStrategy(const std::string& s, double alpha) {
    if (s == "rr") return std::make_unique<RoundRobinStrategy>();
    if (s == "nc") return std::make_unique<NearestCarStrategy>();
    if (s == "eta") return std::make_unique<ETAStrategy>();
    if (s == "delay") return std::make_unique<DelayAwareETAStrategy>(alpha);
    throw std::invalid_argument("Unknown strategy: " + s);
}

std::vector<Arrival> TrafficGenerator::generate(const Config& config) {
    config.validate();
    if (config.arrivalRate == 0) return {};
    std::mt19937 rng(config.seed);
    std::poisson_distribution<int> poisson(config.arrivalRate / 60.0);
    std::uniform_real_distribution<double> uniform(0.0, 1.0);
    std::uniform_int_distribution<int> upper(2, config.floors);
    std::vector<Arrival> result;
    for (int t = 0; t < config.horizon; ++t) {
        int count = poisson(rng);
        for (int j = 0; j < count; ++j) {
            int origin = 1, destination = 2;
            double p = uniform(rng);
            double up = config.traffic == Traffic::UpPeak ? 0.8 : config.traffic == Traffic::Mixed ? 0.4 : 0.0;
            double down = config.traffic == Traffic::DownPeak ? 0.8 : config.traffic == Traffic::Mixed ? 0.4 : 0.0;
            if (p < up) {
                destination = upper(rng);
            } else if (p < up + down) {
                origin = upper(rng); destination = 1;
            } else if (config.floors > 2) {
                origin = upper(rng);
                do { destination = upper(rng); } while (destination == origin);
            } else if (uniform(rng) < 0.5) {
                origin = 2; destination = 1; // two-floor fallback for interfloor demand
            }
            result.push_back({t, origin, destination});
        }
    }
    return result;
}

Elevator::Elevator(int id, int capacity) : id_(id), capacity_(capacity) {}
int Elevator::remaining(int now) const { return phase_ == Phase::Ready ? 0 : std::max(0, readyAt_ - now); }
CarSnapshot Elevator::snapshot(int now, const std::map<HallKey, HallCall>& calls,
                               const std::vector<Passenger>& passengers) const {
    CarSnapshot s;
    s.id = id_; s.floor = floor_; s.nextFloor = nextFloor_; s.capacity = capacity_;
    s.direction = direction_; s.phase = phase_; s.remaining = remaining(now);
    for (int idx : onboard_) s.destinations.push_back(passengers.at(idx).request.destination);
    for (const auto& entry : calls) if (entry.second.assignedCar == id_) s.calls.push_back(entry.first);
    return s;
}
void Elevator::settle(int now) {
    if (phase_ == Phase::Ready || now < readyAt_) return;
    if (phase_ == Phase::Moving) { floor_ = nextFloor_; ++distance_; }
    phase_ = Phase::Ready;
}
int Elevator::dropCount(const std::vector<Passenger>& passengers) const {
    return static_cast<int>(std::count_if(onboard_.begin(), onboard_.end(), [&](int i) {
        return passengers.at(i).request.destination == floor_;
    }));
}
void Elevator::move(Direction d, int now, int travelSeconds) {
    if (phase_ != Phase::Ready || d == Direction::Idle) throw std::logic_error("Invalid move");
    direction_ = d; nextFloor_ = floor_ + static_cast<int>(d); phase_ = Phase::Moving;
    readyAt_ = now + travelSeconds;
}
void Elevator::openDoor(Direction d, int now, int doorSeconds) {
    if (phase_ != Phase::Ready) throw std::logic_error("Door while moving");
    direction_ = d; phase_ = Phase::Door; readyAt_ = now + doorSeconds; ++stops_;
}
void Elevator::idle() { direction_ = Direction::Idle; }
void Elevator::board(int passengerIndex) {
    if (load() >= capacity_ || phase_ != Phase::Ready) throw std::logic_error("Invalid boarding");
    onboard_.push_back(passengerIndex);
}
std::vector<int> Elevator::unload(const std::vector<Passenger>& passengers) {
    std::vector<int> dropped;
    auto pos = std::remove_if(onboard_.begin(), onboard_.end(), [&](int i) {
        if (passengers.at(i).request.destination != floor_) return false;
        dropped.push_back(i); return true;
    });
    onboard_.erase(pos, onboard_.end());
    return dropped;
}

Building::Building(const Config& config) {
    for (int i = 0; i < config.cars; ++i) elevators_.emplace_back(i, config.capacity);
}
void Building::enqueue(int idx, const Passenger& passenger) {
    HallKey key{passenger.request.origin, directionTo(passenger.request.origin, passenger.request.destination)};
    auto it = calls_.try_emplace(key, HallCall{key, {}, -1}).first;
    it->second.waiting.push_back(idx);
}

Simulator::Simulator(Config config, std::unique_ptr<DispatchStrategy> strategy)
    : config_(config), strategy_(std::move(strategy)) {
    config_.validate();
    if (!strategy_) throw std::invalid_argument("Strategy is required");
}

SimulationResult Simulator::run(std::vector<Arrival> arrivals, std::ostream* trace) {
    using Clock = std::chrono::steady_clock;
    const auto begin = Clock::now();
    strategy_->reset();
    std::stable_sort(arrivals.begin(), arrivals.end(), [](const Arrival& a, const Arrival& b) { return a.time < b.time; });
    for (const auto& a : arrivals) {
        if (a.time < 0 || a.time >= config_.horizon || a.origin < 1 || a.origin > config_.floors ||
            a.destination < 1 || a.destination > config_.floors || a.origin == a.destination) {
            throw std::invalid_argument("Invalid arrival record");
        }
    }
    SimulationResult result;
    auto& m = result.metrics;
    auto& passengers = result.passengers;
    passengers.reserve(arrivals.size());
    Building building(config_);
    RoutePredictor predictor(config_);
    std::size_t cursor = 0;
    int completed = 0;
    long long occupiedSeatSeconds = 0;
    double totalDispatchMicros = 0;
    if (trace) *trace << "time,car,floor,next_floor,direction,phase,remaining,load,waiting,completed\n";
    const int finalLimit = config_.horizon + config_.maxDrain;

    for (int now = 0; now < finalLimit; ++now) {
        auto& cars = building.elevators();
        auto& calls = building.calls();
        for (auto& car : cars) car.settle(now);
        // Arrivals are pre-generated, so all policies see exactly the same workload.
        while (cursor < arrivals.size() && arrivals[cursor].time == now) {
            int index = static_cast<int>(passengers.size());
            passengers.push_back(Passenger{index + 1, arrivals[cursor], PassengerState::Waiting, -1, -1, -1});
            building.enqueue(index, passengers.back());
            ++cursor;
        }

        // Pending calls are assigned oldest-first. A call retains its assignment until service
        // or a capacity miss; it is not continually reallocated.
        std::vector<HallKey> unassigned;
        for (const auto& pair : calls) if (pair.second.assignedCar < 0) unassigned.push_back(pair.first);
        std::sort(unassigned.begin(), unassigned.end(), [&](const HallKey& a, const HallKey& b) {
            int ta = passengers.at(calls.at(a).waiting.front()).request.time;
            int tb = passengers.at(calls.at(b).waiting.front()).request.time;
            return ta == tb ? a < b : ta < tb;
        });
        for (const auto& h : unassigned) {
            std::vector<CarSnapshot> snapshots;
            snapshots.reserve(cars.size());
            for (const auto& car : cars) snapshots.push_back(car.snapshot(now, calls, passengers));
            const auto dispatchStart = Clock::now();
            int picked = strategy_->select(h, snapshots, predictor);
            totalDispatchMicros += std::chrono::duration<double, std::micro>(Clock::now() - dispatchStart).count();
            ++m.dispatchAttempts;
            if (picked >= 0) {
                if (picked >= config_.cars || !snapshots.at(static_cast<std::size_t>(picked)).hasCapacity())
                    throw std::logic_error("Invalid strategy selection");
                calls.at(h).assignedCar = picked;
            }
        }

        for (auto& car : cars) {
            if (car.phase() != Phase::Ready) continue;
            // A full car passing an assigned matching call releases that call. A drop-off
            // at this floor may free space, so check remaining occupancy after unloading.
            if (car.direction() != Direction::Idle && car.load() - car.dropCount(passengers) >= car.capacity()) {
                auto it = calls.find({car.floor(), car.direction()});
                if (it != calls.end() && it->second.assignedCar == car.id()) it->second.assignedCar = -1;
            }
            const Action action = chooseAction(car.snapshot(now, calls, passengers));
            if (action.type == Action::Type::Idle) {
                if (car.load() != 0) throw std::logic_error("Idle with passengers aboard");
                car.idle();
            } else if (action.type == Action::Type::Move) {
                int next = car.floor() + static_cast<int>(action.travel);
                if (next < 1 || next > config_.floors) throw std::logic_error("Out of range movement");
                car.move(action.travel, now, config_.travelSeconds);
            } else {
                for (int index : car.unload(passengers)) {
                    auto& p = passengers.at(index);
                    if (p.state != PassengerState::Riding || p.assignedCar != car.id()) throw std::logic_error("Invalid unload");
                    p.exitedAt = now; p.state = PassengerState::Completed; ++completed;
                    if (now < config_.horizon) ++m.completedByHorizon;
                }
                if (action.pickup) {
                    auto it = calls.find(*action.pickup);
                    if (it == calls.end() || it->second.assignedCar != car.id()) throw std::logic_error("Invalid pickup");
                    auto& call = it->second;
                    while (!call.waiting.empty() && car.load() < car.capacity()) {
                        int index = call.waiting.front(); call.waiting.pop_front();
                        auto& p = passengers.at(index);
                        if (p.state != PassengerState::Waiting || p.request.origin != car.floor() ||
                            directionTo(p.request.origin, p.request.destination) != action.pickup->direction) {
                            throw std::logic_error("Invalid passenger boarding");
                        }
                        car.board(index); p.state = PassengerState::Riding; p.boardedAt = now; p.assignedCar = car.id();
                    }
                    if (call.waiting.empty()) calls.erase(it);
                    else call.assignedCar = -1;
                }
                car.openDoor(action.travel, now, config_.doorSeconds);
            }
        }

        int waiting = 0, onboard = 0;
        for (const auto& c : calls) waiting += static_cast<int>(c.second.waiting.size());
        for (const auto& car : cars) onboard += car.load();
        if (waiting + onboard + completed != static_cast<int>(passengers.size())) throw std::logic_error("Passenger conservation violated");
        m.peakWaiting = std::max(m.peakWaiting, waiting);
        occupiedSeatSeconds += onboard;
        m.simSeconds = now + 1;
        if (trace) {
            for (const auto& car : cars) {
                *trace << now << ',' << car.id()+1 << ',' << car.floor() << ',' << car.nextFloor() << ','
                       << name(car.direction()) << ',' << name(car.phase()) << ',' << car.remaining(now) << ','
                       << car.load() << ',' << waiting << ',' << completed << '\n';
            }
        }
        if (now >= config_.horizon - 1 && cursor == arrivals.size() && completed == static_cast<int>(arrivals.size())) break;
    }

    m.generated = static_cast<int>(passengers.size());
    m.completed = completed;
    std::vector<int> waits, rides;
    int longWaits = 0;
    for (const auto& p : passengers) {
        if (p.boardedAt >= 0) {
            int wait = p.boardedAt - p.request.time;
            waits.push_back(wait); if (wait > 60) ++longWaits;
        }
        if (p.exitedAt >= 0) rides.push_back(p.exitedAt - p.boardedAt);
        if (p.state == PassengerState::Waiting) ++m.waitingAtEnd;
        if (p.state == PassengerState::Riding) ++m.ridingAtEnd;
    }
    m.boarded = static_cast<int>(waits.size());
    m.averageWait = mean(waits); m.averageRide = mean(rides);
    if (!waits.empty()) {
        std::sort(waits.begin(), waits.end());
        m.maxWait = waits.back();
        m.p95Wait = waits[static_cast<std::size_t>(std::ceil(0.95 * waits.size())) - 1];
        m.longWaitRate = static_cast<double>(longWaits) / waits.size();
    }
    for (const auto& car : building.elevators()) { m.distanceFloors += car.distance(); m.stops += car.stops(); }
    m.completionRate = m.generated ? static_cast<double>(m.completedByHorizon) / m.generated : 1.0;
    m.utilization = m.simSeconds ? static_cast<double>(occupiedSeatSeconds) /
        (static_cast<double>(m.simSeconds) * config_.cars * config_.capacity) : 0.0;
    m.dispatchMicros = m.dispatchAttempts ? totalDispatchMicros / m.dispatchAttempts : 0.0;
    m.runtimeMillis = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
    return result;
}

void exportPassengers(std::ostream& output, const std::vector<Passenger>& passengers) {
    output << "id,arrival,origin,destination,car,board,exit,wait,ride,state\n";
    for (const auto& p : passengers) {
        output << p.id << ',' << p.request.time << ',' << p.request.origin << ',' << p.request.destination << ','
               << (p.assignedCar < 0 ? -1 : p.assignedCar + 1) << ',' << p.boardedAt << ',' << p.exitedAt << ','
               << (p.boardedAt < 0 ? -1 : p.boardedAt - p.request.time) << ','
               << (p.exitedAt < 0 ? -1 : p.exitedAt - p.boardedAt) << ','
               << (p.state == PassengerState::Waiting ? "waiting" : p.state == PassengerState::Riding ? "riding" : "completed") << '\n';
    }
}

void printSummary(std::ostream& out, const Config& c, const std::string& strategy, const Metrics& m) {
    out << std::fixed << std::setprecision(2)
        << "Elevator group simulation | " << strategy << " | " << name(c.traffic) << '\n'
        << "Floors=" << c.floors << " Cars=" << c.cars << " Capacity=" << c.capacity
        << " Demand=" << c.arrivalRate << " passengers/min Seed=" << c.seed << " Alpha=" << c.alpha << '\n'
        << "Generated=" << m.generated << " Boarded=" << m.boarded << " Completed=" << m.completed
        << " Unresolved=" << m.waitingAtEnd+m.ridingAtEnd << '\n'
        << "AWT=" << m.averageWait << " s  ART=" << m.averageRide << " s  P95 wait=" << m.p95Wait
        << " s  Max wait=" << m.maxWait << " s\n"
        << "Long(wait>60s)=" << 100*m.longWaitRate << "%  Completed by horizon=" << 100*m.completionRate << "%\n"
        << "Distance=" << m.distanceFloors << " floors  Stops=" << m.stops << " Seat utilization=" << 100*m.utilization << "%\n"
        << "Dispatch avg=" << m.dispatchMicros << " us  Runtime=" << m.runtimeMillis << " ms\n";
}

} // namespace elevsim
