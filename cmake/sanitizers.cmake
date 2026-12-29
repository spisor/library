# SPISOR_SANITIZE builds every target of the tree under AddressSanitizer and UndefinedBehaviorSanitizer, halting at
# the first report. GCC and Clang only: under MSVC's /fsanitize=address every binary needs the sanitizer's runtime DLL,
# and the host tests start children with an environment of their own and stage executables away from the build tree,
# so those children fail with STATUS_DLL_NOT_FOUND (0xC0000135) before any of their code runs.
#
# On macOS globals are not watched, which Linux does: Apple's sanitizer (clang 21) leaves the memory behind a library's
# globals poisoned once the library is unloaded, so the next one loaded there is reported for reading its own, and the
# report itself crashes on the globals that are gone. test/unloaded_library_test.c holds that nothing stays poisoned.

include_guard(GLOBAL)

option(SPISOR_SANITIZE "Build under AddressSanitizer and UndefinedBehaviorSanitizer (GCC and Clang)" OFF)

option(SPISOR_SANITIZE_THREADS "Build under ThreadSanitizer (GCC and Clang), which no other sanitizer goes with" OFF)

if(SPISOR_SANITIZE_THREADS)
    if(MSVC OR SPISOR_SANITIZE)
        message(FATAL_ERROR "SPISOR_SANITIZE_THREADS needs GCC or Clang, and SPISOR_SANITIZE to be off")
    endif()
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
endif()

if(SPISOR_SANITIZE)
    if(MSVC)
        message(FATAL_ERROR "SPISOR_SANITIZE needs GCC or Clang: see cmake/sanitizers.cmake for why MSVC is not used")
    endif()
    set(spisor_sanitizer_flags -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
    add_compile_options(${spisor_sanitizer_flags})
    if(APPLE)
        add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-mllvm -asan-globals=0>")
    endif()
    add_link_options(${spisor_sanitizer_flags})
    add_compile_definitions(SPISOR_SANITIZED)
endif()
