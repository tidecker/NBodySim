#pragma once

#include "trajectory_io.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

namespace viewer {

using Position = std::array<float, 3>;

struct Body {
    Position position;
    float radius;
    std::uint64_t id;
    std::optional<std::array<float, 3>> color;
};

struct Frame {
    double time;
    std::vector<Body> bodies;
    std::uint64_t step = 0;
};

using LoadProgress = nbody::ReadProgress;
std::filesystem::path preferred_trajectory(const std::filesystem::path& path);
std::vector<Frame> load_trajectory(const std::filesystem::path& path, const LoadProgress& progress = {},
                                   nbody::LoadTimes* times = nullptr);
std::size_t trajectory_memory(const std::vector<Frame>& frames);

} // namespace viewer
