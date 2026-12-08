# Stages weivel/c's host program as c-host through stage-bundle's language-host mode, which names no language: the
# weivel-host binary with the shared libraries it links beside it, so a C plugin linking weivel/c's shared layer shares
# the program's copy, and empty host data, since nothing but the program runs a C plugin.
#
# cmake -DSTAGE_BUNDLE=<stage-bundle> -DDIRECTORY=<bundle> -DVERSION=<version> -DPROGRAM=<weivel-host>
#       -DLIBRARIES=<the program's shared libraries, ;-separated> -DCORE=<weivel_core> -DSTANDARD=<weivel_standard>
#       -DSCRATCH=<inputs folder> -P c_host_bundle.cmake
cmake_minimum_required(VERSION 3.19)

foreach(input STAGE_BUNDLE DIRECTORY VERSION PROGRAM LIBRARIES CORE STANDARD SCRATCH)
    if(NOT DEFINED ${input} OR "${${input}}" STREQUAL "")
        message(FATAL_ERROR "c-host: -D${input} is missing")
    endif()
endforeach()

function(copy_input path)
    if(NOT EXISTS "${path}" OR IS_DIRECTORY "${path}")
        message(FATAL_ERROR "c-host: ${path} is no file")
    endif()
    file(COPY "${path}" DESTINATION "${SCRATCH}")
endfunction()

file(REMOVE_RECURSE "${SCRATCH}")
file(MAKE_DIRECTORY "${SCRATCH}")
copy_input("${PROGRAM}")
set(library_names "")
foreach(library IN LISTS LIBRARIES)
    copy_input("${library}")
    get_filename_component(name "${library}" NAME)
    list(APPEND library_names "${name}")
endforeach()
get_filename_component(entry "${PROGRAM}" NAME)
set(host_data "${SCRATCH}.host-data.json")
file(WRITE "${host_data}" "{}\n")
execute_process(COMMAND "${STAGE_BUNDLE}" language-host "${DIRECTORY}" "${VERSION}" c native "${entry}" "${host_data}"
    "${CORE}" "${STANDARD}" ${library_names}
    WORKING_DIRECTORY "${SCRATCH}" RESULT_VARIABLE staged)
if(NOT staged EQUAL 0)
    message(FATAL_ERROR "c-host: stage-bundle language-host answered ${staged}")
endif()
