#include "presets.hpp"
#include "physics.hpp"
#include "simulation.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <stdexcept>
#include <utility>

namespace nbody {
namespace {
constexpr double tau = 6.283185307179586;

double sample(std::mt19937& engine)
{
    return engine() / 4294967296.0;
}

Vec3 sample_spawn(std::mt19937& engine, const SpawnSettings& spawn)
{
    const auto center = spawn.center.value_or(Vec3{});
    if (!spawn.radius) {
        return {center.x + (2 * sample(engine) - 1), center.y + (2 * sample(engine) - 1),
                center.z + (2 * sample(engine) - 1)};
    }
    const double z = 2 * sample(engine) - 1;
    const double angle = tau * sample(engine);
    const double distance = *spawn.radius * std::cbrt(sample(engine));
    const double xy = std::sqrt(1 - z * z);
    return {center.x + distance * xy * std::cos(angle),
            center.y + distance * xy * std::sin(angle), center.z + distance * z};
}

std::vector<Particle> make_random_system(std::size_t count, std::uint32_t seed,
                                         const SpawnSettings& spawn)
{
    std::mt19937 engine(seed);
    std::vector<Particle> particles;
    particles.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        particles.push_back({1.0 / static_cast<double>(count), sample_spawn(engine, spawn),
                             {0.2 * (sample(engine) - 0.5), 0.2 * (sample(engine) - 0.5),
                              0.2 * (sample(engine) - 0.5)}});
    }
    return particles;
}

void apply_spawn_velocities(std::vector<Particle>& particles, std::uint32_t seed,
                            const SpawnSettings& spawn)
{
    const bool radial = spawn.velocity_mode == VelocityMode::radial;
    const double expansion = spawn.expansion_rate.value_or(radial ? 1 : 0);
    const double noise = spawn.velocity_noise.value_or(0);
    if (!radial && expansion == 0 && noise == 0) {
        return;
    }

    // Keep noise draws independent of the existing position, velocity, and radius streams.
    std::mt19937 engine(seed ^ 0xc2b2ae35u);
    const auto center = spawn.center.value_or(Vec3{});
    for (auto& particle : particles) {
        if (radial) {
            particle.velocity = {};
        }
        if (expansion != 0) {
            particle.velocity += (particle.position - center) * expansion;
        }
        if (noise != 0) {
            const double z = 2 * sample(engine) - 1;
            const double angle = tau * sample(engine);
            const double xy = std::sqrt(1 - z * z);
            particle.velocity += Vec3{xy * std::cos(angle), xy * std::sin(angle), z} * noise;
        }
        const auto& velocity = particle.velocity;
        if (!std::isfinite(velocity.x) || !std::isfinite(velocity.y) || !std::isfinite(velocity.z)) {
            throw std::invalid_argument("generated initial velocity is out of range");
        }
    }
}

void center_system(std::vector<Particle>& particles, bool center_positions = true)
{
    Vec3 position{}, velocity{};
    double mass = 0;
    for (const auto& p : particles) {
        if (center_positions) {
            position += p.position * p.mass;
        }
        velocity += p.velocity * p.mass;
        mass += p.mass;
    }
    for (auto& p : particles) {
        if (center_positions) {
            p.position = p.position - position * (1 / mass);
        }
        p.velocity = p.velocity - velocity * (1 / mass);
    }
}

std::vector<Particle> make_disk(std::size_t count, std::mt19937& engine, bool solar)
{
    const double central_mass = solar ? 1 : 3;
    const double disk_mass = solar ? 0.003 : 0.3;
    std::vector<Particle> particles{{central_mass, {}, {}}};
    particles.reserve(count);
    for (std::size_t i = 1; i < count; ++i) {
        const double fraction = static_cast<double>(i - 1) / (count - 1);
        const double radius = solar ? 0.35 + 1.65 * fraction : std::sqrt(0.16 + 8.84 * sample(engine));
        const double angle = tau * sample(engine);
        const double tilt = (sample(engine) - 0.5) * (solar ? 0.22 : 0.12);
        const double c = std::cos(angle), s = std::sin(angle);
        const double speed = radius * std::sqrt(gravitational_constant * central_mass /
            std::pow(radius * radius + softening * softening, 1.5));
        particles.push_back({disk_mass / (count - 1),
            {radius * c, radius * s * std::cos(tilt), radius * s * std::sin(tilt)},
            {-speed * s, speed * c * std::cos(tilt), speed * c * std::sin(tilt)}});
    }
    center_system(particles);
    return particles;
}

std::vector<Particle> make_collision(std::size_t count, std::mt19937& engine)
{
    std::vector<Particle> particles;
    particles.reserve(count);
    for (int side : {-1, 1}) {
        const auto cluster_count = side == -1 ? count / 2 : count - count / 2;
        for (std::size_t i = 0; i < cluster_count; ++i) {
            const double z = 2 * sample(engine) - 1;
            const double angle = tau * sample(engine);
            const double radius = 0.65 * std::cbrt(sample(engine));
            const double xy = std::sqrt(1 - z * z);
            const double x = radius * xy * std::cos(angle);
            const double y = radius * xy * std::sin(angle);
            particles.push_back({1.0 / cluster_count,
                {side * 1.7 + x, side * 0.25 + y, radius * z},
                {-side * 0.55 - 0.45 * y, 0.45 * x, 0.12 * (sample(engine) - 0.5)}});
        }
    }
    center_system(particles);
    return particles;
}
}

std::vector<Particle> make_random_system(std::size_t count, std::uint32_t seed)
{
    return make_random_system(count, seed, {});
}

Mode parse_mode(std::string_view name)
{
    if (name == "two-body") return Mode::two_body;
    if (name == "random") return Mode::random;
    if (name == "solar-system") return Mode::solar_system;
    if (name == "galaxy") return Mode::galaxy;
    if (name == "collision") return Mode::collision;
    if (name == "three-body") return Mode::three_body;
    if (name == "custom") return Mode::custom;
    throw std::invalid_argument("mode must be two-body, random, solar-system, galaxy, collision, three-body, or custom");
}

std::size_t default_particle_count(Mode mode)
{
    switch (mode) {
    case Mode::two_body: return 2;
    case Mode::three_body: return 3;
    case Mode::solar_system: return 9;
    case Mode::custom: return 0;
    default: return 100;
    }
}

void validate_particle_count(Mode mode, std::size_t count)
{
    if (mode == Mode::custom) {
        if (count == 0) {
            throw std::invalid_argument("custom mode requires at least one [particle] section");
        }
        return;
    }
    if (mode == Mode::three_body && count != 3) {
        throw std::invalid_argument("particles must be 3 in three-body mode");
    }
    if (count == 0 || (mode == Mode::two_body && count != 2)) {
        throw std::invalid_argument("particles must be positive and must be 2 in two-body mode");
    }
    if (count < 2 && mode != Mode::random) {
        throw std::invalid_argument("particles must be at least 2 in solar-system, galaxy, and collision modes");
    }
}

static std::vector<Particle> make_preset(Mode mode, std::size_t count, std::uint32_t seed,
                                         const SpawnSettings& spawn)
{
    std::mt19937 engine(seed);
    switch (mode) {
    case Mode::two_body: return make_two_body();
    case Mode::random: return make_random_system(count, seed, spawn);
    case Mode::solar_system: return make_disk(count, engine, true);
    case Mode::galaxy: return make_disk(count, engine, false);
    case Mode::collision: return make_collision(count, engine);
    case Mode::custom: throw std::invalid_argument("custom mode requires manually defined particles");
    case Mode::three_body:
        // Perturbed figure-eight starting configuration with nonzero Z components.
        return {{1, {-0.97000436, 0.2306151, 0.1345122}, {0.466203685, 0.3710279, 0.2129754}},
                {1, {0.97000436, -0.198, -0.099}, {0.466203685, 0.376, 0.201}},
                {1, {0, -0.0326151, -0.0355122}, {-0.93240737, -0.7470279, -0.4139754}}};
    }
    throw std::invalid_argument("Unknown mode");
}

static std::vector<Particle> make_base_initial_conditions(Mode mode, std::size_t count,
                                                         std::uint32_t seed, RadiusSettings radii,
                                                         const SpawnSettings& spawn)
{
    validate_particle_count(mode, count);
    auto particles = make_preset(mode, count, seed, spawn);
    const bool disk = mode == Mode::solar_system || mode == Mode::galaxy;
    const bool fixed = radii.min_radius == radii.max_radius ||
                       mode == Mode::two_body || mode == Mode::three_body;
    if (disk) {
        particles.front().radius = radii.central_radius;
    }
    std::mt19937 engine(seed ^ 0x9e3779b9u);
    const auto apply_radii = [&](std::size_t first, std::size_t end) {
        if (fixed) {
            for (auto i = first; i < end; ++i) {
                particles[i].radius = (radii.min_radius + radii.max_radius) / 2;
            }
            return;
        }
        double total_mass = 0;
        double total_volume = 0;
        for (auto i = first; i < end; ++i) {
            auto& particle = particles[i];
            particle.radius = radii.min_radius + (radii.max_radius - radii.min_radius) * sample(engine);
            total_mass += particle.mass;
            total_volume += particle.radius * particle.radius * particle.radius;
        }
        for (auto i = first; i < end; ++i) {
            auto& particle = particles[i];
            particle.mass = total_mass * (particle.radius * particle.radius * particle.radius / total_volume);
        }
    };
    if (mode == Mode::collision) {
        apply_radii(0, count / 2);
        apply_radii(count / 2, count);
    } else {
        apply_radii(disk ? 1 : 0, count);
    }
    if (!fixed) {
        const bool explicit_spawn = mode == Mode::random && (spawn.radius || spawn.center);
        center_system(particles, !explicit_spawn);
    }
    return particles;
}

std::vector<Particle> make_initial_conditions(Mode mode, std::size_t count, std::uint32_t seed,
                                              RadiusSettings radii, SpawnSettings spawn)
{
    auto particles = make_base_initial_conditions(mode, count, seed, radii, spawn);
    if (mode == Mode::random) {
        apply_spawn_velocities(particles, seed, spawn);
    }
    return particles;
}

std::vector<Particle> make_mixed_initial_conditions(Mode mode, std::size_t count, std::uint32_t seed,
                                                   RadiusSettings radii,
                                                   const std::vector<Particle>& manual, SpawnSettings spawn)
{
    auto generated = make_base_initial_conditions(mode, count, seed, radii, spawn);
    if (mode == Mode::random) {
        std::mt19937 engine(seed ^ 0x85ebca6bu);
        for (auto& particle : generated) {
            const auto overlaps = [&particle](const Particle& body) {
                const Vec3 offset = particle.position - body.position;
                const double clearance = particle.radius + body.radius;
                return dot(offset, offset) < clearance * clearance;
            };
            for (int attempt = 0; std::any_of(manual.begin(), manual.end(), overlaps); ++attempt) {
                if (attempt == 1024) {
                    throw std::invalid_argument("cannot place a random particle outside manual bodies after 1024 retries");
                }
                particle.position = sample_spawn(engine, spawn);
            }
        }
        apply_spawn_velocities(generated, seed, spawn);
    } else {
        // Each pair forbids an interval of X translations where its spheres overlap.
        std::vector<std::pair<double, double>> forbidden;
        bool overlaps_at_start = false;
        for (const auto& particle : generated) {
            for (const auto& body : manual) {
                const Vec3 offset = body.position - particle.position;
                const double clearance = particle.radius + body.radius;
                const double remaining = clearance * clearance - offset.y * offset.y - offset.z * offset.z;
                if (remaining > 0) {
                    const double half_width = std::sqrt(remaining);
                    const double left = offset.x - half_width;
                    const double right = offset.x + half_width;
                    if (right > 0) {
                        forbidden.emplace_back(left, right);
                        overlaps_at_start |= left < 0;
                    }
                }
            }
        }
        if (overlaps_at_start) {
            std::sort(forbidden.begin(), forbidden.end());
            double shift = 0;
            for (const auto& interval : forbidden) {
                if (interval.first > shift) {
                    break;
                }
                if (interval.second >= shift) {
                    // Leave room for rounding when adding the shift to positions.
                    shift = interval.second + 16 * std::numeric_limits<double>::epsilon() *
                        (1 + std::abs(interval.second));
                }
            }
            for (auto& particle : generated) {
                particle.position.x += shift;
            }
        }
    }
    generated.insert(generated.end(), manual.begin(), manual.end());
    return generated;
}

void scale_initial_conditions(std::vector<Particle>& particles, double scale)
{
    if (scale == 1) {
        return;
    }
    const double mass_scale = scale * scale * scale;
    const double scaled_softening = softening * scale;
    if (!(scale > 0) || !std::isnormal(mass_scale) ||
        !std::isnormal(scaled_softening * scaled_softening * scaled_softening)) {
        throw std::invalid_argument("spatial_scale is outside the supported numeric range");
    }
    const auto finite = [](Vec3 value) {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    };
    for (auto& particle : particles) {
        particle.position = particle.position * scale;
        particle.velocity = particle.velocity * scale;
        particle.radius *= scale;
        particle.mass *= mass_scale;
        if (!finite(particle.position) || !finite(particle.velocity) ||
            !std::isfinite(particle.radius) || particle.radius <= 0 ||
            !std::isfinite(particle.mass) || particle.mass <= 0) {
            throw std::invalid_argument("spatial_scale produces an out-of-range particle");
        }
    }
}
}
