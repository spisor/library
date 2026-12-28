# cmake -DHEADER_TRACKING=<header_tracking.cmake> -DGENERATOR=<generator> -DOUTSIDE=<folder> -P header_tracking_test.cmake
# Where MSBuild tracks no header, in the temporary folder, a program is built again once a header of it changed: one
# beside its source, and one the build wrote while the source lies in OUTSIDE.

cmake_minimum_required(VERSION 3.19)

string(RANDOM LENGTH 12 suffix)
file(TO_CMAKE_PATH "$ENV{TEMP}" temporary)
set(inside ${temporary}/spisor-header-tracking-${suffix})
set(outside ${OUTSIDE}/header-tracking-${suffix})

function(fail message)
    file(REMOVE_RECURSE ${inside} ${outside})
    message(FATAL_ERROR "${message}")
endfunction()

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT result EQUAL 0)
        fail("${ARGN} answered ${result}:\n${output}")
    endif()
endfunction()

function(expect_built_with number header build)
    file(WRITE ${header} "#define NUMBER ${number}\n")
    run(${CMAKE_COMMAND} --build ${build} --config Debug)
    execute_process(COMMAND ${build}/Debug/answers.exe RESULT_VARIABLE answered)
    if(NOT answered EQUAL number)
        fail("${header} says ${number}, the program built after it answers ${answered}")
    endif()
endfunction()

function(expect_changes_seen source header)
    set(build ${inside}/build)
    file(REMOVE_RECURSE ${build})
    file(WRITE ${source}/answers.c "#include \"number.h\"\nint main(void) {\n    return NUMBER;\n}\n")
    file(WRITE ${source}/CMakeLists.txt "cmake_minimum_required(VERSION 3.19)\nproject(answers C)\n"
        "include(\"${HEADER_TRACKING}\")\nadd_executable(answers answers.c)\n"
        "target_include_directories(answers PRIVATE \"\${CMAKE_BINARY_DIR}\")\n")
    run(${CMAKE_COMMAND} -S ${source} -B ${build} -G ${GENERATOR})
    expect_built_with(1 ${header} ${build})
    execute_process(COMMAND ${CMAKE_COMMAND} -E sleep 1)
    expect_built_with(2 ${header} ${build})
endfunction()

expect_changes_seen(${inside}/source ${inside}/source/number.h)
expect_changes_seen(${outside} ${inside}/build/number.h)
file(REMOVE_RECURSE ${inside} ${outside})
