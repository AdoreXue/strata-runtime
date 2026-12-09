/* Prototypes for the hand-written shims: the public desktop GL signature plus
 * the internal entry point that the table already declares. */
#ifndef STRATA_GL_SHIM_API_H
#define STRATA_GL_SHIM_API_H

#include "gl_api.h"

/* Provided by gl_core.c. */
void strata_gl_missing(const char* name);
void strata_gl_slow(const char* name);
void strata_gl_count_call(void);
/* dlsym on the bound GLES provider; NULL when the driver has no such name. */
void* strata_gl_provider_symbol(const char* name);

#endif /* STRATA_GL_SHIM_API_H */
