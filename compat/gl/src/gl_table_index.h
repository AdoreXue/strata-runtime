/* The generated index tables in gl_table.c, shared by gl_core.c (which fills the
 * slots) and gl_smoke.c (which reports the split). */
#ifndef STRATA_GL_TABLE_INDEX_H
#define STRATA_GL_TABLE_INDEX_H

typedef struct StrataGlEntry {
    const char* name;
    void** slot;
} StrataGlEntry;
typedef struct StrataGlFallback {
    const char* name;
    void* fn;
} StrataGlFallback;
typedef struct StrataGlClass {
    const char* name;
    char cls;
} StrataGlClass;

extern const StrataGlEntry strata_gl_entries[];
extern const unsigned int strata_gl_entry_count;
extern const StrataGlFallback strata_gl_fallbacks[];
extern const unsigned int strata_gl_fallback_count;
extern const StrataGlClass strata_gl_classes[];
extern const unsigned int strata_gl_class_count;

#endif /* STRATA_GL_TABLE_INDEX_H */
