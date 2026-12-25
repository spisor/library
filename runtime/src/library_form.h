#ifndef RUNTIME_LIBRARY_FORM_H
#define RUNTIME_LIBRARY_FORM_H

/**
 * How a library offers itself to the programs that load it, a number that rises when the two sides have to change
 * together: 1 is a library carrying the text of its contracts. A `library.json`, and the `host.json` of a language host
 * and of an interface, state it as `libraryForm`, and a catalog lists it at each version.
 */
#define RUNTIME_LIBRARY_FORM 1
#define RUNTIME_LIBRARY_FORM_MEMBER "libraryForm"

#endif
