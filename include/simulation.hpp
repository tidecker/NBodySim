#pragma once

#include "collisions.hpp"
#include "physics.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace nbody {

std::vector<Particle> make_two_body();
std::vector<Particle> make_random_system(std::size_t count, std::uint32_t seed);

struct SimulationMetrics {
    using Duration = std::chrono::steady_clock::duration;
    Duration initialization{};
    Duration gravity{};
    Duration integration{};
    Duration collision_processing{};
    std::uint64_t force_calls = 0;
    std::uint64_t pair_evaluations = 0;
    std::uint64_t local_pair_evaluations = 0;
    int actual_threads = 1;
};

class Simulation {
public:
    explicit Simulation(std::vector<Particle> particles, CollisionSettings collisions = {},
                        double softening_length = softening, ExecutionSettings execution = {},
                        bool measure = false);
    void advance(double dt);
    const std::vector<Particle>& particles() const { return particles_; }
    CollisionCounts collision_counts() const { return counts_; }
    const SimulationMetrics& metrics() const { return metrics_; }
    const ThreadForceMetrics& thread_metrics() const { return forces_.thread_metrics(); }

private:
    void calculate_forces();

    std::vector<Particle> particles_;
    CollisionSettings collisions_;
    std::size_t next_id_;
    CollisionCounts counts_;
    double softening_length_;
    ForceCalculator forces_;
    MpiContext* mpi_;
    bool measure_;
    SimulationMetrics metrics_;
};

} // namespace nbody
