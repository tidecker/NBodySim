#include "benchmark.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <memory>
#include <sstream>
#include <stdexcept>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <io.h>
#include <share.h>
#else
#include <sys/file.h>
#include <sys/resource.h>
#endif

namespace nbody {
namespace {
namespace fs = std::filesystem;
using Seconds = std::chrono::duration<double>;
constexpr char header[] =
    "schema_version,unix_time,configuration,simulation,mode,backend,requested_threads,actual_threads,"
    "seed,steps,dt,trajectory_enabled,output_format,output_interval,initial_particles,final_particles,"
    "initialization_s,gravity_s,integration_s,collision_processing_s,file_writing_s,simulation_s,"
    "execution_s,force_calls,pair_evaluations,interactions_per_s,collision_checks,collisions,merges,"
    "peak_process_memory_bytes,parameters,mpi_processes,mpi_communication_s,mpi_synchronization_s,"
    "mpi_collective_calls,mpi_logical_bytes,rank_pairs_min,rank_pairs_max,rank_pairs_avg,"
    "rank_calculation_s_min,rank_calculation_s_max,rank_calculation_s_avg,"
    "rank_pair_evaluations,rank_calculation_s,rank_peak_memory_bytes,total_workers,"
    "rank_actual_threads,thread_reduction_s,rank_thread_reduction_s,rank_thread_pair_evaluations\n";

struct RankSummary {
    std::uint64_t min_pairs;
    std::uint64_t max_pairs;
    double average_pairs = 0;
    double min_calculation;
    double max_calculation;
    double average_calculation = 0;
    double communication = 0;
    double synchronization = 0;
    std::uint64_t workers = 0;
    double reduction = 0;
};

RankSummary summarize(const std::vector<RankSample>& ranks)
{
    const auto& first = ranks.front();
    RankSummary summary{first.pairs, first.pairs, 0, first.calculation_seconds,
                        first.calculation_seconds};
    for (const auto& rank : ranks) {
        summary.min_pairs = std::min(summary.min_pairs, rank.pairs);
        summary.max_pairs = std::max(summary.max_pairs, rank.pairs);
        summary.average_pairs += static_cast<double>(rank.pairs);
        summary.min_calculation = std::min(summary.min_calculation, rank.calculation_seconds);
        summary.max_calculation = std::max(summary.max_calculation, rank.calculation_seconds);
        summary.average_calculation += rank.calculation_seconds;
        summary.communication = std::max(summary.communication, rank.communication_seconds);
        summary.synchronization = std::max(summary.synchronization, rank.synchronization_seconds);
        summary.workers += rank.threads;
        summary.reduction = std::max(summary.reduction, rank.reduction_seconds);
    }
    summary.average_pairs /= ranks.size();
    summary.average_calculation /= ranks.size();
    return summary;
}

void write_thread_pairs(std::ostream& out, const RankSample& rank)
{
    for (std::size_t thread = 0; thread < rank.thread_pairs.size(); ++thread) {
        if (thread != 0) {
            out << ':';
        }
        out << rank.thread_pairs[thread];
    }
}

template<typename Value>
void write_rank_values(std::ostream& out, const std::vector<RankSample>& ranks,
                       Value RankSample::* member)
{
    out << ",\"";
    for (std::size_t rank = 0; rank < ranks.size(); ++rank) {
        if (rank != 0) {
            out << '|';
        }
        out << ranks[rank].*member;
    }
    out << '"';
}

double interactions_per_second(const RunMetrics& metrics)
{
    const auto seconds = Seconds(metrics.phases.gravity).count();
    return seconds > 0 ? metrics.phases.pair_evaluations / seconds : 0;
}

std::string_view mode_name(Mode mode)
{
    switch (mode) {
    case Mode::two_body: return "two-body";
    case Mode::random: return "random";
    case Mode::solar_system: return "solar-system";
    case Mode::galaxy: return "galaxy";
    case Mode::collision: return "collision";
    case Mode::three_body: return "three-body";
    case Mode::custom: return "custom";
    }
    throw std::logic_error("Unknown simulation mode");
}

void quote(std::ostream& out, std::string_view text)
{
    out << '"';
    for (const char ch : text) {
        if (ch == '"') {
            out << '"';
        }
        out << ch;
    }
    out << '"';
}

std::string parameters(const Config& config)
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10) << std::boolalpha;
    const auto vector = [&](Vec3 value) {
        out << value.x << ',' << value.y << ',' << value.z;
    };
    const auto color = [&](const auto& rgb) {
        if (rgb) {
            out << (*rgb)[0] << ',' << (*rgb)[1] << ',' << (*rgb)[2];
        }
    };
    const auto& spawn = config.spawn;
    const auto& collisions = config.collisions;
    out << "generated_particles=" << config.particles << " spatial_scale=" << config.spatial_scale
        << " min_radius=" << config.radii.min_radius << " max_radius=" << config.radii.max_radius
        << " central_radius=" << config.radii.central_radius << " collisions=" << collisions.enabled
        << " collision_type=" << (collisions.type == CollisionType::merge ? "merge" :
                                 collisions.type == CollisionType::inelastic ? "inelastic" : "elastic")
        << " restitution=" << collisions.restitution;
    if (spawn.radius) {
        out << " spawn_radius=" << *spawn.radius;
    }
    if (spawn.center) {
        out << " spawn_center=";
        vector(*spawn.center);
    }
    const bool radial = spawn.velocity_mode == VelocityMode::radial;
    out << " velocity_mode=" << (radial ? "radial" : "random")
        << " expansion_rate=" << spawn.expansion_rate.value_or(radial ? 1 : 0)
        << " velocity_noise=" << spawn.velocity_noise.value_or(0);
    if (config.random_color) {
        out << " random_color=";
        color(config.random_color);
    }
    for (const auto& body : config.manual_particles) {
        out << " [particle mass=" << body.mass << " radius=" << body.radius
            << " fixed=" << body.fixed << " position=";
        vector(body.position);
        out << " velocity=";
        vector(body.velocity);
        out << " color=";
        color(body.color);
        out << ']';
    }
    return out.str();
}

void append_row(const fs::path& path, const std::string& row)
{
    if (!path.parent_path().empty()) {
        fs::create_directories(path.parent_path());
    }
    const auto close_file = [](std::FILE* file) { std::fclose(file); };
#ifdef _WIN32
    std::unique_ptr<std::FILE, decltype(close_file)> file(
        _wfsopen(path.c_str(), L"a+b", _SH_DENYNO), close_file);
#else
    std::unique_ptr<std::FILE, decltype(close_file)> file(
        std::fopen(path.c_str(), "a+b"), close_file);
#endif
    if (!file) {
        throw std::runtime_error("Cannot open benchmark CSV: " + path.string());
    }
    // Keep the schema check and append together when multiple benchmark processes share a log.
#ifdef _WIN32
    OVERLAPPED lock{};
    const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file.get())));
    const bool locked = LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &lock) != 0;
#else
    const bool locked = flock(fileno(file.get()), LOCK_EX) == 0;
#endif
    if (!locked) {
        throw std::runtime_error("Cannot lock benchmark CSV: " + path.string());
    }
    if (std::fseek(file.get(), 0, SEEK_SET) != 0) {
        throw std::runtime_error("Cannot read benchmark CSV: " + path.string());
    }
    char first_line[sizeof(header) + 1]{};
    const auto* existing = std::fgets(first_line, sizeof(first_line), file.get());
    if (std::ferror(file.get()) ||
        (existing && (std::string_view(existing) != header || std::fseek(file.get(), -1, SEEK_END) != 0 ||
                      std::fgetc(file.get()) != '\n'))) {
        throw std::runtime_error("Benchmark CSV schema differs or file is incomplete: " + path.string() +
                                 ". Use a new file for schema version 3");
    }
    if (std::fseek(file.get(), 0, SEEK_END) != 0 ||
        (!existing && std::fputs(header, file.get()) == EOF) ||
        std::fwrite(row.data(), 1, row.size(), file.get()) != row.size() ||
        std::fflush(file.get()) != 0) {
        throw std::runtime_error("Cannot append benchmark CSV: " + path.string());
    }
    if (std::fclose(file.release()) != 0) {
        throw std::runtime_error("Cannot close benchmark CSV: " + path.string());
    }
}
} // namespace

std::optional<std::uint64_t> peak_process_memory()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) {
        return counters.PeakWorkingSetSize;
    }
#elif defined(__linux__)
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0) {
        return static_cast<std::uint64_t>(usage.ru_maxrss) * 1024;
    }
#endif
    return std::nullopt;
}

void print_metrics(const RunMetrics& m, const CommandLine& command)
{
    std::cout << std::fixed << std::setprecision(6)
              << "Backend: " << backend_name(command.execution.backend)
              << " | Actual threads: " << m.phases.actual_threads
              << " | Initial particles: " << m.initial_particles << '\n'
              << "Initialization time (s): " << Seconds(m.phases.initialization).count() << '\n'
              << "Gravitational force time (s): " << Seconds(m.phases.gravity).count() << '\n'
              << "Integration time (s): " << Seconds(m.phases.integration).count() << '\n'
              << "Collision processing time (s): " << Seconds(m.phases.collision_processing).count() << '\n'
              << "Force calls: " << m.phases.force_calls
              << " | Pair evaluations: " << m.phases.pair_evaluations
              << " | Gravitational interactions/s: " << std::setprecision(0) << interactions_per_second(m) << '\n'
              << "Collision checks: " << m.contacts.checks << '\n';
    if (m.peak_memory_bytes) {
        std::cout << "Peak process memory (bytes): " << *m.peak_memory_bytes << '\n';
    }
    const auto summary = summarize(m.ranks);
    std::cout << std::setprecision(6) << "Total parallel workers: " << summary.workers
              << " | Thread reduction max time (s): " << summary.reduction << '\n';
    if (uses_openmp(command.execution.backend) && command.execution.threads != 0) {
        std::cout << "Requested threads per process: " << command.execution.threads << '\n';
    }
    if (uses_mpi(command.execution.backend)) {
        std::cout << std::setprecision(6) << "MPI processes: " << m.mpi_processes << '\n'
                  << "MPI communication max time (s): " << summary.communication << '\n'
                  << "MPI synchronization max time (s): " << summary.synchronization << '\n'
                  << "MPI collective calls: " << m.mpi.collective_calls
                  << " | Logical bytes: " << m.mpi.logical_bytes << '\n'
                  << "Rank pair evaluations min/avg/max: " << summary.min_pairs << " / "
                  << summary.average_pairs << " / " << summary.max_pairs << '\n'
                  << "Rank calculation min/avg/max (s): " << summary.min_calculation << " / "
                  << summary.average_calculation << " / " << summary.max_calculation << '\n';
        for (std::size_t rank = 0; rank < m.ranks.size(); ++rank) {
            const auto& sample = m.ranks[rank];
            std::cout << "Rank " << rank << " | Pair evaluations: " << sample.pairs
                      << " | Calculation (s): " << sample.calculation_seconds
                      << " | Threads: " << sample.threads;
            if (sample.peak_memory_bytes != 0) {
                std::cout << " | Peak memory (bytes): " << sample.peak_memory_bytes;
            }
            std::cout << " | Thread pairs: ";
            write_thread_pairs(std::cout, sample);
            std::cout << '\n';
        }
    } else if (uses_openmp(command.execution.backend)) {
        std::cout << "Thread pairs: ";
        write_thread_pairs(std::cout, m.ranks.front());
        std::cout << '\n';
    }
    std::cout << std::setprecision(6) << std::defaultfloat;
}

void check_benchmark_path(const fs::path& path)
{
    std::string name = fs::weakly_canonical(path).filename().string();
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (name == "trajectory.csv" || name == "trajectory.bin" || name == "trajectory.view.ini") {
        throw std::invalid_argument("Use a separate filename for the benchmark CSV");
    }
}

void append_benchmark(const RunMetrics& m, const CommandLine& command, const Config& config,
                      std::string_view name)
{
    std::ostringstream row;
    row.imbue(std::locale::classic());
    row << std::setprecision(std::numeric_limits<double>::max_digits10)
        << "3," << std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count() << ',';
    quote(row, command.config_path ? command.config_path->u8string() : "");
    row << ',';
    quote(row, name);
    row << ',' << mode_name(config.mode) << ',' << backend_name(command.execution.backend) << ',';
    if (command.execution.threads > 0) {
        row << command.execution.threads;
    }
    const auto format = config.output_format == OutputFormat::both ? "both" :
        config.output_format == OutputFormat::csv ? "csv" : "binary";
    row << ',' << m.phases.actual_threads << ',' << config.seed << ',' << config.steps << ',' << config.dt
        << ',' << command.trajectory << ',' << format << ',' << config.output_interval
        << ',' << m.initial_particles << ',' << m.final_particles
        << ',' << Seconds(m.phases.initialization).count() << ',' << Seconds(m.phases.gravity).count()
        << ',' << Seconds(m.phases.integration).count() << ',' << Seconds(m.phases.collision_processing).count()
        << ',' << Seconds(m.writing).count() << ',' << Seconds(m.calculation).count()
        << ',' << Seconds(m.execution).count() << ',' << m.phases.force_calls << ',' << m.phases.pair_evaluations
        << ',' << interactions_per_second(m) << ',' << m.contacts.checks << ',' << m.contacts.collisions
        << ',' << m.contacts.merges << ',';
    if (m.peak_memory_bytes) {
        row << *m.peak_memory_bytes;
    }
    row << ',';
    quote(row, parameters(config));
    const auto summary = summarize(m.ranks);
    row << ',' << m.mpi_processes << ',' << summary.communication << ',' << summary.synchronization
        << ',' << m.mpi.collective_calls << ',' << m.mpi.logical_bytes
        << ',' << summary.min_pairs << ',' << summary.max_pairs << ',' << summary.average_pairs
        << ',' << summary.min_calculation << ',' << summary.max_calculation << ',' << summary.average_calculation;
    write_rank_values(row, m.ranks, &RankSample::pairs);
    write_rank_values(row, m.ranks, &RankSample::calculation_seconds);
    write_rank_values(row, m.ranks, &RankSample::peak_memory_bytes);
    row << ',' << summary.workers;
    write_rank_values(row, m.ranks, &RankSample::threads);
    row << ',' << summary.reduction;
    write_rank_values(row, m.ranks, &RankSample::reduction_seconds);
    row << ",\"";
    for (std::size_t rank = 0; rank < m.ranks.size(); ++rank) {
        if (rank != 0) {
            row << '|';
        }
        write_thread_pairs(row, m.ranks[rank]);
    }
    row << '"';
    row << '\n';
    append_row(*command.benchmark_csv, row.str());
}

} // namespace nbody
