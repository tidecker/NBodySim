#include "presets.hpp"
#include "simulation.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace nbody;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool close(double a, double b)
{
    return std::abs(a - b) <= 2e-11 * std::max({1.0, std::abs(a), std::abs(b)});
}

bool close(Vec3 a, Vec3 b)
{
    return close(a.x, b.x) && close(a.y, b.y) && close(a.z, b.z);
}

void compare(const Simulation& serial, const Simulation& parallel)
{
    const auto& a = serial.particles();
    const auto& b = parallel.particles();
    require(a.size() == b.size(), "Different final particle counts");
    for (std::size_t i = 0; i < a.size(); ++i) {
        require(a[i].id == b[i].id && a[i].fixed == b[i].fixed && a[i].color == b[i].color &&
            close(a[i].mass, b[i].mass) && close(a[i].radius, b[i].radius) &&
            close(a[i].position, b[i].position) && close(a[i].velocity, b[i].velocity) &&
            close(a[i].acceleration, b[i].acceleration), "Different OpenMP particle state");
    }
    const auto first = serial.collision_counts();
    const auto second = parallel.collision_counts();
    require(first.collisions == second.collisions && first.merges == second.merges &&
        first.checks == second.checks, "Different collision counts");
    require(serial.metrics().force_calls == parallel.metrics().force_calls &&
        serial.metrics().pair_evaluations == parallel.metrics().pair_evaluations, "Different force work");
}

void check_random(std::size_t count, int threads, int steps)
{
    auto particles = make_initial_conditions(Mode::random, count, 391);
    particles[0].fixed = true;
    particles[0].mass *= 3;
    Simulation serial(particles, {}, softening, {}, true);
    Simulation parallel(particles, {}, softening, {Backend::openmp, threads}, true);
    compare(serial, parallel);
    for (int i = 0; i < steps; ++i) {
        serial.advance(0.001);
        parallel.advance(0.001);
        compare(serial, parallel);
    }
    const auto& metrics = parallel.metrics();
    const int expected = std::max(1, std::min(threads, static_cast<int>(count) - 1));
    require(metrics.actual_threads == expected, "Unexpected OpenMP team size");
    require(metrics.force_calls == static_cast<unsigned>(steps + 1) &&
        metrics.pair_evaluations == (steps + 1) * count * (count - 1) / 2, "Wrong analytic pair count");
    require(parallel.collision_counts().checks == 0, "Counted disabled collisions");
    const auto& fixed = parallel.particles()[0];
    require(close(fixed.position, particles.front().position) && close(fixed.velocity, {}) &&
        close(fixed.acceleration, {}), "OpenMP moved a fixed particle");
}

void check_collisions(CollisionType type, bool fixed)
{
    const std::vector<Particle> particles{
        {1, {0, 0, 0}, {}, {}, 0.2, 0, fixed, {{255, 0, 0}}},
        {1, {4, 0, 0}, {}, {}, 0.2, 0, true},
        {1, {0.1, 0, 0}, {-0.1, 0, 0}, {}, 0.2},
        {1, {8, 0, 0}, {}, {}, 0.2},
    };
    const CollisionSettings collisions{true, type, 0.6};
    Simulation serial(particles, collisions, softening, {}, true);
    Simulation parallel(particles, collisions, softening, {Backend::openmp, 3}, true);
    for (int i = 0; i < 4; ++i) {
        serial.advance(0.0001);
        parallel.advance(0.0001);
        compare(serial, parallel);
    }
    require(parallel.collision_counts().collisions > 0, "Collision fixture did not make contact");
    if (type == CollisionType::merge) {
        require(parallel.collision_counts().merges == 1 && parallel.particles().size() == 3 &&
            parallel.metrics().pair_evaluations == 6 + 4 * 3, "Merge changed IDs or work counts");
        const auto& merged = fixed ? parallel.particles().front() : parallel.particles().back();
        require(merged.id == (fixed ? 0u : 4u) && merged.mass == 2 && merged.color == particles[0].color,
            "Merged particle did not retain expected identity and color");
    }
}
} // namespace

int main()
{
    try {
        for (const auto count : {1, 2, 3, 17, 97}) {
            for (const auto threads : {1, 2, 3, 8}) {
                check_random(count, threads, 8);
            }
        }
        check_random(4096, 3, 1); // Also exercise parallel integration.
        check_collisions(CollisionType::elastic, true);
        check_collisions(CollisionType::inelastic, false);
        check_collisions(CollisionType::merge, false);
        check_collisions(CollisionType::merge, true);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
