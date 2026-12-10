add_executable(nbody_tests simulation_tests.cpp)
target_link_libraries(nbody_tests PRIVATE nbody_core)
foreach(test IN ITEMS force momentum energy orbit spatial_scale)
    add_test(NAME ${test} COMMAND nbody_tests ${test})
endforeach()

add_executable(nbody_preset_tests preset_tests.cpp)
target_link_libraries(nbody_preset_tests PRIVATE nbody_core)
add_test(NAME presets COMMAND nbody_preset_tests)

add_executable(nbody_collision_tests collision_tests.cpp)
target_link_libraries(nbody_collision_tests PRIVATE nbody_core)
add_test(NAME collisions COMMAND nbody_collision_tests)

add_executable(nbody_csv_tests csv_tests.cpp ../visualization/csv.cpp)
target_include_directories(nbody_csv_tests PRIVATE ../visualization)
target_link_libraries(nbody_csv_tests PRIVATE nbody_trajectory_io)
add_test(NAME trajectory_reader COMMAND nbody_csv_tests)

add_executable(nbody_trajectory_tests trajectory_tests.cpp ../visualization/csv.cpp ../visualization/playback.cpp)
target_include_directories(nbody_trajectory_tests PRIVATE ../visualization)
target_link_libraries(nbody_trajectory_tests PRIVATE nbody_trajectory_io)
add_test(NAME binary_and_playback COMMAND nbody_trajectory_tests)
add_test(NAME trajectory_workflow COMMAND "${CMAKE_COMMAND}"
    "-DSIMULATOR=$<TARGET_FILE:nbody_sim>" "-DCONVERTER=$<TARGET_FILE:nbody_convert>"
    "-DCOMPARE=$<TARGET_FILE:nbody_trajectory_tests>"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/trajectory_workflow.cmake"
    WORKING_DIRECTORY "${PROJECT_BINARY_DIR}")

add_test(NAME execution_workflow COMMAND "${CMAKE_COMMAND}"
    "-DSIMULATOR=$<TARGET_FILE:nbody_sim>" "-DOPENMP=${NBODY_ENABLE_OPENMP}"
    "-DMPI_ENABLED=${NBODY_ENABLE_MPI}" "-DCUDA_ENABLED=${NBODY_ENABLE_CUDA}"
    "-DCOMPARE=$<TARGET_FILE:nbody_trajectory_tests>"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/execution_workflow.cmake"
    WORKING_DIRECTORY "${PROJECT_BINARY_DIR}")
set_tests_properties(execution_workflow PROPERTIES ENVIRONMENT "OMP_DYNAMIC=FALSE;OMP_THREAD_LIMIT=8")

if(NBODY_ENABLE_CUDA)
    add_test(NAME cuda_workflow COMMAND "${CMAKE_COMMAND}"
        "-DSIMULATOR=$<TARGET_FILE:nbody_sim>" "-DCOMPARE=$<TARGET_FILE:nbody_trajectory_tests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cuda_workflow.cmake"
        WORKING_DIRECTORY "${PROJECT_BINARY_DIR}")
    set_tests_properties(cuda_workflow PROPERTIES LABELS cuda RESOURCE_LOCK cuda_gpu TIMEOUT 90)
endif()

if(NBODY_ENABLE_OPENMP)
    add_executable(nbody_parallel_tests parallel_tests.cpp)
    target_link_libraries(nbody_parallel_tests PRIVATE nbody_core)
    add_test(NAME openmp_equivalence COMMAND nbody_parallel_tests)
    set_tests_properties(openmp_equivalence PROPERTIES ENVIRONMENT "OMP_DYNAMIC=FALSE;OMP_THREAD_LIMIT=8")
endif()

if(NBODY_ENABLE_MPI AND MPIEXEC_EXECUTABLE)
    foreach(ranks IN ITEMS 1 2 4 8)
        if(NOT MPIEXEC_MAX_NUMPROCS OR ranks LESS_EQUAL MPIEXEC_MAX_NUMPROCS)
            set(threads 1)
            if(NBODY_ENABLE_OPENMP)
                math(EXPR threads "8 / ${ranks}")
                if(threads GREATER 4)
                    set(threads 4)
                endif()
                if(MPIEXEC_MAX_NUMPROCS)
                    math(EXPR available "${MPIEXEC_MAX_NUMPROCS} / ${ranks}")
                    if(threads GREATER available)
                        set(threads ${available})
                    endif()
                endif()
            endif()
            math(EXPR workers "${ranks} * ${threads}")
            add_test(NAME mpi_workflow_${ranks} COMMAND "${CMAKE_COMMAND}"
                "-DSIMULATOR=$<TARGET_FILE:nbody_sim>" "-DCOMPARE=$<TARGET_FILE:nbody_trajectory_tests>"
                "-DMPIEXEC=${MPIEXEC_EXECUTABLE}" "-DNUMPROC_FLAG=${MPIEXEC_NUMPROC_FLAG}"
                "-DPREFLAGS=${MPIEXEC_PREFLAGS}" "-DPOSTFLAGS=${MPIEXEC_POSTFLAGS}"
                "-DRANKS=${ranks}" "-DOPENMP=${NBODY_ENABLE_OPENMP}" "-DTHREADS=${threads}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/mpi_workflow.cmake"
                WORKING_DIRECTORY "${PROJECT_BINARY_DIR}")
            set_tests_properties(mpi_workflow_${ranks} PROPERTIES PROCESSORS ${workers} TIMEOUT 90
                ENVIRONMENT "OMP_DYNAMIC=FALSE;OMP_THREAD_LIMIT=8;OMPI_MCA_hwloc_base_binding_policy=none")
        endif()
    endforeach()
endif()

set_target_properties(nbody_tests nbody_preset_tests nbody_collision_tests nbody_csv_tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

foreach(case IN ITEMS execution validation)
    add_test(NAME batch_${case} COMMAND "${CMAKE_COMMAND}"
        "-DSIMULATOR=$<TARGET_FILE:nbody_sim>" "-DCASE=${case}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/batch_tests.cmake"
        WORKING_DIRECTORY "${PROJECT_BINARY_DIR}")
endforeach()
