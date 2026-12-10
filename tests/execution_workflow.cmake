set(work "${CMAKE_CURRENT_BINARY_DIR}/execution-workflow-test")
file(MAKE_DIRECTORY "${work}/output/keep")
file(WRITE "${work}/output/keep/trajectory.csv" "original")
file(WRITE "${work}/batch.ini" [=[
[simulation]
name=merge
mode=two-body
steps=3
collisions=true
collision_type=merge
min_radius=0.75
max_radius=0.75
]=])
file(REMOVE "${work}/results.csv")

function(run expected)
    execute_process(COMMAND "${SIMULATOR}" ${ARGN} WORKING_DIRECTORY "${work}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT status STREQUAL "${expected}")
        message(FATAL_ERROR "Expected ${expected}, got ${status} from ${ARGN}\n${output}\n${error}")
    endif()
    set(log "${output}" PARENT_SCOPE)
    set(error "${error}" PARENT_SCOPE)
endfunction()

run(0 --config batch.ini --benchmark-csv results.csv --backend serial --no-trajectory)
if(NOT log MATCHES "Backend: serial . Actual threads: 1 . Initial particles: 2" OR
   NOT log MATCHES "Force calls: 4 . Pair evaluations: 1" OR
   NOT log MATCHES "Collision checks: 1" OR
   NOT log MATCHES "Final particles: 1 . Collisions: 1 . Merges: 1" OR
   NOT log MATCHES "File-writing time .s.: 0[.]000000" OR log MATCHES "100%" OR log MATCHES "Trajectory:")
    message(FATAL_ERROR "Unexpected benchmark metrics: ${log}")
endif()
if(NOT MPI_ENABLED OR NOT OPENMP)
    run(1 --config batch.ini --backend hybrid --threads 2)
    if(NOT error MATCHES "Hybrid backend requires NBODY_ENABLE_MPI=ON and NBODY_ENABLE_OPENMP=ON")
        message(FATAL_ERROR "Missing hybrid build diagnostic: ${error}")
    endif()
endif()

if(NOT MPI_ENABLED)
    run(1 --config batch.ini --backend mpi)
    if(NOT error MATCHES "MPI backend unavailable")
        message(FATAL_ERROR "Missing MPI-disabled diagnostic: ${error}")
    endif()
endif()
if(NOT CUDA_ENABLED)
    run(1 --config batch.ini --backend cuda)
    if(NOT error MATCHES "CUDA backend unavailable. Build with NBODY_ENABLE_CUDA=ON")
        message(FATAL_ERROR "Missing CUDA-disabled diagnostic: ${error}")
    endif()
endif()
file(READ "${work}/output/keep/trajectory.csv" previous)
if(NOT previous STREQUAL "original")
    message(FATAL_ERROR "Benchmark without trajectories changed previous output")
endif()
file(READ "${work}/results.csv" first)
run(0 --backend serial --benchmark-csv results.csv --no-trajectory --steps 2)
file(READ "${work}/results.csv" after)
string(FIND "${after}" "${first}" original_offset)
file(STRINGS "${work}/results.csv" rows)
list(LENGTH rows lines)
list(GET rows 0 header)
list(GET rows 1 first_row)
if(NOT original_offset EQUAL 0 OR NOT lines EQUAL 3 OR
   NOT header MATCHES "rank_thread_pair_evaluations" OR NOT first_row MATCHES "^3," OR
   NOT first MATCHES "pair_evaluations" OR NOT first MATCHES "collision_type=merge")
    message(FATAL_ERROR "Benchmark append or reproducibility data failed: ${after}")
endif()
foreach(version IN ITEMS 1 2)
    if(version EQUAL 1)
        set(first_new_column mpi_processes)
    else()
        set(first_new_column total_workers)
    endif()
    string(REGEX REPLACE ",${first_new_column},.*$" "" old_header "${header}")
    set(old_contents "${old_header}\n${version},previous benchmark row\n")
    file(WRITE "${work}/legacy-results.csv" "${old_contents}")
    run(1 --steps 0 --benchmark-csv legacy-results.csv --no-trajectory)
    file(READ "${work}/legacy-results.csv" previous_results)
    if(NOT error MATCHES "Use a new file for schema version 3" OR NOT previous_results STREQUAL old_contents)
        message(FATAL_ERROR "Legacy benchmark results were changed")
    endif()
endforeach()

run(1 --config batch.ini --steps 3 --no-trajectory)
if(NOT error MATCHES "--config accepts execution options only")
    message(FATAL_ERROR "Unexpected CLI message: ${error}")
endif()
run(1 --threads 2)
if(NOT error MATCHES "--threads requires --backend openmp")
    message(FATAL_ERROR "Unexpected CLI message: ${error}")
endif()
run(1 --backend openmp --threads 0)
if(NOT error MATCHES "--threads must be a positive integer")
    message(FATAL_ERROR "Unexpected CLI message: ${error}")
endif()
file(WRITE "${work}/unrelated.csv" "existing data\n")
run(1 --steps 0 --benchmark-csv unrelated.csv --no-trajectory)
file(READ "${work}/unrelated.csv" unrelated)
if(NOT error MATCHES "Benchmark CSV schema differs" OR NOT unrelated STREQUAL "existing data\n")
    message(FATAL_ERROR "Invalid benchmark target was changed")
endif()

if(OPENMP)
    file(WRITE "${work}/parallel.ini"
        "[simulation]\nname=cloud\nmode=random\nparticles=37\nsteps=6\noutput_interval=2\n")
    run(0 --backend openmp --threads 3 --config parallel.ini --metrics)
    if(NOT log MATCHES "Backend: openmp . Actual threads: 3" OR
       NOT log MATCHES "Force calls: 7 . Pair evaluations: 4662" OR
       NOT log MATCHES "Thread pairs: 1638:1554:1470")
        message(FATAL_ERROR "Unexpected OpenMP metrics: ${log}")
    endif()
    execute_process(COMMAND "${COMPARE}" output/cloud/trajectory.csv output/cloud/trajectory.bin 1
        WORKING_DIRECTORY "${work}" RESULT_VARIABLE comparison)
    if(NOT comparison STREQUAL "0")
        message(FATAL_ERROR "OpenMP trajectory formats disagreed")
    endif()
else()
    run(1 --config batch.ini --backend openmp --threads 2)
    if(NOT error MATCHES "OpenMP backend unavailable")
        message(FATAL_ERROR "Missing diagnostic in a serial-only build: ${error}")
    endif()
endif()
