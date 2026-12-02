#pragma once

#include "trajectory_io.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <vector>

namespace nbody {

enum class OutputFormat { csv, binary, both };

class TrajectoryWriter {
public:
    explicit TrajectoryWriter(const std::filesystem::path& directory, OutputFormat format,
                              bool write_color = false,
                              std::optional<std::array<unsigned, 3>> default_color = std::nullopt);
    void write_frame(std::size_t step, double time, const std::vector<Particle>& particles);
    void close();

private:
    std::ofstream csv_;
    std::optional<BinaryTrajectoryWriter> binary_;
    TrajectoryFrame frame_;
    bool write_color_;
    std::optional<std::array<unsigned, 3>> default_color_;
};

} // namespace nbody
