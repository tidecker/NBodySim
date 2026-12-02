#include "simulation.hpp"

#include "physics.hpp"
#include "mpi_context.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#ifdef NBODY_HAS_OPENMP
#include <omp.h>
#endif

namespace nbody {
namespace {
using Clock = std::chrono::steady_clock;

template<typename Action>
int integrate(std::vector<Particle>& particles, int threads, Action action)
{
#ifdef NBODY_HAS_OPENMP
    if (threads > 1 && particles.size() >= 4096) {
        const auto count = static_cast<std::ptrdiff_t>(particles.size());
        const auto requested = static_cast<int>(std::min<std::size_t>(threads, particles.size()));
        int used = 1;
#pragma omp parallel num_threads(requested)
        {
            if (omp_get_thread_num() == 0) {
                used = omp_get_num_threads();
            }
#pragma omp for schedule(static)
            for (std::ptrdiff_t i = 0; i < count; ++i) {
                action(particles[i]);
            }
        }
        return used;
    }
#else
    (void)threads;
#endif
    for (auto& particle : particles) {
        action(particle);
    }
    return 1;
}
} // namespace

std::vector<Particle> make_two_body()
{
    // Unit masses separated by one unit, orbiting their common center of mass.
    const double speed = std::sqrt(0.5 * gravitational_constant /
                                   std::pow(1 + softening * softening, 1.5));
    return {{1, {-0.5, 0, 0}, {0, -speed, 0}},
            {1, {0.5, 0, 0}, {0, speed, 0}}};
}

Simulation::Simulation(std::vector<Particle> particles, CollisionSettings collisions,
                       double softening_length, ExecutionSettings execution, bool measure)
    : particles_(std::move(particles)), collisions_(collisions), next_id_(particles_.size()),
      softening_length_(softening_length), forces_(execution, measure),
      mpi_(uses_mpi(execution.backend) ? execution.mpi : nullptr), measure_(measure)
{
    const auto start = measure_ ? Clock::now() : Clock::time_point{};
    for (std::size_t id = 0; id < particles_.size(); ++id) {
        particles_[id].id = id;
        if (particles_[id].fixed) {
            particles_[id].velocity = {};
        }
    }
    if (measure_) {
        metrics_.initialization = Clock::now() - start;
    }
    calculate_forces();
}

void Simulation::calculate_forces()
{
    const auto start = measure_ ? Clock::now() : Clock::time_point{};
    const auto threads = forces_.compute(particles_, softening_length_);
    if (measure_) {
        metrics_.gravity += Clock::now() - start;
        metrics_.actual_threads = std::max(metrics_.actual_threads, threads);
        ++metrics_.force_calls;
        const auto pairs = gravitational_pairs(particles_.size());
        metrics_.pair_evaluations += pairs;
        metrics_.local_pair_evaluations += mpi_ ? forces_.distributed_pairs() : pairs;
    }
}

void Simulation::advance(double dt)
{
    const double half_step = 0.5 * dt;
    const auto update = [&](auto action) {
        const auto start = measure_ ? Clock::now() : Clock::time_point{};
        const auto threads = integrate(particles_, forces_.thread_limit(), action);
        if (measure_) {
            metrics_.integration += Clock::now() - start;
            metrics_.actual_threads = std::max(metrics_.actual_threads, threads);
        }
    };
    update([=](Particle& particle) {
        if (!particle.fixed) {
            particle.velocity += particle.acceleration * half_step;
            particle.position += particle.velocity * dt;
        }
    });
    if (collisions_.enabled) {
        CollisionCounts step;
        if (!mpi_ || mpi_->is_root()) {
            const auto start = measure_ ? Clock::now() : Clock::time_point{};
            step = resolve_collisions(particles_, collisions_, next_id_, measure_);
            if (measure_) {
                metrics_.collision_processing += Clock::now() - start;
            }
            counts_.checks += step.checks;
            counts_.collisions += step.collisions;
            counts_.merges += step.merges;
        }
        if (mpi_) {
            mpi_->broadcast_particles(particles_, step.collisions != 0);
        }
    }
    calculate_forces();
    update([=](Particle& particle) {
        if (!particle.fixed) {
            particle.velocity += particle.acceleration * half_step;
        }
    });
}

} // namespace nbody
