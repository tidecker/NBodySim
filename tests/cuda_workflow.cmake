set(work "${CMAKE_CURRENT_BINARY_DIR}/cuda-workflow")
file(MAKE_DIRECTORY "${work}/serial" "${work}/cuda")
set(config "${work}/batch.ini")
file(WRITE "${config}" [=[
[simulation]
name=cloud
mode=random
particles=259
seed=712
steps=8
spatial_scale=2
output_interval=1
collisions=false

[simulation]
name=elastic
mode=two-body
steps=4
output_interval=1
collisions=true
collision_type=elastic
min_radius=0.75
max_radius=0.75

[simulation]
name=merge
mode=custom
steps=8
dt=0.001
output_interval=1
collisions=true
collision_type=merge
[particle]
name=anchor
mass=2
radius=0.2
position=0,0,0
velocity=0,0,0
fixed=true
color=255,10,0
[particle]
name=moving
mass=1
radius=0.2
position=0.1,0,0
velocity=-0.1,0,0
color=0,255,0
fixed=false
[particle]
name=far
mass=1
radius=0.02
position=2,0,0
velocity=0,0.2,0
color=0,0,255
fixed=false

[simulation]
name=single_remnant
mode=two-body
steps=4
output_interval=1
collisions=true
collision_type=merge
min_radius=0.75
max_radius=0.75
]=])

function(run backend)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${work}/${backend}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT status STREQUAL "0")
        message(FATAL_ERROR "${backend}: ${ARGN} failed (${status})\n${output}\n${error}")
    endif()
    set(log "${output}" PARENT_SCOPE)
endfunction()

run(serial "${SIMULATOR}" --backend serial --config "${config}" --metrics)
file(REMOVE "${work}/cuda/results.csv")
run(cuda "${SIMULATOR}" --backend cuda --config "${config}" --benchmark-csv results.csv)
if(NOT log MATCHES "Backend: cuda . Actual threads: 1" OR
   NOT log MATCHES "Force calls: 9 . Pair evaluations: 300699" OR
   NOT log MATCHES "Force calls: 9 . Pair evaluations: 11" OR
   NOT log MATCHES "Force calls: 5 . Pair evaluations: 1" OR
   NOT log MATCHES "Final particles: 2 . Collisions: [1-9][0-9]* . Merges: 0" OR
   NOT log MATCHES "Final particles: 2 . Collisions: 1 . Merges: 1" OR
   NOT log MATCHES "Final particles: 1 . Collisions: 1 . Merges: 1" OR
   NOT log MATCHES "File-writing time" OR NOT log MATCHES "Total execution time")
    message(FATAL_ERROR "Unexpected CUDA benchmark metrics:\n${log}")
endif()

file(STRINGS "${work}/cuda/results.csv" rows)
list(LENGTH rows length)
list(GET rows 0 header)
list(GET rows 1 cloud)
if(NOT length EQUAL 5 OR NOT header MATCHES "file_writing_s,simulation_s,execution_s" OR
   NOT cloud MATCHES ",random,cuda,")
    message(FATAL_ERROR "Unexpected CUDA benchmark CSV:\n${rows}")
endif()

foreach(name IN ITEMS cloud elastic merge single_remnant)
    set(serial "${work}/serial/output/${name}/trajectory.bin")
    foreach(format IN ITEMS bin csv)
        run(cuda "${COMPARE}" "${serial}" "${work}/cuda/output/${name}/trajectory.${format}" 1 2e-11)
    endforeach()
endforeach()
