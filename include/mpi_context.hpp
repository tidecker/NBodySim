#pragma once

#include "particle.hpp"

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace nbody {

struct MpiTraffic {
    std::chrono::steady_clock::duration communication{};
    std::chrono::steady_clock::duration synchronization{};
    std::uint64_t collective_calls = 0;
    std::uint64_t logical_bytes = 0;
};

struct RankSample {
    std::uint64_t pairs;
    std::uint64_t peak_memory_bytes; // Zero when unavailable.
    double calculation_seconds;
    double communication_seconds;
    double synchronization_seconds;
    int threads;
    double reduction_seconds;
    std::vector<std::uint64_t> thread_pairs;
};

// Owns the MPI session when explicitly selected. No MPI headers leak into core callers.
class MpiContext {
public:
    MpiContext() = default;
    ~MpiContext();
    MpiContext(const MpiContext&) = delete;
    MpiContext& operator=(const MpiContext&) = delete;

    void start(int& argc, char**& argv);
    static bool available();
    void abort() const noexcept;
    bool active() const { return active_; }
    bool is_root() const { return rank_ == 0; }
    int rank() const { return rank_; }
    int size() const { return size_; }

    void broadcast_config(std::string& text);
    void broadcast_particles(std::vector<Particle>& particles, bool changed = true);
    void sum_accelerations(std::vector<double>& acceleration);
    void begin_run(bool measure);
    void end_run();
    const MpiTraffic& traffic() const { return traffic_; }
    std::vector<RankSample> gather(const RankSample& local) const;

private:
    using Clock = std::chrono::steady_clock;
    void barrier();
    void record(Clock::time_point start, std::uint64_t bytes);

    bool active_ = false;
    bool measure_ = false;
    int rank_ = 0;
    int size_ = 1;
    MpiTraffic traffic_;
    std::vector<double> values_;
    std::vector<std::uint64_t> metadata_;
};

} // namespace nbody
