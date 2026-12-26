# MSBuild leaves every file below the user's application data or temporary folder out of what a source was compiled
# from, so a build there keeps an object whose header changed, and links it with others that see the new header. With its
# tracking off it compiles each source in every build: slow, and right. A header the build writes lies in the build
# folder, so that counts as much as the source. Include this file before any target is made.

include_guard(GLOBAL)

function(spisor_folder_prefix folder out)
    file(TO_CMAKE_PATH "${folder}" folder)
    string(REGEX REPLACE "/+$" "" folder "${folder}")
    string(TOLOWER "${folder}/" folder)
    set(${out} "${folder}" PARENT_SCOPE)
endfunction()

function(spisor_lies_below path folder out)
    spisor_folder_prefix("${path}" path)
    spisor_folder_prefix("${folder}" folder)
    string(FIND "${path}" "${folder}" position)
    set(${out} FALSE PARENT_SCOPE)
    if(position EQUAL 0)
        set(${out} TRUE PARENT_SCOPE)
    endif()
endfunction()

# A variable may name its folder in the short form, such as RUNNER~1, so the resolved paths are compared too.
function(spisor_is_untracked_by_msbuild path out)
    set(${out} FALSE PARENT_SCOPE)
    file(REAL_PATH "${path}" real_path)
    foreach(variable LOCALAPPDATA APPDATA ProgramData TEMP TMP)
        if("$ENV{${variable}}" STREQUAL "")
            continue()
        endif()
        file(TO_CMAKE_PATH "$ENV{${variable}}" folder)
        file(REAL_PATH "${folder}" real_folder)
        spisor_lies_below("${path}" "${folder}" as_written)
        spisor_lies_below("${real_path}" "${real_folder}" as_resolved)
        if(as_written OR as_resolved)
            set(${out} TRUE PARENT_SCOPE)
        endif()
    endforeach()
endfunction()

if(CMAKE_GENERATOR MATCHES "^Visual Studio")
    foreach(folder IN ITEMS "${CMAKE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}")
        spisor_is_untracked_by_msbuild("${folder}" is_untracked)
        if(is_untracked)
            list(APPEND CMAKE_VS_GLOBALS "TrackFileAccess=false")
            message(WARNING "MSBuild tracks no header below ${folder}, so every build compiles every source. Build "
                "with -G Ninja, or from folders outside the application data, to compile only what changed.")
            break()
        endif()
    endforeach()
endif()
