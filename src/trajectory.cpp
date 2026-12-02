#include "trajectory.hpp"

#include <iomanip>
#include <limits>
#include <locale>

namespace nbody {

TrajectoryWriter::TrajectoryWriter(const std::filesystem::path& directory, OutputFormat format,
                                   bool write_color,
                                   std::optional<std::array<unsigned, 3>> default_color)
    : write_color_(write_color || default_color.has_value()), default_color_(default_color)
{
    std::filesystem::create_directories(directory);
    if (format != OutputFormat::binary) {
        csv_.exceptions(std::ios::failbit | std::ios::badbit);
        csv_.imbue(std::locale::classic());
        csv_.open(directory / "trajectory.csv");
        csv_ << std::setprecision(std::numeric_limits<double>::max_digits10)
             << "step,time,particle_id,x,y,z,radius";
        if (write_color_) {
            csv_ << ",red,green,blue";
        }
        csv_ << '\n';
    }
    if (format != OutputFormat::csv) {
        binary_.emplace(directory / "trajectory.bin");
    }
}

void TrajectoryWriter::write_frame(std::size_t step, double time,
                                   const std::vector<Particle>& particles)
{
    if (csv_.is_open()) {
        for (const auto& particle : particles) {
            const auto& position = particle.position;
            csv_ << step << ',' << time << ',' << particle.id << ','
                 << position.x << ',' << position.y << ',' << position.z << ',' << particle.radius;
            if (write_color_) {
                const auto& color = particle.color ? particle.color : default_color_;
                if (color) {
                    const auto& rgb = *color;
                    csv_ << ',' << rgb[0] << ',' << rgb[1] << ',' << rgb[2];
                } else {
                    csv_ << ",,,";
                }
            }
            csv_ << '\n';
        }
    }
    if (binary_) {
        frame_.step = step;
        frame_.time = time;
        frame_.bodies.clear();
        frame_.bodies.reserve(particles.size());
        for (const auto& particle : particles) {
            frame_.bodies.push_back({particle.id, particle.position, particle.radius,
                particle.color ? particle.color : default_color_});
        }
        binary_->write(frame_);
    }
}

void TrajectoryWriter::close()
{
    if (csv_.is_open()) {
        csv_.close();
    }
    if (binary_) {
        binary_->close();
    }
}

} // namespace nbody
