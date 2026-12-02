#include "physics.hpp"
#include "presets.hpp"
#include "simulation.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using namespace nbody;

double norm(Vec3 v)
{
    return std::sqrt(dot(v, v));
}

void require_near(double actual, double expected, double tolerance, const char* message)
{
    if (!(std::abs(actual - expected) <= tolerance)) {
        std::cerr << "Expected " << expected << ", got " << actual
                  << " (tolerance " << tolerance << ")\n";
        throw std::runtime_error(message);
    }
}

Vec3 momentum(const std::vector<Particle>& particles)
{
    Vec3 total{};
    for (const auto& particle : particles) {
        total += particle.velocity * particle.mass;
    }
    return total;
}

double energy(const std::vector<Particle>& particles)
{
    double total = 0;
    for (std::size_t i = 0; i < particles.size(); ++i) {
        const auto& a = particles[i];
        total += 0.5 * a.mass * dot(a.velocity, a.velocity);
        for (std::size_t j = i + 1; j < particles.size(); ++j) {
            const auto& b = particles[j];
            const auto displacement = b.position - a.position;
            total -= gravitational_constant * a.mass * b.mass /
                     std::sqrt(dot(displacement, displacement) + softening * softening);
        }
    }
    return total;
}

void test_force()
{
    // At one softening length, softening reduces the Newtonian force by 2^(3/2).
    std::vector<Particle> particles{{2, {}, {}}, {3, {0, 0, softening}, {}}};
    const double expected_force =
        gravitational_constant * 6 / (softening * softening * std::sqrt(8.0));
    compute_accelerations(particles);
    const auto force_a = particles[0].acceleration * particles[0].mass;
    const auto force_b = particles[1].acceleration * particles[1].mass;
    require_near(norm(force_a - Vec3{0, 0, expected_force}), 0, 1e-10, "Force on A");
    require_near(norm(force_b - Vec3{0, 0, -expected_force}), 0, 1e-10, "Force on B");

    particles[1].position = particles[0].position;
    compute_accelerations(particles);
    for (const auto& particle : particles) {
        require_near(norm(particle.acceleration), 0, 0, "Coincident particle acceleration");
    }
}

void test_momentum()
{
    Simulation simulation(make_random_system(16, 42));
    const auto initial = momentum(simulation.particles());
    for (int i = 0; i < 1000; ++i) {
        simulation.advance(0.001);
        require_near(norm(momentum(simulation.particles()) - initial), 0, 1e-12,
                     "Total momentum drift");
    }
}

void test_energy()
{
    auto particles = make_two_body();
    for (auto& particle : particles) {
        particle.velocity = particle.velocity * 0.85;
    }
    Simulation simulation(particles);
    const double initial = energy(simulation.particles());
    for (int i = 0; i < 6000; ++i) {
        simulation.advance(0.001);
        const double relative_error = (energy(simulation.particles()) - initial) / initial;
        require_near(relative_error, 0, 1e-5, "Relative energy error in eccentric orbit");
    }
}

void test_orbit()
{
    const auto initial = make_two_body();
    Simulation simulation(initial);
    const double period = std::acos(-1.0) / norm(initial[0].velocity);
    constexpr int steps = 4000;
    for (int i = 0; i < steps; ++i) {
        simulation.advance(period / steps);
        const auto& particles = simulation.particles();
        require_near(norm(particles[1].position - particles[0].position), 1, 1e-5,
                     "Circular orbit separation");
        if (i + 1 == steps / 4) {
            require_near(norm(particles[0].position - Vec3{0, -0.5, 0}), 0, 1e-5,
                         "Position after a quarter orbit");
        }
    }
    require_near(norm(simulation.particles()[0].position - initial[0].position),
                 0, 1e-5, "Position after a full orbit");
}

void test_spatial_scale()
{
    const std::vector<Particle> initial{
        {1, {0, 0, 0}, {}, {}, 0.002, 0, true},
        {0.01, {softening, 0, 0}, {0, 4, 0}, {}, 0.003}
    };
    auto scaled = initial;
    constexpr double scale = 10;
    scale_initial_conditions(scaled, scale);
    require_near(scaled[1].mass, 10, 0, "Scaled mass");
    require_near(scaled[1].radius, 0.03, 1e-15, "Scaled radius");
    require_near(scaled[1].velocity.y, 40, 0, "Scaled velocity");
    Simulation baseline(initial);
    Simulation expanded(scaled, {}, softening * scale);
    for (int step = 0; step < 100; ++step) {
        baseline.advance(0.00001);
        expanded.advance(0.00001);
        const auto& a = baseline.particles()[1];
        const auto& b = expanded.particles()[1];
        require_near(norm(a.position - b.position * (1 / scale)), 0, 1e-13, "Scaled position");
        require_near(norm(a.velocity - b.velocity * (1 / scale)), 0, 1e-11, "Scaled orbit velocity");
    }
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc != 2) {
        return 1;
    }
    const std::string_view test = argv[1];
    try {
        if (test == "force") {
            test_force();
        } else if (test == "momentum") {
            test_momentum();
        } else if (test == "energy") {
            test_energy();
        } else if (test == "orbit") {
            test_orbit();
        } else if (test == "spatial_scale") {
            test_spatial_scale();
        } else {
            throw std::invalid_argument("Unknown test " + std::string(test));
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
