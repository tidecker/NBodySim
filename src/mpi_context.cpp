#include "mpi_context.hpp"

#include <limits>
#include <stdexcept>

#ifdef NBODY_HAS_MPI
#include <mpi.h>
#endif

namespace nbody {

#ifdef NBODY_HAS_MPI
namespace {
void checked(int result, const char* operation)
{
    if (result != MPI_SUCCESS) {
        char message[MPI_MAX_ERROR_STRING]{};
        int length = 0;
        MPI_Error_string(result, message, &length);
        throw std::runtime_error(std::string(operation) + ": " + std::string(message, length));
    }
}

int mpi_count(std::size_t size)
{
    if (size > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw std::length_error("MPI message exceeds the element limit");
    }
    return static_cast<int>(size);
}

constexpr std::size_t values_per_particle = 11;
constexpr std::uint64_t has_color = 1u << 24;
constexpr std::uint64_t fixed = 1u << 25;
} // namespace
#endif

bool MpiContext::available()
{
#ifdef NBODY_HAS_MPI
    return true;
#else
    return false;
#endif
}

void MpiContext::start(int& argc, char**& argv)
{
#ifdef NBODY_HAS_MPI
    int provided = 0;
    if (MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &provided) != MPI_SUCCESS) {
        throw std::runtime_error("MPI_Init_thread failed");
    }
    active_ = true;
    checked(MPI_Comm_rank(MPI_COMM_WORLD, &rank_), "MPI_Comm_rank");
    checked(MPI_Comm_size(MPI_COMM_WORLD, &size_), "MPI_Comm_size");
    checked(MPI_Comm_set_errhandler(MPI_COMM_WORLD, MPI_ERRORS_RETURN), "MPI_Comm_set_errhandler");
    if (provided < MPI_THREAD_FUNNELED) {
        throw std::runtime_error("The MPI runtime did not provide MPI_THREAD_FUNNELED");
    }
#else
    (void)argc;
    (void)argv;
    throw std::invalid_argument("MPI backend unavailable. Build with NBODY_ENABLE_MPI=ON");
#endif
}

MpiContext::~MpiContext()
{
#ifdef NBODY_HAS_MPI
    if (active_) {
        MPI_Finalize();
    }
#endif
}

void MpiContext::abort() const noexcept
{
#ifdef NBODY_HAS_MPI
    if (active_ && size_ > 1) {
        MPI_Abort(MPI_COMM_WORLD, 1);
    }
#endif
}

void MpiContext::broadcast_config(std::string& text)
{
#ifdef NBODY_HAS_MPI
    if (size_ > 1) {
        std::uint64_t length = text.size();
        checked(MPI_Bcast(&length, 1, MPI_UINT64_T, 0, MPI_COMM_WORLD), "Broadcast config length");
        const auto count = mpi_count(length);
        text.resize(length);
        checked(MPI_Bcast(text.data(), count, MPI_CHAR, 0, MPI_COMM_WORLD), "Broadcast config");
    }
#else
    (void)text;
#endif
}

void MpiContext::broadcast_particles(std::vector<Particle>& particles, bool changed)
{
#ifdef NBODY_HAS_MPI
    if (size_ == 1) {
        return;
    }
    // Zero means no collision changed the state. A positive header encodes count + 1.
    std::uint64_t header = changed ? static_cast<std::uint64_t>(particles.size()) + 1 : 0;
    auto start = measure_ ? Clock::now() : Clock::time_point{};
    checked(MPI_Bcast(&header, 1, MPI_UINT64_T, 0, MPI_COMM_WORLD), "Broadcast particle count");
    record(start, static_cast<std::uint64_t>(size_ - 1) * sizeof(header));
    if (header == 0) {
        return;
    }
    const auto count = header - 1;
    if (count > static_cast<std::uint64_t>(std::numeric_limits<int>::max()) / values_per_particle) {
        throw std::length_error("Too many particles for the MPI state broadcast");
    }
    values_.resize(count * values_per_particle);
    metadata_.resize(count * 2);
    if (is_root()) {
        for (std::size_t i = 0; i < particles.size(); ++i) {
            const auto& p = particles[i];
            auto* v = values_.data() + i * values_per_particle;
            *v++ = p.mass;
            for (const auto xyz : {p.position, p.velocity, p.acceleration}) {
                *v++ = xyz.x;
                *v++ = xyz.y;
                *v++ = xyz.z;
            }
            *v = p.radius;
            metadata_[2 * i] = p.id;
            std::uint64_t flags = p.fixed ? fixed : 0;
            if (p.color) {
                const auto& rgb = *p.color;
                flags |= has_color | rgb[0] | (rgb[1] << 8) | (rgb[2] << 16);
            }
            metadata_[2 * i + 1] = flags;
        }
    }
    start = measure_ ? Clock::now() : Clock::time_point{};
    checked(MPI_Bcast(values_.data(), mpi_count(values_.size()), MPI_DOUBLE, 0, MPI_COMM_WORLD),
            "Broadcast particle values");
    record(start, static_cast<std::uint64_t>(size_ - 1) * values_.size() * sizeof(double));
    start = measure_ ? Clock::now() : Clock::time_point{};
    checked(MPI_Bcast(metadata_.data(), mpi_count(metadata_.size()), MPI_UINT64_T, 0, MPI_COMM_WORLD),
            "Broadcast particle metadata");
    record(start, static_cast<std::uint64_t>(size_ - 1) * metadata_.size() * sizeof(std::uint64_t));
    if (!is_root()) {
        particles.resize(count);
        for (std::size_t i = 0; i < particles.size(); ++i) {
            const auto* v = values_.data() + i * values_per_particle;
            const auto flags = metadata_[2 * i + 1];
            auto& p = particles[i];
            p = {v[0], {v[1], v[2], v[3]}, {v[4], v[5], v[6]}, {v[7], v[8], v[9]}, v[10],
                 static_cast<std::size_t>(metadata_[2 * i]), (flags & fixed) != 0, {}};
            if (flags & has_color) {
                p.color = {{static_cast<unsigned>(flags & 255), static_cast<unsigned>((flags >> 8) & 255),
                            static_cast<unsigned>((flags >> 16) & 255)}};
            }
        }
    }
#else
    (void)particles;
    (void)changed;
#endif
}

void MpiContext::sum_accelerations(std::vector<double>& acceleration)
{
#ifdef NBODY_HAS_MPI
    const auto start = measure_ ? Clock::now() : Clock::time_point{};
    checked(MPI_Allreduce(MPI_IN_PLACE, acceleration.data(), mpi_count(acceleration.size()),
                          MPI_DOUBLE, MPI_SUM, MPI_COMM_WORLD), "Reduce gravitational acceleration");
    record(start, static_cast<std::uint64_t>(size_) * acceleration.size() * sizeof(double));
#else
    (void)acceleration;
#endif
}

void MpiContext::begin_run(bool measure)
{
    measure_ = false;
    traffic_ = {};
    barrier();
    measure_ = measure;
}

void MpiContext::end_run()
{
    barrier();
    measure_ = false;
}

void MpiContext::barrier()
{
#ifdef NBODY_HAS_MPI
    if (size_ > 1) {
        const auto start = measure_ ? Clock::now() : Clock::time_point{};
        checked(MPI_Barrier(MPI_COMM_WORLD), "MPI run barrier");
        if (measure_) {
            traffic_.synchronization += Clock::now() - start;
            ++traffic_.collective_calls;
        }
    }
#endif
}

void MpiContext::record(Clock::time_point start, std::uint64_t bytes)
{
    if (measure_) {
        traffic_.communication += Clock::now() - start;
        traffic_.logical_bytes += bytes;
        ++traffic_.collective_calls;
    }
}

std::vector<RankSample> MpiContext::gather(const RankSample& local) const
{
#ifdef NBODY_HAS_MPI
    if (size_ > 1) {
        const std::uint64_t counts[] = {local.pairs, local.peak_memory_bytes,
                                        static_cast<std::uint64_t>(local.threads)};
        const double times[] = {local.calculation_seconds, local.communication_seconds,
                                local.synchronization_seconds, local.reduction_seconds};
        const auto rank_count = is_root() ? static_cast<std::size_t>(size_) : 0;
        std::vector<std::uint64_t> all_counts(3 * rank_count);
        std::vector<double> all_times(4 * rank_count);
        checked(MPI_Gather(counts, 3, MPI_UINT64_T, all_counts.data(), 3, MPI_UINT64_T, 0, MPI_COMM_WORLD),
                "Gather rank counters");
        checked(MPI_Gather(times, 4, MPI_DOUBLE, all_times.data(), 4, MPI_DOUBLE, 0, MPI_COMM_WORLD),
                "Gather rank timings");
        std::vector<int> team_sizes(rank_count), offsets(rank_count);
        std::size_t worker_count = 0;
        for (std::size_t rank = 0; rank < rank_count; ++rank) {
            team_sizes[rank] = mpi_count(all_counts[3 * rank + 2]);
            offsets[rank] = mpi_count(worker_count);
            worker_count += team_sizes[rank];
        }
        std::vector<std::uint64_t> all_thread_pairs(mpi_count(worker_count));
        checked(MPI_Gatherv(local.thread_pairs.data(), local.threads, MPI_UINT64_T,
                            all_thread_pairs.data(), team_sizes.data(), offsets.data(), MPI_UINT64_T,
                            0, MPI_COMM_WORLD), "Gather thread counters");
        std::vector<RankSample> ranks;
        ranks.reserve(rank_count);
        for (std::size_t rank = 0; rank < rank_count; ++rank) {
            const auto begin = all_thread_pairs.begin() + offsets[rank];
            ranks.push_back({all_counts[3 * rank], all_counts[3 * rank + 1],
                all_times[4 * rank], all_times[4 * rank + 1], all_times[4 * rank + 2],
                team_sizes[rank], all_times[4 * rank + 3], {begin, begin + team_sizes[rank]}});
        }
        return ranks;
    }
#endif
    return {local};
}

} // namespace nbody
