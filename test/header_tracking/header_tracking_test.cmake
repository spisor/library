# cmake -DHEADER_TRACKING=<header_tracking.cmake> -DGENERATOR=<generator> -P header_tracking_test.cmake
# In the temporary folder, where MSBuild tracks no header, a program is built again once a header of it changed.

cmake_minimum_required(VERSION 3.19)

string(RANDOM LENGTH 12 suffix)
file(TO_CMAKE_PATH "$ENV{TEMP}" temporary)
set(project ${temporary}/spisor-header-tracking-${suffix})

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT result EQUAL 0)
        file(REMOVE_RECURSE ${project})
        message(FATAL_ERROR "${ARGN} answered ${result}:\n${output}")
    endif()
endfunction()

function(expect_built_with number)
    file(WRITE ${project}/number.h "#define NUMBER ${number}\n")
    run(${CMAKE_COMMAND} --build ${project}/build --config Debug)
    execute_process(COMMAND ${project}/build/Debug/answers.exe RESULT_VARIABLE answered)
    if(NOT answered EQUAL number)
        file(REMOVE_RECURSE ${project})
        message(FATAL_ERROR "the header says ${number}, the program built after it answers ${answered}")
    endif()
endfunction()

file(WRITE ${project}/answers.c "#include \"number.h\"\nint main(void) {\n    return NUMBER;\n}\n")
file(WRITE ${project}/CMakeLists.txt "cmake_minimum_required(VERSION 3.19)\nproject(answers C)\n"
    "include(\"${HEADER_TRACKING}\")\nadd_executable(answers answers.c)\n")
run(${CMAKE_COMMAND} -S ${project} -B ${project}/build -G ${GENERATOR})
expect_built_with(1)
execute_process(COMMAND ${CMAKE_COMMAND} -E sleep 1)
expect_built_with(2)
file(REMOVE_RECURSE ${project})
