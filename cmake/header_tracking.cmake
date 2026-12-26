# MSBuild leaves every file below the user's application data or temporary folder out of what a source was compiled
# from, so a build there keeps an object whose header changed, and links it with others that see the new header. With its
# tracking off it compiles each source in every build: slow, and right. Include this
# file before any target is made.

include_guard(GLOBAL)

function(spisor_is_untracked_by_msbuild path out)
    set(${out} FALSE PARENT_SCOPE)
    file(TO_CMAKE_PATH "${path}" path)
    string(TOLOWER "${path}/" path)
    foreach(variable LOCALAPPDATA APPDATA ProgramData TEMP TMP)
        file(TO_CMAKE_PATH "$ENV{${variable}}" folder)
        string(TOLOWER "${folder}/" folder)
        string(FIND "${path}" "${folder}" position)
        if(NOT folder STREQUAL "/" AND position EQUAL 0)
            set(${out} TRUE PARENT_SCOPE)
        endif()
    endforeach()
endfunction()

if(CMAKE_GENERATOR MATCHES "^Visual Studio")
    spisor_is_untracked_by_msbuild("${CMAKE_SOURCE_DIR}" spisor_is_untracked)
    if(spisor_is_untracked)
        list(APPEND CMAKE_VS_GLOBALS "TrackFileAccess=false")
        message(WARNING "MSBuild tracks no header below ${CMAKE_SOURCE_DIR}, so every build compiles every source. "
            "Build with -G Ninja, or from a folder outside the application data, to compile only what changed.")
    endif()
endif()
