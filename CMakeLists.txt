cmake_minimum_required(VERSION 3.16)

project(NBodySim LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(NBODY_ENABLE_OPENMP "Build the optional OpenMP execution backend" OFF)
option(NBODY_ENABLE_MPI "Build the optional MPI execution backend" OFF)
add_library(nbody_core src/physics.cpp src/force_backend.cpp src/mpi_context.cpp src/simulation.cpp src/presets.cpp src/collisions.cpp)
target_include_directories(nbody_core PUBLIC include)
if(NBODY_ENABLE_OPENMP)
    find_package(OpenMP REQUIRED COMPONENTS CXX)
    target_link_libraries(nbody_core PRIVATE OpenMP::OpenMP_CXX)
    target_compile_definitions(nbody_core PRIVATE NBODY_HAS_OPENMP)
endif()
if(NBODY_ENABLE_MPI)
    set(MPI_CXX_SKIP_MPICXX TRUE)
    find_package(MPI REQUIRED COMPONENTS CXX)
    target_link_libraries(nbody_core PRIVATE MPI::MPI_CXX)
    target_compile_definitions(nbody_core PRIVATE NBODY_HAS_MPI)
endif()

add_library(nbody_view_settings src/view_settings.cpp)
target_include_directories(nbody_view_settings PUBLIC include)

add_library(nbody_trajectory_io src/trajectory_io.cpp)
target_include_directories(nbody_trajectory_io PUBLIC include)

add_executable(nbody_sim src/main.cpp src/config.cpp src/trajectory.cpp src/benchmark.cpp)
target_link_libraries(nbody_sim PRIVATE nbody_core nbody_view_settings nbody_trajectory_io)
if(WIN32)
    target_link_libraries(nbody_sim PRIVATE psapi)
endif()

add_executable(nbody_convert src/convert.cpp)
target_link_libraries(nbody_convert PRIVATE nbody_trajectory_io)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

option(NBODY_BUILD_VIEWER "Build the 3D OpenGL trajectory viewer" OFF)
if(NBODY_BUILD_VIEWER)
    enable_language(C)
    add_subdirectory(visualization)
endif()
