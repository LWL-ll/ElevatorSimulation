#pragma once

#include <cstdint>
#include <deque>
#include <iosfwd>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace elevsim {

enum class Direction { Down = -1, Idle = 0, Up = 1 };
enum class Phase { Ready, Moving, Door };
enum class Traffic { UpPeak, DownPeak, Mixed, Interfloor };
enum class PassengerState { Waiting, Riding, Completed };

std::string name(Direction d);
std::string name(Phase p);
std::string name(Traffic t);
Traffic parseTraffic(const std::string& s);

struct Config {
    int floors = 10;
    int cars = 3;
    int capacity = 8;
    int travelSeconds = 3;
    int doorSeconds = 4;
    int horizon = 1800;
    int maxDrain = 7200;
    double arrivalRate = 8.0;  // passengers/minute
    double alpha = 1.0;
    Traffic traffic = Traffic::Mixed;
    std::uint32_t seed = 101;
    void validate() const;
};

struct HallKey {
    int floor = 1;
    Direction direction = Direction::Up;
    bool operator<(const HallKey& rhs) const;
    bool operator==(const HallKey& rhs) const;
};

struct Arrival {
    int time = 0;
    int origin = 1;
    int destination = 2;
};

struct Passenger {
    int id = 0;
    Arrival request;
    PassengerState state = PassengerState::Waiting;
    int boardedAt = -1;
    int exitedAt = -1;
    int assignedCar = -1;
};

struct HallCall {
    HallKey key;
    std::deque<int> waiting;  // indices into passenger vector
    int assignedCar = -1;
};

struct CarSnapshot {
    int id = 0;
    int floor = 1;
    int nextFloor = 1;
    int capacity = 8;
    Direction direction = Direction::Idle;
    Phase phase = Phase::Ready;
    int remaining = 0;
    std::vector<int> destinations;
    std::vector<HallKey> calls;
    bool hasCapacity() const;
};

struct Action {
    enum class Type { Idle, Move, Service };
    Type type = Type::Idle;
    Direction travel = Direction::Idle;
    std::optional<HallKey> pickup;
};

// Direction-aware LOOK policy. The physical simulator and predictor share it.
Action chooseAction(const CarSnapshot& car);

class RoutePredictor {
public:
    explicit RoutePredictor(const Config& config);
    std::map<HallKey, int> predict(CarSnapshot car,
                                   std::optional<HallKey> additional = std::nullopt) const;
private:
    int travelSeconds_;
    int doorSeconds_;
};

class DispatchStrategy {
public:
    virtual ~DispatchStrategy() = default;
    virtual void reset() {}
    virtual int select(const HallKey& call, const std::vector<CarSnapshot>& cars,
                       const RoutePredictor& predictor) = 0;
    virtual std::string label() const = 0;
};

class RoundRobinStrategy final : public DispatchStrategy {
public:
    void reset() override { cursor_ = 0; }
    int select(const HallKey&, const std::vector<CarSnapshot>&, const RoutePredictor&) override;
    std::string label() const override;
private:
    std::size_t cursor_ = 0;
};

class NearestCarStrategy final : public DispatchStrategy {
public:
    int select(const HallKey&, const std::vector<CarSnapshot>&, const RoutePredictor&) override;
    std::string label() const override;
};

class ETAStrategy final : public DispatchStrategy {
public:
    int select(const HallKey&, const std::vector<CarSnapshot>&, const RoutePredictor&) override;
    std::string label() const override;
};

class DelayAwareETAStrategy final : public DispatchStrategy {
public:
    explicit DelayAwareETAStrategy(double alpha);
    int select(const HallKey&, const std::vector<CarSnapshot>&, const RoutePredictor&) override;
    std::string label() const override;
private:
    double alpha_;
};

std::unique_ptr<DispatchStrategy> makeStrategy(const std::string& strategy, double alpha);

class TrafficGenerator {
public:
    static std::vector<Arrival> generate(const Config& config);
};

class Elevator {
public:
    Elevator(int id, int capacity);
    CarSnapshot snapshot(int now, const std::map<HallKey, HallCall>& calls,
                         const std::vector<Passenger>& passengers) const;
    void settle(int now);
    int id() const { return id_; }
    int floor() const { return floor_; }
    int nextFloor() const { return nextFloor_; }
    int remaining(int now) const;
    Direction direction() const { return direction_; }
    Phase phase() const { return phase_; }
    int capacity() const { return capacity_; }
    int load() const { return static_cast<int>(onboard_.size()); }
    int distance() const { return distance_; }
    int stops() const { return stops_; }
    int dropCount(const std::vector<Passenger>& passengers) const;
    void move(Direction direction, int now, int travelSeconds);
    void openDoor(Direction direction, int now, int doorSeconds);
    void idle();
    void board(int passengerIndex);
    std::vector<int> unload(const std::vector<Passenger>& passengers);
private:
    int id_;
    int capacity_;
    int floor_ = 1;
    int nextFloor_ = 1;
    int readyAt_ = 0;
    Direction direction_ = Direction::Idle;
    Phase phase_ = Phase::Ready;
    std::vector<int> onboard_;
    int distance_ = 0;
    int stops_ = 0;
};

class Building {
public:
    explicit Building(const Config& config);
    std::vector<Elevator>& elevators() { return elevators_; }
    const std::vector<Elevator>& elevators() const { return elevators_; }
    std::map<HallKey, HallCall>& calls() { return calls_; }
    const std::map<HallKey, HallCall>& calls() const { return calls_; }
    void enqueue(int passengerIndex, const Passenger& passenger);
private:
    std::vector<Elevator> elevators_;
    std::map<HallKey, HallCall> calls_;
};

struct Metrics {
    int generated = 0;
    int boarded = 0;
    int completed = 0;
    int completedByHorizon = 0;
    int waitingAtEnd = 0;
    int ridingAtEnd = 0;
    int simSeconds = 0;
    int distanceFloors = 0;
    int stops = 0;
    int dispatchAttempts = 0;
    int peakWaiting = 0;
    double averageWait = 0;
    double averageRide = 0;
    double p95Wait = 0;
    double maxWait = 0;
    double longWaitRate = 0;   // boarded passengers waiting > 60 s
    double completionRate = 0; // completed by generation horizon / arrivals
    double utilization = 0;    // occupied seat-seconds / available seat-seconds
    double dispatchMicros = 0; // mean time per dispatch attempt
    double runtimeMillis = 0;
};

struct SimulationResult {
    Metrics metrics;
    std::vector<Passenger> passengers;
};

class Simulator {
public:
    Simulator(Config config, std::unique_ptr<DispatchStrategy> strategy);
    SimulationResult run(std::vector<Arrival> arrivals, std::ostream* trace = nullptr);
private:
    Config config_;
    std::unique_ptr<DispatchStrategy> strategy_;
};

void exportPassengers(std::ostream& output, const std::vector<Passenger>& passengers);
void printSummary(std::ostream& output, const Config& config, const std::string& strategy,
                  const Metrics& metrics);
void runExperiments(const std::string& outputDirectory, int seedCount, int horizon);

} // namespace elevsim
