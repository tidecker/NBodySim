#pragma once

#include "particle.hpp"
#include "execution.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <vector>

namespace nbody {

inline constexpr double gravitational_constant = 1.0;
inline constexpr double softening = 0.01;

void compute_accelerations(std::vector<Particle>& particles, double softening_length = softening);

inline std::uint64_t gravitational_pairs(std::uint64_t n)
{
    return n < 2 ? 0 : n % 2 == 0 ? (n / 2) * (n - 1) : n * ((n - 1) / 2);
}

struct ThreadForceMetrics {
    std::vector<std::uint64_t> pairs;
    std::chrono::steady_clock::duration reduction{};
};

class CudaForceCalculator;

class ForceCalculator {
public:
    explicit ForceCalculator(ExecutionSettings execution, bool measure = false);
    ~ForceCalculator();
    int compute(std::vector<Particle>& particles, double softening_length);
    int thread_limit() const { return thread_limit_; }
    std::uint64_t distributed_pairs() const { return distributed_pairs_; }
    const ThreadForceMetrics& thread_metrics() const { return thread_metrics_; }

private:
    int compute_distributed(std::vector<Particle>& particles, double softening_length);
    void prepare_scratch(int threads, std::size_t particles);
    Vec3 reduce_particle(std::size_t index, int threads) const;

    int thread_limit_ = 1;
    bool measure_;
    std::vector<std::vector<Vec3>> scratch_;
    MpiContext* mpi_ = nullptr;
    std::unique_ptr<CudaForceCalculator> cuda_;
    std::vector<double> partial_acceleration_;
    std::uint64_t distributed_pairs_ = 0;
    ThreadForceMetrics thread_metrics_;
};

} // namespace nbody
