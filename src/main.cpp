#include "config.hpp"
#include "simulation.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <exception>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <sstream>
#include <string>
#include <system_error>
#include <string_view>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;

constexpr const char* result_files[] = {"trajectory.csv", "trajectory.bin", "trajectory.view.ini"};

bool is_link(const fs::path& path, fs::file_status status)
{
    if (fs::is_symlink(status)) {
        return true;
    }
#ifdef _WIN32
    if (fs::exists(status)) {
        const auto attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            throw std::runtime_error("Cannot inspect output path: " + path.string());
        }
        // Junctions and other reparse points can redirect filesystem operations.
        return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    }
#endif
    return false;
}

class OutputLock {
public:
    explicit OutputLock(const fs::path& path);
    ~OutputLock()
    {
#ifdef _WIN32
        CloseHandle(handle_);
#else
        close(descriptor_);
#endif
    }
    OutputLock(const OutputLock&) = delete;
    OutputLock& operator=(const OutputLock&) = delete;

private:
#ifdef _WIN32
    HANDLE handle_;
#else
    int descriptor_;
#endif
};

OutputLock::OutputLock(const fs::path& path)
{
#ifdef _WIN32
    const auto handle = CreateFileW(path.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE |
        FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const auto code = GetLastError();
        if (code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION) {
            throw std::runtime_error("Output file is locked: " + path.string() +
                                     ". Close the application using it and retry.");
        }
        throw fs::filesystem_error("Cannot remove previous output", path,
                                   {static_cast<int>(code), std::system_category()});
    }
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_READONLY) != 0) {
        CloseHandle(handle);
        throw std::runtime_error("Cannot remove read-only or inaccessible output: " + path.string());
    }
    handle_ = handle;
#else
    const int descriptor = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (descriptor == -1) {
        throw fs::filesystem_error("Cannot open previous output for lock check", path,
                                   {errno, std::generic_category()});
    }
    const int status = flock(descriptor, LOCK_EX | LOCK_NB);
    if (status != 0) {
        const int code = errno;
        close(descriptor);
        if (code == EWOULDBLOCK || code == EAGAIN) {
            throw std::runtime_error("Output file is locked: " + path.string() +
                                     ". Close the application using it and retry.");
        }
        throw fs::filesystem_error("Cannot check previous output lock", path,
                                   {code, std::generic_category()});
    }
    descriptor_ = descriptor;
#endif
}

void prepare_batch_output(const std::vector<nbody::NamedSimulation>& simulations)
{
    const fs::path output = "output";
    const auto output_status = fs::symlink_status(output);
    if (is_link(output, output_status) ||
        (fs::exists(output_status) && !fs::is_directory(output_status))) {
        throw std::runtime_error("Batch output must be an ordinary directory: " + output.string());
    }

    for (const auto& simulation : simulations) {
        const auto& directory = simulation.config.output_dir;
        const auto status = fs::symlink_status(directory);
        if (is_link(directory, status) || (fs::exists(status) && !fs::is_directory(status))) {
            throw std::runtime_error("Batch destination must be an ordinary directory: " + directory.string());
        }
        for (const auto* name : result_files) {
            const auto path = directory / name;
            const auto file_status = fs::symlink_status(path);
            if (is_link(path, file_status) ||
                (fs::exists(file_status) && !fs::is_regular_file(file_status))) {
                throw std::runtime_error("Batch destination must be an ordinary file: " + path.string());
            }
        }
    }

    const fs::path saved = "saved_sim";
    if (!fs::exists(fs::symlink_status(saved))) {
        fs::create_directory(saved);
    }
    std::vector<fs::path> files;
    std::vector<fs::path> run_directories;
    const auto collect_results = [&files](const fs::path& directory) {
        const auto before = files.size();
        for (const auto* name : result_files) {
            const auto path = directory / name;
            const auto status = fs::symlink_status(path);
            if (fs::is_regular_file(status) && !is_link(path, status)) {
                files.push_back(path);
            }
        }
        return files.size() != before;
    };
    if (fs::exists(output_status)) {
        collect_results(output);
        for (const auto& entry : fs::directory_iterator(output)) {
            const auto status = entry.symlink_status();
            if (fs::is_directory(status) && !is_link(entry.path(), status) &&
                collect_results(entry.path())) {
                run_directories.push_back(entry.path());
            }
        }
    }
    {
        std::vector<std::unique_ptr<OutputLock>> locks;
        locks.reserve(files.size());
        for (const auto& path : files) {
            locks.push_back(std::make_unique<OutputLock>(path));
        }
        for (const auto& path : files) {
            fs::remove(path);
        }
    }
    for (const auto& directory : run_directories) {
        if (fs::is_empty(directory)) {
            fs::remove(directory);
        }
    }
}

using Clock = std::chrono::steady_clock;
using Seconds = std::chrono::duration<double>;

struct RunStats {
    std::size_t particles;
    nbody::CollisionCounts contacts;
    Clock::duration calculation;
    Clock::duration writing;
    Clock::duration total;
};

void print_start(const nbody::Config& config, std::string_view name,
                 std::size_t index, std::size_t count)
{
    const auto& collisions = config.collisions;
    const char* type = collisions.type == nbody::CollisionType::elastic ? "elastic" :
        collisions.type == nbody::CollisionType::inelastic ? "inelastic" : "merge";
    std::cout << "\nSimulation " << name << " [" << index << '/' << count << "]\n"
              << "Particles: " << config.particles + config.manual_particles.size()
              << " | Time step: " << config.dt << " | Steps: " << config.steps
              << " | Duration: " << config.dt * static_cast<double>(config.steps)
              << "\nCollisions: " << (collisions.enabled ? "enabled" : "disabled")
              << " | Type: " << type << " | Restitution: " << collisions.restitution << '\n'
              << std::flush;
}

bool is_terminal()
{
#ifdef _WIN32
    DWORD mode{};
    return GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) != 0;
#else
    return isatty(fileno(stdout)) != 0;
#endif
}

std::size_t terminal_width()
{
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) {
        return info.srWindow.Right - info.srWindow.Left + 1;
    }
#else
    winsize size{};
    if (ioctl(fileno(stdout), TIOCGWINSZ, &size) == 0 && size.ws_col != 0) {
        return size.ws_col;
    }
#endif
    return 80;
}

void print_progress(std::size_t done, std::size_t steps, Clock::duration elapsed,
                    bool interactive, std::size_t& previous_width)
{
    const double fraction = steps == 0 ? 1 : static_cast<double>(done) / steps;
    const double seconds = Seconds(elapsed).count();
    std::ostringstream eta;
    if (done == 0 && steps != 0) {
        eta << "--";
    } else {
        eta << std::fixed << std::setprecision(1)
            << (fraction < 1 ? seconds * (1 - fraction) / fraction : 0);
    }
    const bool finished = done == steps;
    // Reserve the last column to avoid triggering terminal autowrap.
    const std::size_t available = interactive ? terminal_width() - 1 : 0;
    const auto status = [&](bool compact) {
        std::ostringstream line;
        line << static_cast<int>(fraction * 100) << (compact ? "% " : "% | Steps ")
             << done << '/' << steps << std::fixed << std::setprecision(1)
             << (compact ? " " : " | Elapsed ") << seconds
             << (compact ? "s ETA " : " s | ETA ") << eta.str();
        if (done != 0 || finished) {
            line << (compact ? "s" : " s");
        }
        return line.str();
    };
    auto details = status(false);
    if (interactive && details.size() > available) {
        details = status(true);
    }
    if (interactive && details.size() > available && !finished) {
        return;
    }
    constexpr std::size_t max_bar_width = 20;
    constexpr std::size_t bar_overhead = 3; // Brackets and separator.
    const std::size_t bar_width = !interactive ? max_bar_width :
        available > details.size() + bar_overhead
            ? std::min(max_bar_width, available - details.size() - bar_overhead) : 0;
    std::string line;
    if (bar_width != 0) {
        const auto filled = static_cast<std::size_t>(fraction * bar_width);
        line = '[' + std::string(filled, '=') + std::string(bar_width - filled, ' ') + "] ";
    }
    line += details;
    if (interactive) {
        const auto erase_to = std::min(previous_width, available);
        std::cout << '\r';
        if (line.size() < erase_to) {
            line.append(erase_to - line.size(), ' ');
        }
    }
    previous_width = line.size();
    if (finished) {
        line += '\n';
    }
    std::cout << line << std::flush;
}

std::vector<nbody::Particle> initial_particles(const nbody::Config& config)
{
    auto particles = config.mode == nbody::Mode::custom ? config.manual_particles :
        config.manual_particles.empty()
        ? nbody::make_initial_conditions(config.mode, config.particles, config.seed,
                                         config.radii, config.spawn)
        : nbody::make_mixed_initial_conditions(config.mode, config.particles, config.seed,
                                               config.radii, config.manual_particles, config.spawn);
    nbody::scale_initial_conditions(particles, config.spatial_scale);
    return particles;
}

RunStats run_simulation(const nbody::Config& config, const std::optional<nbody::ViewSettings>& view,
                        std::vector<nbody::Particle> initial = {}, Clock::duration preparation = {})
{
    const auto run_start = Clock::now();
    auto start = Clock::now();
    if (initial.empty()) {
        initial = initial_particles(config);
    }
    nbody::Simulation simulation(std::move(initial), config.collisions,
                                 nbody::softening * config.spatial_scale);
    auto simulation_time = Clock::now() - start + preparation;

    start = Clock::now();
    const bool random_preset = config.mode == nbody::Mode::random || config.mode == nbody::Mode::galaxy ||
        config.mode == nbody::Mode::solar_system || config.mode == nbody::Mode::collision;
    nbody::TrajectoryWriter writer(config.output_dir, config.output_format, !config.manual_particles.empty(),
                                   random_preset ? config.random_color : std::nullopt);
    writer.write_frame(0, 0, simulation.particles());
    auto output_time = Clock::now() - start;
    const bool interactive = config.progress && is_terminal();
    std::size_t progress_width = 0;
    auto next_update = Clock::now() + std::chrono::milliseconds(200);
    if (interactive && config.steps != 0) {
        print_progress(0, config.steps, Clock::now() - run_start + preparation, true, progress_width);
    }

    for (std::size_t step = 0; step < config.steps; ++step) {
        start = Clock::now();
        simulation.advance(config.dt);
        simulation_time += Clock::now() - start;

        start = Clock::now();
        const auto completed = step + 1;
        if (completed == config.steps || completed % config.output_interval == 0) {
            writer.write_frame(completed, static_cast<double>(completed) * config.dt,
                               simulation.particles());
        }
        const auto now = Clock::now();
        output_time += now - start;
        if (interactive && now >= next_update && step + 1 < config.steps) {
            print_progress(step + 1, config.steps, now - run_start + preparation, true, progress_width);
            next_update = now + std::chrono::milliseconds(200);
        }
    }

    start = Clock::now();
    writer.close();
    nbody::save_view_settings(config.output_dir, view);
    output_time += Clock::now() - start;
    const auto elapsed = Clock::now() - run_start + preparation;
    if (config.progress) {
        print_progress(config.steps, config.steps, elapsed, interactive, progress_width);
    }

    const auto contacts = simulation.collision_counts();
    if (config.output_format != nbody::OutputFormat::binary) {
        std::cout << "Trajectory: " << config.output_dir / "trajectory.csv" << '\n';
    }
    if (config.output_format != nbody::OutputFormat::csv) {
        std::cout << "Trajectory: " << config.output_dir / "trajectory.bin" << '\n';
    }
    std::cout << "Final particles: " << simulation.particles().size()
              << " | Collisions: " << contacts.collisions << " | Merges: " << contacts.merges << '\n'
              << std::fixed << std::setprecision(6)
              << "Simulation time (s): " << Seconds(simulation_time).count() << '\n'
              << "File-writing time (s): " << Seconds(output_time).count() << '\n'
              << "Total execution time (s): " << Seconds(elapsed).count() << '\n'
              << std::defaultfloat;
    return {simulation.particles().size(), contacts, simulation_time, output_time, elapsed};
}

} // namespace

int main(int argc, char* argv[])
{
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--config") {
            const auto batch_start = Clock::now();
            const auto simulations = nbody::load_batch(argv[2]);
            std::vector<std::vector<nbody::Particle>> prepared_particles(simulations.size());
            std::vector<Clock::duration> preparation(simulations.size());
            for (std::size_t i = 0; i < simulations.size(); ++i) {
                const auto& simulation = simulations[i];
                const auto& config = simulation.config;
                if (config.spatial_scale != 1 ||
                    (config.mode != nbody::Mode::custom && !config.manual_particles.empty())) {
                    try {
                        const auto start = Clock::now();
                        prepared_particles[i] = initial_particles(config);
                        preparation[i] = Clock::now() - start;
                    } catch (const std::exception& error) {
                        throw std::runtime_error(simulation.name + ": " + error.what());
                    }
                }
            }
            prepare_batch_output(simulations);
            RunStats batch{};
            for (std::size_t i = 0; i < simulations.size(); ++i) {
                const auto& simulation = simulations[i];
                print_start(simulation.config, simulation.name, i + 1, simulations.size());
                try {
                    const auto stats = run_simulation(simulation.config, simulation.view,
                                                      std::move(prepared_particles[i]), preparation[i]);
                    batch.particles += stats.particles;
                    batch.contacts.collisions += stats.contacts.collisions;
                    batch.contacts.merges += stats.contacts.merges;
                    batch.calculation += stats.calculation;
                    batch.writing += stats.writing;
                } catch (const std::exception& error) {
                    throw std::runtime_error(simulation.name + ": " + error.what());
                }
            }
            std::cout << "\nBatch summary | Completed: " << simulations.size() << '/' << simulations.size()
                      << " | Final particles: " << batch.particles
                      << " | Collisions: " << batch.contacts.collisions
                      << " | Merges: " << batch.contacts.merges << '\n'
                      << std::fixed << std::setprecision(6)
                      << "Calculation (s): " << Seconds(batch.calculation).count()
                      << " | File writing (s): " << Seconds(batch.writing).count()
                      << " | Total execution (s): " << Seconds(Clock::now() - batch_start).count() << '\n';
        } else {
            const auto config = nbody::parse_config(argc, argv);
            if (config.help) {
                std::cout << nbody::usage;
                return 0;
            }
            const auto name = config.output_dir.filename().string();
            print_start(config, name.empty() ? "single run" : name, 1, 1);
            run_simulation(config, std::nullopt);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "nbody_sim: " << error.what() << "\n" << nbody::usage;
        return 1;
    }
}
