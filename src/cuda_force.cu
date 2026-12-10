#include "cuda_force.hpp"
#include "physics.hpp"

#include <cuda_runtime.h>

#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

namespace nbody {
namespace {

void check_cuda(cudaError_t status, const char* operation)
{
    if (status != cudaSuccess) {
        throw std::runtime_error(std::string(operation) + ": " + cudaGetErrorString(status));
    }
}

__global__ void calculate_accelerations(const CudaParticleSource* sources, Vec3* accelerations,
                                        std::size_t count, double softening_squared)
{
    const auto i = static_cast<std::size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i >= count) {
        return;
    }

    Vec3 sum{};
    if (!sources[i].fixed) {
        const Vec3 position = sources[i].position;
        for (std::size_t j = 0; j < count; ++j) {
            if (j == i) {
                continue;
            }
            const auto& other = sources[j];
            const double dx = other.position.x - position.x;
            const double dy = other.position.y - position.y;
            const double dz = other.position.z - position.z;
            const double distance_squared = dx * dx + dy * dy + dz * dz + softening_squared;
            const double field = gravitational_constant / (distance_squared * sqrt(distance_squared));
            sum.x += (dx * field) * other.mass;
            sum.y += (dy * field) * other.mass;
            sum.z += (dz * field) * other.mass;
        }
    }
    accelerations[i] = sum;
}

} // namespace

void require_cuda_device()
{
    int devices = 0;
    const auto status = cudaGetDeviceCount(&devices);
    if (status != cudaErrorNoDevice) {
        check_cuda(status, "CUDA backend unavailable (device or driver check failed)");
    }
    if (devices == 0) {
        throw std::runtime_error("CUDA backend unavailable: no CUDA GPU is visible. Check the GPU allocation and CUDA_VISIBLE_DEVICES.");
    }
}

void CudaForceCalculator::DeviceDeleter::operator()(void* pointer) const noexcept
{
    cudaFree(pointer);
}

void CudaForceCalculator::reserve(std::size_t count)
{
    if (count <= capacity_) {
        return;
    }
    void* pointer = nullptr;
    check_cuda(cudaMalloc(&pointer, count * sizeof(CudaParticleSource)), "Cannot allocate CUDA particle buffer");
    std::unique_ptr<CudaParticleSource, DeviceDeleter> sources(static_cast<CudaParticleSource*>(pointer));
    check_cuda(cudaMalloc(&pointer, count * sizeof(Vec3)), "Cannot allocate CUDA acceleration buffer");
    device_sources_ = std::move(sources);
    device_accelerations_.reset(static_cast<Vec3*>(pointer));
    capacity_ = count;
}

void CudaForceCalculator::compute(std::vector<Particle>& particles, double softening_length)
{
    const auto count = particles.size();
    if (count == 0) {
        return;
    }
    sources_.resize(count);
    accelerations_.resize(count);
    reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& particle = particles[i];
        sources_[i] = {particle.position, particle.mass, particle.fixed};
    }
    check_cuda(cudaMemcpy(device_sources_.get(), sources_.data(), count * sizeof(CudaParticleSource),
                          cudaMemcpyHostToDevice), "Cannot upload CUDA particle data");
    constexpr unsigned threads_per_block = 128;
    const auto blocks = static_cast<unsigned>((count - 1) / threads_per_block + 1);
    calculate_accelerations<<<blocks, threads_per_block>>>(
        device_sources_.get(), device_accelerations_.get(), count, softening_length * softening_length);
    check_cuda(cudaGetLastError(), "Cannot launch CUDA force kernel");
    // The blocking download waits for the kernel before the CPU advances the simulation.
    check_cuda(cudaMemcpy(accelerations_.data(), device_accelerations_.get(), count * sizeof(Vec3),
                          cudaMemcpyDeviceToHost), "Cannot download CUDA accelerations");
    for (std::size_t i = 0; i < count; ++i) {
        particles[i].acceleration = accelerations_[i];
    }
}

} // namespace nbody
