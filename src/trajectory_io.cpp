#include "trajectory_io.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace nbody {
namespace {
using Clock = std::chrono::steady_clock;
using Byte = unsigned char;

// Version 1 stores unsigned integers and IEEE-754 binary64 values in little endian.
constexpr std::array<Byte, 12> header{'N', 'B', 'O', 'D', 'Y', 'T', 'R', 'J', 1, 0, 0, 0};
constexpr std::size_t frame_header_size = 24; // step, time, body count
constexpr std::size_t body_size = 44; // ID, XYZ, radius, RGB or absent-color marker
constexpr std::uint32_t no_color = 0xffffffffu;
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);

template<typename UInt>
void put_uint(Byte*& target, UInt value)
{
    for (std::size_t i = 0; i < sizeof(UInt); ++i) {
        *target++ = static_cast<Byte>(value >> (8 * i));
    }
}

template<typename UInt>
UInt get_uint(const Byte*& source)
{
    UInt value = 0;
    for (std::size_t i = 0; i < sizeof(UInt); ++i) {
        value |= static_cast<UInt>(*source++) << (8 * i);
    }
    return value;
}

void put_double(Byte*& target, double value)
{
    std::uint64_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    put_uint(target, bits);
}

double get_double(const Byte*& source)
{
    const auto bits = get_uint<std::uint64_t>(source);
    double value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

std::size_t block_size(std::uint64_t count)
{
    if (count > (std::numeric_limits<std::size_t>::max() - frame_header_size) / body_size ||
        count > (static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max()) -
                 frame_header_size) / body_size) {
        throw std::runtime_error("Trajectory frame is too large");
    }
    return static_cast<std::size_t>(count) * body_size;
}

bool valid_frame(const TrajectoryFrame& frame, bool first, std::uint64_t previous_step, double previous_time)
{
    return std::isfinite(frame.time) && (first ? frame.step == 0 && frame.time == 0 :
        frame.step > previous_step && frame.time > previous_time);
}

bool valid_body(const TrajectoryBody& body)
{
    return std::isfinite(body.position.x) && std::isfinite(body.position.y) &&
        std::isfinite(body.position.z) && std::isfinite(body.radius) && body.radius >= 0;
}

class LoadTimer {
public:
    explicit LoadTimer(LoadTimes* times) : times_(times) {}

    template<typename Action>
    auto read(Action action)
    {
        if (!times_) {
            return action();
        }
        const auto start = Clock::now();
        const auto result = action();
        reading_ += Clock::now() - start;
        return result;
    }

    void report(const ReadProgress& progress, double fraction)
    {
        if (progress) {
            const auto start = Clock::now();
            progress(fraction);
            reporting_ += Clock::now() - start;
        }
    }

    void finish()
    {
        if (times_) {
            times_->reading = reading_;
            times_->loading = Clock::now() - start_ - reading_ - reporting_;
        }
    }

private:
    LoadTimes* times_;
    Clock::time_point start_ = Clock::now();
    Clock::duration reading_{}, reporting_{};
};

template<typename T>
auto parse_chars(std::string_view field, T& number, int)
    -> decltype(std::from_chars(field.data(), field.data(), number), bool{})
{
    if (!field.empty() && field.front() == '+') {
        field.remove_prefix(1);
        if (field.empty() || field.front() == '-' || field.front() == '+') {
            return false;
        }
    }
    const auto end = field.data() + field.size();
    const auto result = std::from_chars(field.data(), end, number);
    return result.ec == std::errc{} && result.ptr == end;
}

// Older C++17 standard libraries may only provide integer from_chars.
template<typename T>
bool parse_chars(std::string_view field, T& number, long)
{
    std::istringstream input{std::string(field)};
    input.imbue(std::locale::classic());
    return (input >> std::noskipws >> number) && input.peek() == std::char_traits<char>::eof();
}

template<typename T>
T number(std::string_view field)
{
    T result{};
    if (!parse_chars(field, result, 0) || !std::isfinite(result)) {
        throw std::runtime_error("expected a finite numeric field");
    }
    return result;
}

} // namespace

BinaryTrajectoryWriter::BinaryTrajectoryWriter(const std::filesystem::path& path)
{
    file_.exceptions(std::ios::failbit | std::ios::badbit);
    file_.open(path, std::ios::binary);
    file_.write(reinterpret_cast<const char*>(header.data()), header.size());
}

void BinaryTrajectoryWriter::write(const TrajectoryFrame& frame)
{
    if (frame.bodies.empty()) {
        throw std::runtime_error("Cannot write an empty trajectory frame");
    }
    block_.resize(frame_header_size + block_size(frame.bodies.size()));
    auto* target = block_.data();
    put_uint(target, frame.step);
    put_double(target, frame.time);
    put_uint(target, static_cast<std::uint64_t>(frame.bodies.size()));
    for (const auto& body : frame.bodies) {
        put_uint(target, body.id);
        put_double(target, body.position.x);
        put_double(target, body.position.y);
        put_double(target, body.position.z);
        put_double(target, body.radius);
        const auto color = body.color ? (*body.color)[0] | ((*body.color)[1] << 8) |
            ((*body.color)[2] << 16) : no_color;
        put_uint(target, static_cast<std::uint32_t>(color));
    }
    file_.write(reinterpret_cast<const char*>(block_.data()), block_.size());
}

void BinaryTrajectoryWriter::close()
{
    // A zero frame header marks a completed stream, including at frame boundaries.
    constexpr std::array<char, frame_header_size> footer{};
    file_.write(footer.data(), footer.size());
    file_.close();
}

void read_binary_trajectory(const std::filesystem::path& path, const ReadFrame& consume,
                            const ReadProgress& progress, LoadTimes* times)
{
    LoadTimer timer(times);
    std::ifstream input;
    std::uintmax_t remaining = timer.read([&] {
        input.open(path, std::ios::binary);
        if (!input) {
            throw std::runtime_error("Cannot open trajectory: " + path.string());
        }
        return std::filesystem::file_size(path);
    });
    const auto total = remaining;
    const auto read = [&](Byte* into, std::size_t size) {
        if (size > remaining || !timer.read([&] {
                return static_cast<bool>(input.read(reinterpret_cast<char*>(into), size));
            })) {
            throw std::runtime_error("Incomplete binary trajectory: " + path.string());
        }
        remaining -= size;
    };

    std::array<Byte, header.size()> file_header{};
    read(file_header.data(), file_header.size());
    if (file_header != header) {
        throw std::runtime_error("Unknown binary trajectory signature or version");
    }
    TrajectoryFrame frame;
    std::array<Byte, frame_header_size> frame_header{};
    std::vector<Byte> block;
    bool first = true;
    std::size_t frames_read = 0;
    while (true) {
        read(frame_header.data(), frame_header.size());
        const Byte* source = frame_header.data();
        const auto previous_step = frame.step;
        const auto previous_time = frame.time;
        frame.step = get_uint<std::uint64_t>(source);
        frame.time = get_double(source);
        const auto count = get_uint<std::uint64_t>(source);
        if (count == 0) {
            if (first || remaining != 0 ||
                std::any_of(frame_header.begin(), frame_header.end(), [](Byte byte) { return byte != 0; }) ||
                input.peek() != std::char_traits<char>::eof() || input.bad()) {
                throw std::runtime_error("Invalid binary trajectory footer");
            }
            break;
        }
        if (!valid_frame(frame, first, previous_step, previous_time)) {
            throw std::runtime_error("Binary frame steps and times must start at zero and increase");
        }
        const auto bytes = block_size(count);
        if (bytes > remaining || remaining - bytes < frame_header_size) {
            throw std::runtime_error("Incomplete binary trajectory frame");
        }
        block.resize(bytes);
        read(block.data(), block.size());
        source = block.data();
        frame.bodies.clear();
        frame.bodies.reserve(static_cast<std::size_t>(count));
        for (std::uint64_t i = 0; i < count; ++i) {
            TrajectoryBody body;
            body.id = get_uint<std::uint64_t>(source);
            body.position = {get_double(source), get_double(source), get_double(source)};
            body.radius = get_double(source);
            const auto color = get_uint<std::uint32_t>(source);
            if (color != no_color) {
                if (color > 0x00ffffffu) {
                    throw std::runtime_error("Invalid binary trajectory color");
                }
                body.color = {{color & 255, (color >> 8) & 255, (color >> 16) & 255}};
            }
            if (!valid_body(body) || (!frame.bodies.empty() && body.id <= frame.bodies.back().id)) {
                throw std::runtime_error("Invalid binary trajectory particle or particle ID order");
            }
            frame.bodies.push_back(body);
        }
        consume(frame);
        first = false;
        if (++frames_read % 32 == 0 || bytes >= 262144) {
            timer.report(progress, static_cast<double>(total - remaining) / total);
        }
    }
    input.clear();
    input.close();
    if (!input) {
        throw std::runtime_error("Error closing trajectory: " + path.string());
    }
    timer.report(progress, 1);
    timer.finish();
}

void read_csv_trajectory(const std::filesystem::path& path, const ReadFrame& consume,
                         const ReadProgress& progress, LoadTimes* times)
{
    LoadTimer timer(times);
    std::ifstream input;
    timer.read([&] {
        input.open(path, std::ios::binary);
        return input.is_open();
    });
    if (!input) {
        throw std::runtime_error("Cannot open trajectory: " + path.string());
    }
    std::error_code size_error;
    const auto size = progress ? std::filesystem::file_size(path, size_error) : 0;
    std::string line;
    const auto read_line = [&] {
        if (!timer.read([&] { return static_cast<bool>(std::getline(input, line)); })) {
            return false;
        }
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        return true;
    };
    read_line();
    const bool has_color = line == "step,time,particle_id,x,y,z,radius,red,green,blue";
    const bool has_radius = has_color || line == "step,time,particle_id,x,y,z,radius";
    if (!has_radius && line != "step,time,particle_id,x,y,z") {
        throw std::runtime_error("Expected CSV header step,time,particle_id,x,y,z[,radius[,red,green,blue]]");
    }
    TrajectoryFrame frame;
    std::size_t line_number = 1;
    while (read_line()) {
        ++line_number;
        if (progress && line_number % 2048 == 0) {
            const auto position = input.tellg();
            timer.report(progress, !size_error && size > 0 && position >= 0
                ? std::min(0.999, static_cast<double>(position) / size) : 0);
        }
        try {
            std::array<std::string_view, 10> fields;
            const std::size_t field_count = has_color ? 10 : has_radius ? 7 : 6;
            std::string_view row = line;
            for (std::size_t i = 0; i < field_count; ++i) {
                const auto comma = row.find(',');
                if ((comma == std::string_view::npos) != (i + 1 == field_count)) {
                    throw std::runtime_error("unexpected number of fields");
                }
                fields[i] = row.substr(0, comma);
                if (comma != std::string_view::npos) {
                    row.remove_prefix(comma + 1);
                }
            }
            const auto step = number<std::uint64_t>(fields[0]);
            const auto time = number<double>(fields[1]);
            TrajectoryBody body{number<std::uint64_t>(fields[2]),
                {number<double>(fields[3]), number<double>(fields[4]), number<double>(fields[5])},
                has_radius ? number<double>(fields[6]) : 0, std::nullopt};
            if (has_radius && body.radius <= 0) {
                throw std::runtime_error("radius must be positive");
            }
            if (has_color && !(fields[7].empty() && fields[8].empty() && fields[9].empty())) {
                body.color.emplace();
                for (std::size_t i = 0; i < 3; ++i) {
                    const auto channel = number<unsigned>(fields[7 + i]);
                    if (channel > 255) {
                        throw std::runtime_error("color channels must be between 0 and 255");
                    }
                    (*body.color)[i] = channel;
                }
            }
            if (frame.bodies.empty() || step != frame.step) {
                const bool first = frame.bodies.empty();
                TrajectoryFrame next{step, time, {}};
                if (!valid_frame(next, first, frame.step, frame.time)) {
                    throw std::runtime_error("frame steps and times must start at zero and increase");
                }
                if (!first) {
                    consume(frame);
                }
                frame.step = step;
                frame.time = time;
                frame.bodies.clear();
            }
            if (time != frame.time || (!frame.bodies.empty() && body.id <= frame.bodies.back().id)) {
                throw std::runtime_error("expected one time per frame and unique, increasing particle IDs");
            }
            frame.bodies.push_back(body);
        } catch (const std::runtime_error& error) {
            throw std::runtime_error("CSV line " + std::to_string(line_number) + ": " + error.what());
        }
    }
    if (input.bad() || !input.eof()) {
        throw std::runtime_error("Error reading trajectory: " + path.string());
    }
    input.clear();
    input.close();
    if (!input) {
        throw std::runtime_error("Error closing trajectory: " + path.string());
    }
    if (frame.bodies.empty()) {
        throw std::runtime_error("Trajectory contains no frames");
    }
    consume(frame);
    timer.report(progress, 1);
    timer.finish();
}

} // namespace nbody
