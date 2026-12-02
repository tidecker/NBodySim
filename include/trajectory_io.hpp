#pragma once

#include "particle.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <vector>

namespace nbody {

struct TrajectoryBody {
    std::uint64_t id;
    Vec3 position;
    double radius;
    std::optional<std::array<unsigned, 3>> color;
};

struct TrajectoryFrame {
    std::uint64_t step = 0;
    double time = 0;
    std::vector<TrajectoryBody> bodies;
};

using ReadFrame = std::function<void(const TrajectoryFrame&)>;
using ReadProgress = std::function<void(double)>;

struct LoadTimes {
    std::chrono::duration<double> reading{};
    std::chrono::duration<double> loading{};
};

class BinaryTrajectoryWriter {
public:
    explicit BinaryTrajectoryWriter(const std::filesystem::path& path);
    void write(const TrajectoryFrame& frame);
    void close();

private:
    std::ofstream file_;
    std::vector<unsigned char> block_;
};

void read_csv_trajectory(const std::filesystem::path& path, const ReadFrame& frame,
                         const ReadProgress& progress = {}, LoadTimes* times = nullptr);
void read_binary_trajectory(const std::filesystem::path& path, const ReadFrame& frame,
                            const ReadProgress& progress = {}, LoadTimes* times = nullptr);

} // namespace nbody
