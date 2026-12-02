#pragma once

#include "csv.hpp"
#include "view_settings.hpp"

namespace viewer {

class Camera;

class Renderer {
public:
    Renderer(unsigned sphere_quality, const Camera& camera);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void draw(const std::vector<Frame>& frames, std::size_t index, const Frame& sample, const Camera& camera,
              const nbody::ViewSettings& settings, int width, int height);

private:
    struct Sphere {
        Position center;
        float radius;
        Position color;
    };
    struct Trail {
        Position start;
        Position end;
        Position color;
    };

    unsigned program_;
    unsigned arrays_[4]{};
    unsigned buffers_[6]{};
    int sphere_indices_ = 0;
    int eye_, right_, up_, forward_, lens_, size_, kind_, color_, viewport_, trail_width_;
    int min_sphere_pixels_;
    std::size_t last_index_ = static_cast<std::size_t>(-1);
    double last_sample_time_ = -1;
    std::size_t last_trail_index_ = static_cast<std::size_t>(-1);
    std::uint64_t last_trail_cutoff_ = 0;
    std::vector<Sphere> spheres_;
    std::vector<Trail> trails_;
    std::vector<Trail> trail_head_;
};

} // namespace viewer
