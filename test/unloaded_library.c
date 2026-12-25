/** @file The library unloaded_library_test closes again: one global, which the sanitizer keeps poison behind. */

extern char unloaded_library_global[13];

char unloaded_library_global[13] = "some text";
