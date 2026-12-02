set(work "${CMAKE_CURRENT_BINARY_DIR}/mpi-workflow-${RANKS}")
set(launcher "${MPIEXEC}" ${NUMPROC_FLAG} "${RANKS}" ${PREFLAGS} "${SIMULATOR}" ${POSTFLAGS})
file(MAKE_DIRECTORY "${work}/serial" "${work}/mpi")
set(config "${work}/batch.ini")
file(WRITE "${config}" [=[
[simulation]
name=uneven
mode=random
particles=19
steps=7
seed=712
output_interval=1

[simulation]
name=custom_merge
mode=custom
steps=4
dt=0.0001
collisions=true
collision_type=merge
output_interval=1
[particle]
name=anchor
mass=1
radius=0.2
position=0,0,0
velocity=9,0,0
color=255,10,0
fixed=true
[particle]
name=fixed
mass=1
radius=0.2
position=4,0,0
velocity=0,0,0
color=0,255,0
fixed=true
[particle]
name=moving
mass=1
radius=0.2
position=0.1,0,0
velocity=-0.1,0,0
color=0,0,255
fixed=false
[particle]
name=far
mass=1
radius=0.2
position=8,0,0
velocity=0,0,0
color=0,0,0
fixed=false
[visualization]
trails=true

[simulation]
name=tiny
mode=two-body
steps=4
collisions=true
collision_type=merge
min_radius=0.75
max_radius=0.75
output_interval=1
]=])

function(run dir)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${work}/${dir}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 30)
    if(NOT status STREQUAL "0")
        message(FATAL_ERROR "Run failed (${status})\n${output}\n${error}")
    endif()
    set(log "${output}" PARENT_SCOPE)
endfunction()

run(serial "${SIMULATOR}" --config "${config}" --backend serial --benchmark)
file(MAKE_DIRECTORY "${work}/mpi/output/stale" "${work}/mpi/saved_sim/keep")
file(WRITE "${work}/mpi/output/stale/trajectory.bin" "remove")
file(WRITE "${work}/mpi/saved_sim/keep/trajectory.bin" "preserve")
file(REMOVE "${work}/mpi/results.csv")
run(mpi ${launcher} --config "${config}" --backend mpi --benchmark-csv results.csv)
if(EXISTS "${work}/mpi/output/stale/trajectory.bin")
    message(FATAL_ERROR "MPI batch did not clean generated files")
endif()
file(READ "${work}/mpi/saved_sim/keep/trajectory.bin" saved)
if(NOT saved STREQUAL "preserve")
    message(FATAL_ERROR "MPI batch modified the archive")
endif()
string(REGEX MATCHALL "MPI processes: ${RANKS}\n" reports "${log}")
list(LENGTH reports report_count)
if(NOT report_count EQUAL 3 OR
   NOT log MATCHES "Force calls: 8 . Pair evaluations: 1368" OR
   NOT log MATCHES "Force calls: 5 . Pair evaluations: 18" OR
   NOT log MATCHES "Force calls: 5 . Pair evaluations: 1" OR
   NOT log MATCHES "Collision checks: 11" OR
   NOT log MATCHES "Batch summary . Completed: 3/3 . Final particles: 23 . Collisions: 2 . Merges: 2")
    message(FATAL_ERROR "Unexpected MPI reporting or operation counts:\n${log}")
endif()

math(EXPR base "171 / ${RANKS}")
math(EXPR extra "171 % ${RANKS}")
set(expected_pairs "")
math(EXPR rank_last "${RANKS} - 1")
foreach(rank RANGE 0 ${rank_last})
    set(rank_pairs ${base})
    if(rank LESS extra)
        math(EXPR rank_pairs "${rank_pairs} + 1")
    endif()
    math(EXPR rank_pairs "${rank_pairs} * 8")
    if(expected_pairs)
        string(APPEND expected_pairs "|")
    endif()
    string(APPEND expected_pairs "${rank_pairs}")
    if(NOT log MATCHES "Rank ${rank} . Pair evaluations: ${rank_pairs} . Calculation")
        message(FATAL_ERROR "MPI rank ${rank} did not report its expected workload")
    endif()
endforeach()
if(RANKS GREATER 1)
    math(EXPR uneven_bytes "1984 * (${RANKS} - 1) + 3648 * ${RANKS}")
    math(EXPR merge_bytes "768 * (${RANKS} - 1) + 384 * ${RANKS}")
    if(NOT log MATCHES "MPI collective calls: 12 . Logical bytes: ${uneven_bytes}\n" OR
       NOT log MATCHES "MPI collective calls: 15 . Logical bytes: ${merge_bytes}\n")
        message(FATAL_ERROR "Incorrect MPI collective counts or payload bytes:\n${log}")
    endif()
elseif(NOT log MATCHES "MPI collective calls: 0 . Logical bytes: 0")
    message(FATAL_ERROR "One-rank MPI performed measured data collectives")
endif()

file(STRINGS "${work}/mpi/results.csv" rows)
list(LENGTH rows lines)
list(GET rows 0 header)
list(GET rows 1 uneven_row)
string(FIND "${uneven_row}" "\"${expected_pairs}\"" workload_column)
if(NOT lines EQUAL 4 OR NOT header MATCHES "rank_peak_memory_bytes" OR
   NOT uneven_row MATCHES "^3," OR workload_column EQUAL -1)
    message(FATAL_ERROR "Unexpected rank-zero benchmark CSV: ${rows}")
endif()

if(OPENMP)
    file(MAKE_DIRECTORY "${work}/openmp" "${work}/hybrid")
    run(openmp "${SIMULATOR}" --config "${config}" --backend openmp --threads 2 --benchmark)
    file(REMOVE "${work}/hybrid/results.csv")
    run(hybrid ${launcher} --config "${config}" --backend hybrid --threads "${THREADS}"
        --benchmark-csv results.csv)
    math(EXPR workers "${RANKS} * ${THREADS}")
    if(NOT log MATCHES "Backend: hybrid . Actual threads: ${THREADS}" OR
       NOT log MATCHES "Requested threads per process: ${THREADS}" OR
       NOT log MATCHES "Total parallel workers: ${workers} " OR
       NOT log MATCHES "Force calls: 8 . Pair evaluations: 1368" OR
       NOT log MATCHES "Collision checks: 11" OR
       NOT log MATCHES "Batch summary . Completed: 3/3 . Final particles: 23 . Collisions: 2 . Merges: 2")
        message(FATAL_ERROR "Unexpected hybrid reporting or counts:\n${log}")
    endif()
    file(STRINGS "${work}/hybrid/results.csv" hybrid_rows)
    list(LENGTH hybrid_rows hybrid_line_count)
    list(GET hybrid_rows 1 hybrid_uneven)
    list(GET hybrid_rows 2 hybrid_merge)
    set(expected_thread_pairs "")
    set(expected_merge_teams "")
    math(EXPR last_thread "${THREADS} - 1")
    foreach(rank RANGE 0 ${rank_last})
        math(EXPR rank_pairs "171 / ${RANKS}")
        if(rank LESS extra)
            math(EXPR rank_pairs "${rank_pairs} + 1")
        endif()
        math(EXPR thread_base "${rank_pairs} / ${THREADS}")
        math(EXPR thread_extra "${rank_pairs} % ${THREADS}")
        math(EXPR merge_team "6 / ${RANKS}")
        math(EXPR merge_extra "6 % ${RANKS}")
        if(rank LESS merge_extra)
            math(EXPR merge_team "${merge_team} + 1")
        endif()
        if(merge_team GREATER THREADS)
            set(merge_team "${THREADS}")
        elseif(merge_team EQUAL 0)
            set(merge_team 1)
        endif()
        if(rank GREATER 0)
            string(APPEND expected_thread_pairs "|")
            string(APPEND expected_merge_teams "|")
        endif()
        string(APPEND expected_merge_teams "${merge_team}")
        foreach(thread RANGE 0 ${last_thread})
            set(pairs "${thread_base}")
            if(thread LESS thread_extra)
                math(EXPR pairs "${pairs} + 1")
            endif()
            math(EXPR pairs "${pairs} * 8")
            if(thread GREATER 0)
                string(APPEND expected_thread_pairs ":")
            endif()
            string(APPEND expected_thread_pairs "${pairs}")
        endforeach()
    endforeach()
    string(FIND "${hybrid_uneven}" ",\"${expected_thread_pairs}\"" workload_column REVERSE)
    string(FIND "${hybrid_merge}" ",\"${expected_merge_teams}\"," team_column)
    if(NOT hybrid_line_count EQUAL 4 OR workload_column EQUAL -1 OR team_column EQUAL -1)
        message(FATAL_ERROR "Hybrid thread workload or rank team sizes differ from the expected distribution")
    endif()
endif()
foreach(name IN ITEMS uneven custom_merge tiny)
    foreach(extension IN ITEMS bin csv)
        run(mpi "${COMPARE}" "${work}/serial/output/${name}/trajectory.bin"
            "${work}/mpi/output/${name}/trajectory.${extension}" 1 2e-11)
    endforeach()
    if(OPENMP)
        run(mpi "${COMPARE}" "${work}/openmp/output/${name}/trajectory.bin"
            "${work}/mpi/output/${name}/trajectory.bin" 1 2e-11)
        foreach(backend IN ITEMS serial openmp mpi)
            run(hybrid "${COMPARE}" "${work}/${backend}/output/${name}/trajectory.bin"
                "${work}/hybrid/output/${name}/trajectory.bin" 1 2e-11)
        endforeach()
        run(hybrid "${COMPARE}" "${work}/hybrid/output/${name}/trajectory.bin"
            "${work}/hybrid/output/${name}/trajectory.csv" 1)
    endif()
endforeach()
file(SHA256 "${work}/serial/output/custom_merge/trajectory.view.ini" serial_view)
file(SHA256 "${work}/mpi/output/custom_merge/trajectory.view.ini" mpi_view)
if(NOT serial_view STREQUAL mpi_view)
    message(FATAL_ERROR "MPI sidecar differs from serial")
endif()

if(RANKS EQUAL 4)
    foreach(kind IN ITEMS config writer)
        if(kind STREQUAL "config")
            set(args --config missing.ini)
            set(diagnostic "Cannot open configuration file")
        else()
            file(WRITE "${work}/mpi/blocked" "ordinary file")
            set(args --steps 2 --output-dir blocked)
            set(diagnostic "blocked")
        endif()
        execute_process(COMMAND ${launcher} --backend mpi ${args} WORKING_DIRECTORY "${work}/mpi"
            RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 20)
        if(NOT status MATCHES "^[1-9][0-9]*$" OR NOT error MATCHES "${diagnostic}")
            message(FATAL_ERROR "MPI ${kind} failure did not stop cleanly (${status}):\n${output}\n${error}")
        endif()
    endforeach()
endif()
