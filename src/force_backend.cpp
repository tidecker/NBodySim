#include "physics.hpp"
#include "mpi_context.hpp"

#ifdef NBODY_HAS_CUDA
#include "cuda_force.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <stdexcept>

#ifdef NBODY_HAS_OPENMP
#include <omp.h>
#endif

namespace nbody {
namespace {
using Clock = std::chrono::steady_clock;

Vec3 pair_field(const Particle& a, const Particle& b, double softening_squared)
{
    const Vec3 offset = b.position - a.position;
    const double distance_squared = dot(offset, offset) + softening_squared;
    return offset * (gravitational_constant / (distance_squared * std::sqrt(distance_squared)));
}

struct PairRange {
    std::uint64_t begin;
    std::uint64_t count;
};

PairRange split_pairs(PairRange range, std::uint64_t worker, std::uint64_t workers)
{
    const auto base = range.count / workers;
    const auto extra = range.count % workers;
    return {range.begin + worker * base + std::min(worker, extra), base + (worker < extra)};
}

template<typename Add>
void accumulate_range(const std::vector<Particle>& particles, double softening_squared,
                      PairRange range, Add add)
{
    if (range.count == 0) {
        return;
    }
    const auto n = static_cast<std::uint64_t>(particles.size());
    const auto total = gravitational_pairs(n);
    const auto first_pair = [=](std::uint64_t row) {
        return total - gravitational_pairs(n - row);
    };
    // A partition can start or end inside a triangular row.
    std::uint64_t row = 0;
    auto upper = n - 1;
    while (upper - row > 1) {
        const auto middle = row + (upper - row) / 2;
        if (first_pair(middle) <= range.begin) {
            row = middle;
        } else {
            upper = middle;
        }
    }
    auto j = row + 1 + range.begin - first_pair(row);
    while (range.count != 0) {
        const auto width = std::min(range.count, n - j);
        const auto end = j + width;
        const auto& a = particles[row];
        for (; j < end; ++j) {
            const auto& b = particles[j];
            const auto field = pair_field(a, b, softening_squared);
            if (!a.fixed) {
                add(row, field * b.mass);
            }
            if (!b.fixed) {
                add(j, field * -a.mass);
            }
        }
        range.count -= width;
        j = ++row + 1;
    }
}
} // namespace

bool openmp_available()
{
#ifdef NBODY_HAS_OPENMP
    return true;
#else
    return false;
#endif
}

#ifndef NBODY_HAS_CUDA
class CudaForceCalculator {};

void require_cuda_device()
{
    throw std::invalid_argument("CUDA backend unavailable. Build with NBODY_ENABLE_CUDA=ON");
}
#endif

ForceCalculator::ForceCalculator(ExecutionSettings execution, bool measure) : measure_(measure)
{
    if (execution.backend == Backend::cuda) {
        require_cuda_device();
#ifdef NBODY_HAS_CUDA
        cuda_ = std::make_unique<CudaForceCalculator>();
#endif
    }
    if (uses_mpi(execution.backend)) {
        if (!execution.mpi || !execution.mpi->active()) {
            throw std::invalid_argument("MPI force calculation requires an active MPI session");
        }
        mpi_ = execution.mpi;
    }
    if (uses_openmp(execution.backend)) {
#ifdef NBODY_HAS_OPENMP
        thread_limit_ = execution.threads > 0 ? execution.threads : omp_get_max_threads();
#else
        throw std::invalid_argument("OpenMP backend unavailable. Build with NBODY_ENABLE_OPENMP=ON");
#endif
    }
}

ForceCalculator::~ForceCalculator() = default;

void ForceCalculator::prepare_scratch(int threads, std::size_t particles)
{
    if (scratch_.size() < static_cast<std::size_t>(threads)) {
        scratch_.resize(threads);
    }
    for (int thread = 0; thread < threads; ++thread) {
        if (scratch_[thread].size() < particles) {
            scratch_[thread].resize(particles);
        }
    }
}

Vec3 ForceCalculator::reduce_particle(std::size_t index, int threads) const
{
    Vec3 sum{};
    for (int thread = 0; thread < threads; ++thread) {
        sum += scratch_[thread][index];
    }
    return sum;
}

int ForceCalculator::compute(std::vector<Particle>& particles, double softening_length)
{
    if (mpi_ && particles.size() > 1 && (mpi_->size() > 1 || thread_limit_ > 1)) {
        return compute_distributed(particles, softening_length);
    }
#ifdef NBODY_HAS_OPENMP
    const auto n = particles.size();
    if (thread_limit_ > 1 && n > 2) {
        const int requested = static_cast<int>(std::min<std::size_t>(thread_limit_, n - 1));
        prepare_scratch(requested, n);
        const double softening_squared = softening_length * softening_length;
        const auto count = static_cast<std::ptrdiff_t>(n);
        int used = 1;
        Clock::time_point reduction_start{};
#pragma omp parallel num_threads(requested)
        {
            const int thread = omp_get_thread_num();
            const int team = omp_get_num_threads();
            if (thread == 0) {
                used = team;
            }
            auto& local = scratch_[thread];
            std::fill_n(local.begin(), n, Vec3{});
            // Early rows contain more pairs. Cyclic assignment spreads them across workers.
#pragma omp for schedule(static, 1)
            for (std::ptrdiff_t i = 0; i < count - 1; ++i) {
                const auto& a = particles[i];
                for (auto j = i + 1; j < count; ++j) {
                    const auto& b = particles[j];
                    const Vec3 field = pair_field(a, b, softening_squared);
                    if (!a.fixed) {
                        local[i] += field * b.mass;
                    }
                    if (!b.fixed) {
                        local[j] += field * -a.mass;
                    }
                }
            }
            // The preceding barrier completes all local sums before this ordered reduction.
            if (thread == 0 && measure_) {
                reduction_start = Clock::now();
            }
#pragma omp for schedule(static) nowait
            for (std::ptrdiff_t i = 0; i < count; ++i) {
                particles[i].acceleration = reduce_particle(i, team);
            }
        }
        if (measure_) {
            thread_metrics_.reduction += Clock::now() - reduction_start;
            if (thread_metrics_.pairs.size() < static_cast<std::size_t>(used)) {
                thread_metrics_.pairs.resize(used);
            }
            for (std::size_t thread = 0; thread < static_cast<std::size_t>(used); ++thread) {
                const auto rows = static_cast<std::uint64_t>((n - 2 - thread) / used + 1);
                thread_metrics_.pairs[thread] += rows * (n - 1 - thread) -
                    used * gravitational_pairs(rows);
            }
        }
        return used;
    }
#endif
#ifdef NBODY_HAS_CUDA
    if (cuda_) {
        cuda_->compute(particles, softening_length);
    } else
#endif
    {
        compute_accelerations(particles, softening_length);
    }
    if (mpi_ || measure_) {
        distributed_pairs_ = gravitational_pairs(particles.size());
    }
    if (measure_) {
        if (thread_metrics_.pairs.empty()) {
            thread_metrics_.pairs.resize(1);
        }
        thread_metrics_.pairs[0] += distributed_pairs_;
    }
    return 1;
}

int ForceCalculator::compute_distributed(std::vector<Particle>& particles, double softening_length)
{
    const auto n = particles.size();
    const auto range = split_pairs({0, gravitational_pairs(n)}, mpi_->rank(), mpi_->size());
    distributed_pairs_ = range.count;
    const double softening_squared = softening_length * softening_length;
    int used = 1;
#ifdef NBODY_HAS_OPENMP
    if (thread_limit_ > 1 && range.count > 1) {
        const int requested = static_cast<int>(std::min<std::uint64_t>(thread_limit_, range.count));
        prepare_scratch(requested, n);
        partial_acceleration_.resize(3 * n);
        const auto count = static_cast<std::ptrdiff_t>(n);
        Clock::time_point reduction_start{};
#pragma omp parallel num_threads(requested)
        {
            const int thread = omp_get_thread_num();
            const int team = omp_get_num_threads();
            if (thread == 0) {
                used = team;
            }
            auto& local = scratch_[thread];
            std::fill_n(local.begin(), n, Vec3{});
            accumulate_range(particles, softening_squared, split_pairs(range, thread, team),
                             [&](std::size_t i, Vec3 contribution) { local[i] += contribution; });
#pragma omp barrier
            if (thread == 0 && measure_) {
                reduction_start = Clock::now();
            }
#pragma omp for schedule(static) nowait
            for (std::ptrdiff_t i = 0; i < count; ++i) {
                const auto sum = reduce_particle(i, team);
                auto* out = partial_acceleration_.data() + 3 * i;
                out[0] = sum.x;
                out[1] = sum.y;
                out[2] = sum.z;
            }
        }
        if (measure_) {
            thread_metrics_.reduction += Clock::now() - reduction_start;
        }
    } else
#endif
    {
        partial_acceleration_.assign(3 * n, 0.0);
        accumulate_range(particles, softening_squared, range, [&](std::size_t i, Vec3 contribution) {
            auto* out = partial_acceleration_.data() + 3 * i;
            out[0] += contribution.x;
            out[1] += contribution.y;
            out[2] += contribution.z;
        });
    }
    // Only the initializing thread calls MPI, after the OpenMP team has joined.
    if (mpi_->size() > 1) {
        mpi_->sum_accelerations(partial_acceleration_);
    }
    if (measure_) {
        if (thread_metrics_.pairs.size() < static_cast<std::size_t>(used)) {
            thread_metrics_.pairs.resize(used);
        }
        for (int thread = 0; thread < used; ++thread) {
            thread_metrics_.pairs[thread] += split_pairs(range, thread, used).count;
        }
    }
    for (std::size_t i = 0; i < particles.size(); ++i) {
        const auto* sum = partial_acceleration_.data() + 3 * i;
        particles[i].acceleration = {sum[0], sum[1], sum[2]};
    }
    return used;
}

} // namespace nbody
