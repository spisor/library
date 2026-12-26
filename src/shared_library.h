#ifndef SPISOR_SHARED_LIBRARY_H
#define SPISOR_SHARED_LIBRARY_H

/** How this platform names the file of a shared library: the prefix, its name, the ending. */
#if defined(_WIN32)
#define SHARED_LIBRARY_PREFIX ""
#define SHARED_LIBRARY_ENDING ".dll"
#elif defined(__APPLE__)
#define SHARED_LIBRARY_PREFIX "lib"
#define SHARED_LIBRARY_ENDING ".dylib"
#else
#define SHARED_LIBRARY_PREFIX "lib"
#define SHARED_LIBRARY_ENDING ".so"
#endif

#endif
