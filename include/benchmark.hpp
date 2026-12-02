#pragma once

#include "config.hpp"
#include "mpi_context.hpp"
#include "simulation.hpp"

namespace nbody {

struct RunMetrics {
    std::size_t initial_particles = 0;
    std::size_t final_particles = 0;
    CollisionCounts contacts;
    SimulationMetrics phases;
    SimulationMetrics::Duration calculation{};
    SimulationMetrics::Duration writing{};
    SimulationMetrics::Duration execution{};
    std::optional<std::uint64_t> peak_memory_bytes;
    int mpi_processes = 1;
    MpiTraffic mpi;
    std::vector<RankSample> ranks;
};

std::optional<std::uint64_t> peak_process_memory();
void print_metrics(const RunMetrics& metrics, const CommandLine& command);
void check_benchmark_path(const std::filesystem::path& path);
void append_benchmark(const RunMetrics& metrics, const CommandLine& command,
                      const Config& config, std::string_view name);

} // namespace nbody
