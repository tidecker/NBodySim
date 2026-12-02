#pragma once

#include "collisions.hpp"
#include "physics.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace nbody {

std::vector<Particle> make_two_body();
std::vector<Particle> make_random_system(std::size_t count, std::uint32_t seed);

class Simulation {
public:
    explicit Simulation(std::vector<Particle> particles, CollisionSettings collisions = {},
                        double softening_length = softening);
    void advance(double dt);
    const std::vector<Particle>& particles() const { return particles_; }
    CollisionCounts collision_counts() const { return counts_; }

private:
    std::vector<Particle> particles_;
    CollisionSettings collisions_;
    std::size_t next_id_;
    CollisionCounts counts_;
    double softening_length_;
};

} // namespace nbody
