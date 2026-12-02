#include "csv.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace viewer {

std::filesystem::path preferred_trajectory(const std::filesystem::path& path)
{
    const bool directory = std::filesystem::is_directory(path);
    if (!directory && path.filename() != "trajectory.csv") {
        return path;
    }
    const auto folder = directory ? path : path.parent_path();
    const auto binary = folder / "trajectory.bin";
    const auto csv = folder / "trajectory.csv";
    if (std::filesystem::is_regular_file(binary) &&
        (!std::filesystem::is_regular_file(csv) ||
         std::filesystem::last_write_time(binary) >= std::filesystem::last_write_time(csv))) {
        return binary;
    }
    return csv;
}

std::vector<Frame> load_trajectory(const std::filesystem::path& path, const LoadProgress& progress,
                                   nbody::LoadTimes* times)
{
    std::vector<Frame> frames;
    const auto render_number = [](double value) {
        if (std::abs(value) > std::numeric_limits<float>::max()) {
            throw std::runtime_error("Particle geometry is outside the viewer's numeric range");
        }
        return static_cast<float>(value);
    };
    const auto append = [&](const nbody::TrajectoryFrame& data) {
        Frame frame{data.time, {}, data.step};
        frame.bodies.reserve(data.bodies.size());
        for (const auto& body : data.bodies) {
            Body rendered{{render_number(body.position.x), render_number(body.position.y),
                           render_number(body.position.z)}, render_number(body.radius), body.id, {}};
            if (body.color) {
                const auto& rgb = *body.color;
                rendered.color = {{rgb[0] / 255.0f, rgb[1] / 255.0f, rgb[2] / 255.0f}};
            }
            frame.bodies.push_back(rendered);
        }
        frames.push_back(std::move(frame));
    };
    const auto read = path.extension() == ".bin" ? nbody::read_binary_trajectory :
        nbody::read_csv_trajectory;
    read(path, append, progress, times);
    return frames;
}

std::size_t trajectory_memory(const std::vector<Frame>& frames)
{
    auto bytes = frames.capacity() * sizeof(Frame);
    for (const auto& frame : frames) {
        bytes += frame.bodies.capacity() * sizeof(Body);
    }
    return bytes;
}

} // namespace viewer
