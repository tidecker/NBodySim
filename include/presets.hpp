#pragma once
#include "particle.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace nbody {
enum class Mode { two_body, random, solar_system, galaxy, collision, three_body, custom };
enum class VelocityMode { random, radial };

struct RadiusSettings {
    double min_radius = 0.02;
    double max_radius = 0.02;
    double central_radius = 0.07;
};
struct SpawnSettings {
    std::optional<double> radius;
    std::optional<Vec3> center;
    std::optional<VelocityMode> velocity_mode;
    std::optional<double> expansion_rate;
    std::optional<double> velocity_noise;
};
Mode parse_mode(std::string_view name);
std::size_t default_particle_count(Mode mode);
void validate_particle_count(Mode mode, std::size_t count);
std::vector<Particle> make_initial_conditions(Mode mode, std::size_t count, std::uint32_t seed,
                                              RadiusSettings radii = {}, SpawnSettings spawn = {});
std::vector<Particle> make_mixed_initial_conditions(Mode mode, std::size_t count, std::uint32_t seed,
                                                   RadiusSettings radii,
                                                   const std::vector<Particle>& manual,
                                                   SpawnSettings spawn = {});
void scale_initial_conditions(std::vector<Particle>& particles, double scale);
}
