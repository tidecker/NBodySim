#pragma once

#include "particle.hpp"

#include <memory>
#include <vector>

namespace nbody {

struct CudaParticleSource {
    Vec3 position;
    double mass;
    bool fixed;
};

class CudaForceCalculator {
public:
    void compute(std::vector<Particle>& particles, double softening_length);

private:
    struct DeviceDeleter {
        void operator()(void* pointer) const noexcept;
    };

    void reserve(std::size_t count);

    std::vector<CudaParticleSource> sources_;
    std::vector<Vec3> accelerations_;
    std::unique_ptr<CudaParticleSource, DeviceDeleter> device_sources_;
    std::unique_ptr<Vec3, DeviceDeleter> device_accelerations_;
    std::size_t capacity_ = 0;
};

} // namespace nbody
