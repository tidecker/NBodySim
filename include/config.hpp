#pragma once

#include "presets.hpp"
#include "collisions.hpp"
#include "execution.hpp"
#include "view_settings.hpp"
#include "trajectory.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace nbody {

struct Config {
    Mode mode = Mode::two_body;
    bool progress = true;
    std::size_t particles = 2;
    double dt = 0.001;
    std::size_t steps = 1000;
    std::uint32_t seed = 42;
    CollisionSettings collisions;
    RadiusSettings radii;
    SpawnSettings spawn;
    double spatial_scale = 1;
    std::optional<std::array<unsigned, 3>> random_color;
    std::filesystem::path output_dir = "output";
    OutputFormat output_format = OutputFormat::both;
    std::size_t output_interval = 10;
    std::vector<Particle> manual_particles;
};

struct CommandLine {
    Config simulation;
    ExecutionSettings execution;
    std::optional<std::filesystem::path> config_path;
    std::optional<std::filesystem::path> benchmark_csv;
    bool help = false;
    bool detailed_metrics = false;
    bool benchmark = false;
    bool trajectory = true;
};

CommandLine parse_command_line(int argc, char* argv[]);

struct NamedSimulation {
    std::string name;
    Config config;
    std::optional<ViewSettings> view;
};

std::vector<NamedSimulation> load_batch(const std::filesystem::path& path);
std::vector<NamedSimulation> parse_batch(std::istream& input, const std::filesystem::path& path);

inline constexpr char usage[] =
    "Usage: nbody_sim [--mode MODE] [--particles N] [--dt DT]\n"
    "                 [--steps N] [--seed N] [--output-dir PATH] [--progress true|false] [--help]\n"
    "                 [--collisions true|false] [--collision-type elastic|inelastic|merge]\n"
    "                 [--restitution E] [--min-radius R] [--max-radius R] [--central-radius R]\n"
    "                 [--spawn-radius R] [--spawn-center X,Y,Z] [--spatial-scale S]\n"
    "                 [--output-format csv|binary|both] [--output-interval N]\n"
    "       nbody_sim --config simulations.txt [execution options]\n"
    "Execution options for either form:\n"
    "  --backend serial|openmp|mpi|hybrid|cuda [--threads N (OpenMP and hybrid)]\n"
    "  --metrics --benchmark --no-trajectory --benchmark-csv PATH\n"
    "Modes: two-body, random, solar-system, galaxy, collision, three-body\n"
    "Use [particle] sections in a batch configuration to add manual particles.\n";

} // namespace nbody
