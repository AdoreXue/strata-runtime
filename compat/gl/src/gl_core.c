/* Runtime for the path-A GL compat layer (ADR-0009).
 *
 * Responsibility split:
 *   generated gl_table.c  -- the 344 command slots, one fallback per slot, the
 *                            one-instruction public stubs and the index tables.
 *   this file             -- fills the slots from the real GLES provider, keeps
 *                            the slow-path and missing-symbol counters, and
 *                            exposes the introspection the host logs.
 *   gl_shims.c            -- the 14 commands whose semantics need repair.
 *
 * The table is never NULL: a slot that the provider does not export points at
 * the generated fallback, which logs once and returns a safe zero value, so a
 * desktop-only call cannot crash the process (ADR-0006 graceful degradation).
 */
#include "gl_api.h"
#include "gl_log.h"
#include "gl_table_index.h"

#include "strata/strata.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Defined below; gl_emul.c reaches the provider through this accessor. */
STRATA_GL_PUBLIC void stratum_gl_bind(void);

/* Emitted by gl_table.c, declared in gl_table_index.h. */
#include "gl_table_index.h"

/* The provider is the system GLES library, dlopen'd by name so that dlsym
 * cannot resolve back to the gl* symbols this very .so exports (RTLD_DEFAULT
 * would hand us our own stubs and recurse). */
static char g_provider_name[256] = "libGLESv3.so";
static void* g_provider = NULL;
static int g_bound = 0;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

/* Per-name bookkeeping keyed on the pointer of the static name literal, so the
 * hot path never compares strings. Open addressing, no allocation. */
#define GL_NAME_SLOTS 512
typedef struct NameSlot {
    const char* name;
    unsigned int hits;
} NameSlot;
static NameSlot g_missing[GL_NAME_SLOTS];
static NameSlot g_slow[GL_NAME_SLOTS];
static unsigned int g_missing_total = 0;
static unsigned int g_missing_distinct = 0;
static unsigned int g_slow_total = 0;
static unsigned int g_calls_total = 0;

static unsigned int slot_of(const char* name) {
    /* Pointer hashing: every name comes from a static literal in gl_table.c or
     * gl_shims.c, so identity is stable and no strcmp is needed. */
    uintptr_t v = (uintptr_t)name;
    v ^= v >> 17;
    v *= (uintptr_t)0x9E3779B1u;
    v ^= v >> 13;
    return (unsigned int)(v & (GL_NAME_SLOTS - 1));
}

static NameSlot* find_slot(NameSlot* table, const char* name, int create) {
    unsigned int i = slot_of(name);
    for (unsigned int probe = 0; probe < GL_NAME_SLOTS; ++probe) {
        NameSlot* s = &table[(i + probe) & (GL_NAME_SLOTS - 1)];
        if (s->name == name) {
            return s;
        }
        if (s->name == NULL) {
            if (!create) {
                return NULL;
            }
            s->name = name;
            return s;
        }
    }
    return NULL;
}

/* Counters are touched from every thread that draws; a relaxed increment is
 * enough for diagnostics and keeps the fast path free of atomics on the slot. */
static unsigned int bump(NameSlot* table, const char* name) {
    NameSlot* s = find_slot(table, name, 1);
    if (s == NULL) {
        return 0;
    }
    return ++s->hits;
}

/* Called by the generated fallbacks and by the desktop-only stubs. */
STRATA_GL_PUBLIC void strata_gl_missing(const char* name) {
    const unsigned int hits = bump(g_missing, name);
    ++g_missing_total;
    ++g_calls_total;
    if (hits == 1) {
        ++g_missing_distinct;
        gl_logw("path A: %s is not available on this GLES driver, returning a safe zero", name);
    } else if (hits % 1000u == 0u) {
        gl_logw("path A: %s still missing (%u calls)", name, hits);
    }
}

/* Called by every hand-written shim before it does its work. */
STRATA_GL_PUBLIC void strata_gl_slow(const char* name) {
    const unsigned int hits = bump(g_slow, name);
    ++g_slow_total;
    ++g_calls_total;
    if (hits == 1) {
        gl_logi("path A slow path first hit: %s", name);
    }
}

STRATA_GL_PUBLIC void strata_gl_count_call(void) { ++g_calls_total; }

static int dl_index_of(const char* name) {
    for (unsigned int i = 0; i < strata_gl_class_count; ++i) {
        if (strcmp(strata_gl_classes[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

STRATA_GL_PUBLIC const char* strata_gl_class_of(const char* name) {
    if (name == NULL) {
        return "?";
    }
    for (unsigned int i = 0; i < strata_gl_class_count; ++i) {
        if (strcmp(strata_gl_classes[i].name, name) == 0) {
            const char cls = strata_gl_classes[i].cls;
            switch (cls) {
            case 'd':
                return "direct";
            case 's':
                return "shim";
            case 'e':
                return "emulated";
            default:
                return "unsupported";
            }
        }
    }
    return "unknown";
}

STRATA_GL_PUBLIC void strata_gl_missing_stats(unsigned int* out_missing, unsigned int* out_distinct) {
    if (out_missing != NULL) {
        *out_missing = g_missing_total;
    }
    if (out_distinct != NULL) {
        *out_distinct = g_missing_distinct;
    }
}

STRATA_GL_PUBLIC void strata_gl_slow_path_stats(unsigned int* out_calls, unsigned int* out_total) {
    if (out_calls != NULL) {
        *out_calls = g_slow_total;
    }
    if (out_total != NULL) {
        *out_total = g_calls_total;
    }
}

STRATA_GL_PUBLIC const char* strata_gl_provider(void) { return g_provider_name; }

/* Resolve a name the GL 3.3 surface does not contain (the EXT spellings the
 * emulations in gl_emul.c fall back to). The provider is opened with
 * RTLD_LOCAL, so this is the only way to reach it, and it never resolves back
 * to our own stubs. Returns NULL when the driver does not export the name. */
STRATA_GL_PUBLIC void* strata_gl_provider_symbol(const char* name) {
    if (name == NULL) {
        return NULL;
    }
    if (!g_bound) {
        stratum_gl_bind();
    }
    if (g_provider == NULL) {
        return NULL;
    }
    dlerror();
    void* fn = dlsym(g_provider, name);
    if (fn == NULL) {
        dlerror();
    }
    return fn;
}

/* Bind every slot. Idempotent and safe to call from the constructor and from
 * stratum_gl_bind(); the frame thread only ever reads the slots afterwards. */
static void bind_locked(void) {
    if (g_provider == NULL) {
        g_provider = dlopen(g_provider_name, RTLD_NOW | RTLD_LOCAL);
        if (g_provider == NULL) {
            const char* why = dlerror();
            gl_loge("path A: cannot open GLES provider %s: %s", g_provider_name, why != NULL ? why : "?");
        }
    }

    unsigned int resolved = 0;
    unsigned int direct = 0;
    unsigned int emulated = 0;
    unsigned int unsupported = 0;
    for (unsigned int i = 0; i < strata_gl_entry_count; ++i) {
        const StrataGlEntry* e = &strata_gl_entries[i];
        void* fn = NULL;
        if (g_provider != NULL) {
            dlerror();
            fn = dlsym(g_provider, e->name);
            if (fn == NULL) {
                dlerror();
            }
        }
        if (fn == NULL) {
            /* Slot must never be NULL: point it at the reporting fallback. */
            for (unsigned int k = 0; k < strata_gl_fallback_count; ++k) {
                if (strata_gl_fallbacks[k].name == e->name) {
                    fn = strata_gl_fallbacks[k].fn;
                    break;
                }
            }
        }
        if (fn != NULL) {
            *e->slot = fn;
            ++resolved;
        }
        const int idx = dl_index_of(e->name);
        if (idx >= 0) {
            const char cls = strata_gl_classes[idx].cls;
            if (cls == 'd') {
                ++direct;
            } else if (cls == 'e') {
                ++emulated;
            } else if (cls == 'u') {
                ++unsupported;
            }
        }
    }
    g_bound = 1;
    gl_logi("path A bound: %u slots, %u direct, %u emulated, %u degraded, provider=%s abi=%s",
            resolved, direct, emulated, unsupported, g_provider_name,
            stratum_runtime_abi_string());
}

STRATA_GL_PUBLIC void stratum_gl_bind(void) {
    pthread_mutex_lock(&g_lock);
    if (!g_bound) {
        bind_locked();
    }
    pthread_mutex_unlock(&g_lock);
}

STRATA_GL_PUBLIC int stratum_gl_bound(void) {
    pthread_mutex_lock(&g_lock);
    const int bound = g_bound;
    pthread_mutex_unlock(&g_lock);
    return bound;
}

/* Rebinding is a host/debug affordance: a test may point the layer at a stub
 * provider before the first frame. Documented as single-threaded at init. */
STRATA_GL_PUBLIC void strata_gl_set_provider(const char* soname_or_path) {
    if (soname_or_path == NULL || soname_or_path[0] == '\0') {
        return;
    }
    pthread_mutex_lock(&g_lock);
    if (strncmp(soname_or_path, g_provider_name, sizeof(g_provider_name)) == 0 && g_bound) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    if (g_provider != NULL) {
        dlclose(g_provider);
        g_provider = NULL;
    }
    snprintf(g_provider_name, sizeof(g_provider_name), "%s", soname_or_path);
    g_bound = 0;
    bind_locked();
    pthread_mutex_unlock(&g_lock);
}

__attribute__((constructor)) static void stratum_gl_ctor(void) { stratum_gl_bind(); }