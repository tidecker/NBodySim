#include "presets.hpp"
#include "simulation.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {

using namespace nbody;

bool finite(Vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool equal(Vec3 a, Vec3 b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

void check_preset(Mode mode, std::size_t count, bool seeded)
{
    const auto first = make_initial_conditions(mode, count, 42);
    const auto repeat = make_initial_conditions(mode, count, 42);
    const auto different = make_initial_conditions(mode, count, 17);
    if (first.size() != count || repeat.size() != count || different.size() != count) {
        throw std::runtime_error("Wrong preset particle count");
    }
    bool seed_changes_positions = false;
    bool has_depth = false;
    Vec3 momentum{};
    for (std::size_t i = 0; i < count; ++i) {
        const auto& p = first[i];
        if (!(p.mass > 0) || !std::isfinite(p.mass) || !finite(p.position) || !finite(p.velocity)) {
            throw std::runtime_error("Invalid preset mass, position or velocity");
        }
        if (p.mass != repeat[i].mass || !equal(p.position, repeat[i].position) ||
            !equal(p.velocity, repeat[i].velocity)) {
            throw std::runtime_error("Fixed seed did not reproduce the preset");
        }
        seed_changes_positions |= !equal(p.position, different[i].position);
        has_depth |= p.position.z != 0 && p.velocity.z != 0;
        momentum += p.velocity * p.mass;
    }
    if (seed_changes_positions != seeded || !has_depth || std::sqrt(dot(momentum, momentum)) > 1e-12) {
        throw std::runtime_error("Unexpected seed behavior, depth or total momentum");
    }
    if ((mode == Mode::solar_system || mode == Mode::galaxy) && first[0].mass <= first[1].mass) {
        throw std::runtime_error("Missing dominant central body");
    }
    if (mode == Mode::collision && !(first.front().velocity.x > 0 && first.back().velocity.x < 0)) {
        throw std::runtime_error("Clusters are not approaching");
    }
    Simulation simulation(first);
    simulation.advance(0.001);
    for (const auto& p : simulation.particles()) {
        if (!finite(p.position) || !finite(p.velocity) || !finite(p.acceleration)) {
            throw std::runtime_error("Nonfinite state after integration");
        }
    }
}

void check_invalid_count(Mode mode, std::size_t count)
{
    try {
        make_initial_conditions(mode, count, 42);
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Invalid count was accepted");
}

void check_mixed(Mode mode, std::size_t count)
{
    const auto preset = make_initial_conditions(mode, count, 42);
    Particle anchor{5, preset.front().position, {}, {}, 0.3, 0, true, {{12, 34, 56}}};
    Particle mover{0.02, {0, 4, 0}, {0, 0, 1}, {}, 0.04, 0, false, {{255, 140, 0}}};
    const auto combined = make_mixed_initial_conditions(mode, count, 42, {}, {anchor, mover});
    const auto repeat = make_mixed_initial_conditions(mode, count, 42, {}, {anchor, mover});
    if (combined.size() != count + 2) {
        throw std::runtime_error("Manual particles changed the generated count");
    }
    for (std::size_t i = 0; i < count; ++i) {
        const auto& p = combined[i];
        const auto separation = p.position - anchor.position;
        const double clearance = p.radius + anchor.radius;
        if (dot(separation, separation) < clearance * clearance ||
            !equal(p.position, repeat[i].position) || !equal(p.velocity, preset[i].velocity) ||
            p.mass != preset[i].mass || p.radius != preset[i].radius || p.color || p.fixed) {
            throw std::runtime_error("Mixed preset placement or generated properties are incorrect");
        }
    }
    const auto& fixed = combined[count];
    const auto& movable = combined[count + 1];
    if (!equal(fixed.position, anchor.position) || fixed.mass != anchor.mass ||
        fixed.radius != anchor.radius || fixed.color != anchor.color || !fixed.fixed ||
        !equal(movable.position, mover.position) || !equal(movable.velocity, mover.velocity) ||
        movable.mass != mover.mass || movable.radius != mover.radius || movable.color != mover.color ||
        movable.fixed) {
        throw std::runtime_error("Mixed initialization changed manual properties");
    }
    Simulation baseline(preset);
    Simulation simulation(combined);
    if (equal(simulation.particles().front().acceleration, baseline.particles().front().acceleration) ||
        dot(simulation.particles().back().acceleration, simulation.particles().back().acceleration) == 0) {
        throw std::runtime_error("Mixed particles did not participate in gravity");
    }
    simulation.advance(0.001);
    if (simulation.particles()[count].id != count ||
        !equal(simulation.particles()[count].position, anchor.position)) {
        throw std::runtime_error("Mixed integration moved a fixed manual particle");
    }
}

void check_spawn_region()
{
    const SpawnSettings spawn{2, Vec3{4, -2, 7}};
    const Particle anchor{1, *spawn.center, {}, {}, 0.35, 0, true};
    const RadiusSettings radii{0.02, 0.08, 0.07};
    const auto mixed = make_mixed_initial_conditions(Mode::random, 500, 42, radii, {anchor}, spawn);
    const auto repeat = make_mixed_initial_conditions(Mode::random, 500, 42, radii, {anchor}, spawn);
    for (std::size_t i = 0; i + 1 < mixed.size(); ++i) {
        const auto offset = mixed[i].position - *spawn.center;
        const auto distance = std::sqrt(dot(offset, offset));
        if (distance > *spawn.radius || distance < anchor.radius + mixed[i].radius ||
            !equal(mixed[i].position, repeat[i].position)) {
            throw std::runtime_error("Seeded mixed particles escaped or overlapped inside the spawn sphere");
        }
    }
    const auto cube = make_initial_conditions(Mode::random, 10, 42);
    const auto shifted = make_initial_conditions(Mode::random, 10, 42, {}, {std::nullopt, spawn.center});
    for (std::size_t i = 0; i < cube.size(); ++i) {
        auto expected = *spawn.center;
        expected += cube[i].position;
        if (!equal(shifted[i].position, expected) ||
            !equal(cube[i].velocity, shifted[i].velocity)) {
            throw std::runtime_error("spawn_center changed the legacy random distribution or velocities");
        }
    }
}

void check_spawn_velocities()
{
    SpawnSettings spawn{2, Vec3{4, -2, 7}};
    const RadiusSettings radii{0.02, 0.08, 0.07};
    const Particle anchor{1, *spawn.center, {1, 2, 3}, {}, 1, 0, true};
    const auto generate = [&] {
        return make_mixed_initial_conditions(Mode::random, 64, 42, radii, {anchor}, spawn);
    };
    const auto legacy = generate();
    spawn.velocity_mode = VelocityMode::random;
    const auto explicit_random = generate();
    spawn.velocity_mode = VelocityMode::radial;
    spawn.expansion_rate = 0.5;
    const auto radial = generate();
    spawn.velocity_noise = 0.125;
    const auto noisy = generate();
    const auto repeated = generate();
    auto scaled = noisy;
    scale_initial_conditions(scaled, 4);
    const auto original = make_initial_conditions(Mode::random, 64, 42, radii, spawn);
    bool retried = false;
    for (std::size_t i = 0; i + 1 < radial.size(); ++i) {
        const auto expected = (legacy[i].position - *spawn.center) * 0.5;
        const auto noise = noisy[i].velocity - radial[i].velocity;
        retried |= !equal(original[i].position, radial[i].position);
        if (!equal(explicit_random[i].velocity, legacy[i].velocity) ||
            !equal(noisy[i].position, legacy[i].position) ||
            noisy[i].mass != legacy[i].mass || noisy[i].radius != legacy[i].radius ||
            !equal(radial[i].velocity, expected) ||
            std::abs(std::sqrt(dot(noise, noise)) - 0.125) > 1e-14 ||
            !equal(noisy[i].velocity, repeated[i].velocity) ||
            !equal(scaled[i].velocity, noisy[i].velocity * 4)) {
            throw std::runtime_error("Generated velocities did not preserve seeded properties or follow spawn settings");
        }
    }
    if (!retried || !equal(noisy.back().velocity, anchor.velocity)) {
        throw std::runtime_error("Mixed velocity test did not retry spawning or changed a manual velocity");
    }
}

} // namespace

int main()
{
    try {
        check_preset(Mode::solar_system, 9, true);
        check_preset(Mode::galaxy, 256, true);
        check_preset(Mode::collision, 101, true);
        check_preset(Mode::three_body, 3, false);
        check_mixed(Mode::random, 20);
        check_mixed(Mode::solar_system, 9);
        check_mixed(Mode::galaxy, 16);
        check_mixed(Mode::collision, 21);
        check_spawn_region();
        check_spawn_velocities();
        check_invalid_count(Mode::solar_system, 1);
        check_invalid_count(Mode::galaxy, 1);
        check_invalid_count(Mode::collision, 1);
        check_invalid_count(Mode::three_body, 4);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
