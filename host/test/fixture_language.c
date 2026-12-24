/** @file weivel-host's own file that states its language, stating the invented FIXTURE_LANGUAGE in C's place. */

#include <weivel/c/context.h>

#undef WEIVEL_C_CONTRACT
#define WEIVEL_C_CONTRACT "weivel." FIXTURE_LANGUAGE

#include FIXTURE_LANGUAGE_SOURCE
