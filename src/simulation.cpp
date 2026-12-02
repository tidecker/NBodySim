#include "simulation.hpp"

#include "physics.hpp"

#include <cmath>
#include <utility>

namespace nbody {

std::vector<Particle> make_two_body()
{
    // Unit masses separated by one unit, orbiting their common center of mass.
    const double speed = std::sqrt(0.5 * gravitational_constant /
                                   std::pow(1 + softening * softening, 1.5));
    return {{1, {-0.5, 0, 0}, {0, -speed, 0}},
            {1, {0.5, 0, 0}, {0, speed, 0}}};
}

Simulation::Simulation(std::vector<Particle> particles, CollisionSettings collisions, double softening_length)
    : particles_(std::move(particles)), collisions_(collisions), next_id_(particles_.size()),
      softening_length_(softening_length)
{
    for (std::size_t id = 0; id < particles_.size(); ++id) {
        particles_[id].id = id;
        if (particles_[id].fixed) {
            particles_[id].velocity = {};
        }
    }
    compute_accelerations(particles_, softening_length_);
}

void Simulation::advance(double dt)
{
    const double half_step = 0.5 * dt;
    for (auto& particle : particles_) {
        if (particle.fixed) {
            continue;
        }
        particle.velocity += particle.acceleration * half_step;
        particle.position += particle.velocity * dt;
    }
    if (collisions_.enabled) {
        const auto step = resolve_collisions(particles_, collisions_, next_id_);
        counts_.collisions += step.collisions;
        counts_.merges += step.merges;
    }
    compute_accelerations(particles_, softening_length_);
    for (auto& particle : particles_) {
        if (!particle.fixed) {
            particle.velocity += particle.acceleration * half_step;
        }
    }
}

} // namespace nbody
