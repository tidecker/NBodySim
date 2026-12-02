#pragma once

#include <string_view>

namespace nbody {

class MpiContext;

enum class Backend { serial, openmp, mpi, hybrid };

inline bool uses_mpi(Backend backend)
{
    return backend == Backend::mpi || backend == Backend::hybrid;
}

inline bool uses_openmp(Backend backend)
{
    return backend == Backend::openmp || backend == Backend::hybrid;
}

struct ExecutionSettings {
    Backend backend = Backend::serial;
    int threads = 0; // OpenMP runtime default
    MpiContext* mpi = nullptr;
};

inline std::string_view backend_name(Backend backend)
{
    switch (backend) {
    case Backend::serial: return "serial";
    case Backend::openmp: return "openmp";
    case Backend::mpi: return "mpi";
    case Backend::hybrid: return "hybrid";
    }
    return "unknown";
}

bool openmp_available();

} // namespace nbody
