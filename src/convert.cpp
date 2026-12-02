#include "trajectory_io.hpp"

#include <charconv>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
namespace fs = std::filesystem;

class TemporaryOutput {
public:
    explicit TemporaryOutput(const fs::path& parent)
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned attempt = 0; attempt < 100; ++attempt) {
            directory_ = parent / (".nbody-conversion-" + std::to_string(stamp) + "-" + std::to_string(attempt));
            if (fs::create_directory(directory_)) {
                return;
            }
        }
        throw std::runtime_error("Could not reserve a temporary conversion directory");
    }

    ~TemporaryOutput()
    {
        std::error_code error;
        fs::remove(file(), error);
        fs::remove(directory_, error);
    }

    fs::path file() const { return directory_ / "trajectory.bin"; }

private:
    fs::path directory_;
};

struct Verification {
    std::uint64_t fingerprint = 14695981039346656037ull;
    std::size_t frames = 0;

    void add(const nbody::TrajectoryFrame& frame)
    {
        ++frames;
        const auto mix = [&](std::uint64_t value) {
            fingerprint = (fingerprint ^ value) * 1099511628211ull;
        };
        const auto mix_double = [&](double value) {
            std::uint64_t bits;
            std::memcpy(&bits, &value, sizeof(bits));
            mix(bits);
        };
        mix(frame.step);
        mix_double(frame.time);
        mix(frame.bodies.size());
        for (const auto& body : frame.bodies) {
            mix(body.id);
            mix_double(body.position.x);
            mix_double(body.position.y);
            mix_double(body.position.z);
            mix_double(body.radius);
            if (body.color) {
                mix((*body.color)[0] | ((*body.color)[1] << 8) | ((*body.color)[2] << 16));
            } else {
                mix(0xffffffffu);
            }
        }
    }
};

void convert(const fs::path& source, std::size_t interval, bool overwrite)
{
    if (source.extension() != ".csv") {
        throw std::runtime_error("Conversion source must be a .csv file");
    }
    auto destination = source;
    destination.replace_extension(".bin");
    const auto status = fs::symlink_status(destination);
    if (fs::exists(status)) {
        if (!overwrite) {
            std::cout << "Skipped existing " << destination << '\n';
            return;
        }
        if (!fs::is_regular_file(status)) {
            throw std::runtime_error("Binary destination must be an ordinary file");
        }
    }

    const TemporaryOutput temp(source.parent_path());
    nbody::BinaryTrajectoryWriter writer(temp.file());
    Verification written, verified;
    std::size_t source_frames = 0;
    nbody::TrajectoryFrame pending;
    const auto write = [&](const nbody::TrajectoryFrame& frame) {
        writer.write(frame);
        written.add(frame);
    };
    int last_progress = -10;
    const auto progress = [&](int percent) {
        if (percent >= last_progress + 10 || percent == 100) {
            std::cout << "Conversion " << percent << "%\n" << std::flush;
            last_progress = percent;
        }
    };
    progress(0);
    nbody::read_csv_trajectory(source, [&](const auto& frame) {
        if (source_frames++ % interval == 0) {
            write(frame);
            pending.bodies.clear();
        } else {
            pending = frame;
        }
    }, [&](double fraction) { progress(static_cast<int>(80 * fraction)); });
    if (!pending.bodies.empty()) {
        write(pending);
    }
    writer.close();
    nbody::read_binary_trajectory(temp.file(), [&](const auto& frame) { verified.add(frame); },
        [&](double fraction) { progress(80 + static_cast<int>(19 * fraction)); });
    if (written.frames != verified.frames || written.fingerprint != verified.fingerprint) {
        throw std::runtime_error("Binary verification did not match the selected CSV frames");
    }

    if (overwrite) {
        fs::rename(temp.file(), destination);
    } else {
        // Publish the verified file atomically without replacing a concurrently created destination.
        fs::create_hard_link(temp.file(), destination);
    }
    progress(100);
    std::cout << "Verified " << verified.frames << " of " << source_frames
              << " CSV frames in " << destination << '\n';
}
} // namespace

int main(int argc, char* argv[])
{
    constexpr char usage[] = "Usage: nbody_convert <trajectory.csv> [--output-interval N] [--overwrite]\n";
    if (argc < 2 || std::string_view(argv[1]) == "--help") {
        std::cout << usage;
        return argc < 2 ? 1 : 0;
    }
    try {
        bool overwrite = false;
        std::size_t interval = 1;
        for (int i = 2; i < argc; ++i) {
            const std::string_view option = argv[i];
            if (option == "--overwrite") {
                overwrite = true;
            } else if (option == "--output-interval" && i + 1 < argc) {
                const std::string_view text = argv[++i];
                const auto end = text.data() + text.size();
                const auto result = std::from_chars(text.data(), end, interval);
                if (result.ec != std::errc{} || result.ptr != end || interval == 0) {
                    throw std::runtime_error("output interval must be a positive integer");
                }
            } else {
                throw std::runtime_error("Invalid option: " + std::string(option));
            }
        }
        convert(argv[1], interval, overwrite);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "nbody_convert: " << error.what() << '\n';
        return 1;
    }
}
