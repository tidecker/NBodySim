#include "playback.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace viewer {

void Playback::update(double elapsed)
{
    if (paused_ || frames_.size() < 2) {
        return;
    }
    // Keep the original end pause of one integration step, even for sparse output.
    const double last = frames_.back().time;
    const auto& penultimate = frames_[frames_.size() - 2];
    const auto steps = std::max<std::uint64_t>(1, frames_.back().step - penultimate.step);
    const double duration = last + (last - penultimate.time) / steps;
    time_ = std::fmod(time_ + elapsed * speed_, duration);
    const auto next = std::upper_bound(frames_.begin(), frames_.end(), time_,
        [](double time, const Frame& frame) { return time < frame.time; });
    index_ = static_cast<std::size_t>(std::distance(frames_.begin(), next) - 1);
    const auto& current = frames_[index_];
    interpolating_ = next != frames_.end() && time_ > current.time;
    if (!interpolating_) {
        return;
    }

    const double fraction = (time_ - current.time) / (next->time - current.time);
    interpolated_ = current;
    interpolated_.time = time_;
    auto following = next->bodies.begin();
    for (auto& body : interpolated_.bodies) {
        while (following != next->bodies.end() && following->id < body.id) {
            ++following;
        }
        // Keep disappearing bodies until the next recorded state. New IDs first
        // appear at that boundary, so no paths are invented through a merge.
        if (following != next->bodies.end() && following->id == body.id) {
            for (std::size_t axis = 0; axis < body.position.size(); ++axis) {
                body.position[axis] = static_cast<float>((1 - fraction) * body.position[axis] +
                    fraction * following->position[axis]);
            }
        }
    }
}

void Playback::restart()
{
    time_ = 0;
    index_ = 0;
    interpolating_ = false;
}

void Playback::change_speed(double factor)
{
    speed_ = std::clamp(speed_ * factor, 1.0 / 16, 16.0);
}

} // namespace viewer
