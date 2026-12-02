#include "csv.hpp"
#include "playback.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
namespace fs = std::filesystem;
using namespace nbody;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

auto read(const fs::path& path)
{
    std::vector<TrajectoryFrame> frames;
    const auto reader = path.extension() == ".bin" ? read_binary_trajectory : read_csv_trajectory;
    reader(path, [&](const auto& frame) { frames.push_back(frame); }, {}, nullptr);
    return frames;
}

bool same_number(double a, double b)
{
    return a == b && std::signbit(a) == std::signbit(b);
}

void compare_frame(const TrajectoryFrame& expected, const TrajectoryFrame& actual, double tolerance = 0)
{
    require(expected.step == actual.step && same_number(expected.time, actual.time) &&
        expected.bodies.size() == actual.bodies.size(), "Frame metadata differs");
    for (std::size_t i = 0; i < expected.bodies.size(); ++i) {
        const auto& a = expected.bodies[i];
        const auto& b = actual.bodies[i];
        const auto close = [=](double x, double y) {
            return tolerance == 0 ? same_number(x, y) :
                std::abs(x - y) <= tolerance * std::max({1.0, std::abs(x), std::abs(y)});
        };
        require(a.id == b.id && a.color == b.color && close(a.radius, b.radius) &&
            close(a.position.x, b.position.x) && close(a.position.y, b.position.y) &&
            close(a.position.z, b.position.z), "Particle data differs");
    }
}

void compare_files(const fs::path& full, const fs::path& subset, std::size_t interval, double tolerance)
{
    const auto expected = read(full);
    const auto actual = read(subset);
    std::size_t j = 0;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (i % interval == 0 || i + 1 == expected.size()) {
            require(j < actual.size(), "Missing recorded frame");
            compare_frame(expected[i], actual[j++], tolerance);
        }
    }
    require(j == actual.size(), "Unexpected extra recorded frame");
}

void check_binary()
{
    const fs::path valid = "round-trip-test.bin";
    const auto id = std::numeric_limits<std::uint64_t>::max() - 1;
    const TrajectoryFrame first{0, 0, {
        {1, {-0.0, std::nextafter(1.0, 2.0), -3.5}, 0.015, {}},
        {id, {5, 6, 7}, 0.04, {{0, 128, 255}}}}};
    const TrajectoryFrame merged{10, std::nextafter(0.1, 1.0), {
        {id + 1, {4, 5, 6}, 0.05, {{0, 0, 0}}}}};
    {
        BinaryTrajectoryWriter writer(valid);
        writer.write(first);
        writer.write(merged);
        writer.close();
    }
    const auto frames = read(valid);
    require(frames.size() == 2, "Expected two binary frames");
    compare_frame(first, frames[0]);
    compare_frame(merged, frames[1]);

    std::ifstream file(valid, std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>{file}, {}};
    file.close();
    require(bytes.substr(0, 12) == std::string("NBODYTRJ\1\0\0\0", 12) &&
        bytes.substr(36, 8) == std::string("\1\0\0\0\0\0\0\0", 8), "Wrong binary wire encoding");
    const auto rejects = [&](const std::string& contents) {
        {
            std::ofstream out("invalid-trajectory-test.bin", std::ios::binary);
            out.write(contents.data(), contents.size());
        }
        try {
            read("invalid-trajectory-test.bin");
        } catch (const std::runtime_error&) {
            return;
        }
        throw std::runtime_error("Malformed binary file accepted");
    };
    rejects(bytes.substr(0, 6));
    rejects(bytes.substr(0, bytes.size() - 1));
    rejects(bytes.substr(0, bytes.size() - 24));
    rejects(bytes.substr(0, 37));
    rejects(bytes + 'x');
    auto invalid = bytes;
    invalid[8] = 2;
    rejects(invalid);
    invalid = bytes;
    invalid.replace(28, 8, 8, '\xff');
    rejects(invalid);
    invalid = bytes;
    invalid.replace(80, 8, bytes.substr(36, 8));
    rejects(invalid);
    invalid = bytes;
    invalid[79] = '\x01'; // Invalid packed color in the first body.
    rejects(invalid);
}

void check_playback()
{
    using namespace viewer;
    const std::vector<Frame> frames{
        {0, {{{0, 0, 0}, 1, 0}, {{3, 0, 0}, 1, 1}}, 0},
        {1, {{{2, 0, 0}, 1, 0}, {{4, 0, 0}, 2, 2}}, 10},
        {1.2, {{{3, 0, 0}, 1, 0}, {{5, 0, 0}, 2, 2}}, 12}
    };
    Playback playback(frames);
    playback.update(0.5);
    require(playback.index() == 0 && playback.frame().time == 0.5 &&
        playback.frame().bodies[0].position[0] == 1 &&
        playback.frame().bodies[1].position[0] == 3 && playback.frame().bodies[1].id == 1,
        "Interpolation connected particles across a merge or used the wrong time");
    playback.toggle_pause();
    playback.update(0.5);
    require(playback.frame().time == 0.5, "Paused playback moved");
    playback.toggle_pause();
    playback.update(0.5);
    require(playback.index() == 1 && playback.frame().bodies[1].id == 2, "Merged ID missing at boundary");
    playback.update(0.25);
    require(playback.index() == 2 && playback.frame().time == 1.2, "Final state was not held");
    playback.update(0.10);
    require(playback.index() == 0 && playback.frame().time > 0, "Playback did not loop at integration cadence");
    playback.restart();
    require(playback.frame().time == 0, "Restart retained interpolated state");
}

void check_preference()
{
    const fs::path dir = "trajectory-preference-test";
    fs::create_directories(dir);
    const auto csv = dir / "trajectory.csv";
    const auto bin = dir / "trajectory.bin";
    fs::remove(bin);
    std::ofstream(csv) << "CSV";
    require(viewer::preferred_trajectory(dir) == csv, "Missing CSV fallback");
    std::ofstream(bin) << "binary";
    fs::last_write_time(bin, fs::last_write_time(csv) + std::chrono::seconds(10));
    require(viewer::preferred_trajectory(csv) == bin, "Binary was not preferred");
    fs::last_write_time(bin, fs::last_write_time(csv) - std::chrono::seconds(10));
    require(viewer::preferred_trajectory(csv) == csv, "Stale binary shadowed newer CSV output");
}
} // namespace

int main(int argc, char* argv[])
{
    try {
        if (argc == 4 || argc == 5) {
            compare_files(argv[1], argv[2], std::stoull(argv[3]), argc == 5 ? std::stod(argv[4]) : 0);
        } else {
            check_binary();
            check_playback();
            check_preference();
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
