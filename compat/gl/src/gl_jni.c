/* JNI surface for the GL layer: the app's "PATH A SELFTEST" button calls this.
 * One string out, no object traffic, no callbacks into Java from the frame path
 * (ADR-0011). */
#include <jni.h>
#include <stdio.h>

#include "gl_api.h"

#ifdef __cplusplus
extern "C" {
#endif

int32_t stratum_gl_selftest(char* out_text, int32_t out_size);
void stratum_gl_summary(char* out_text, int32_t out_size);

JNIEXPORT jstring JNICALL Java_top_next_strata_GlBridge_nativeSelftest(JNIEnv* env, jclass cls) {
    (void)cls;
    char text[1024];
    text[0] = '\0';
    const int32_t rc = stratum_gl_selftest(text, (int32_t)sizeof(text));
    char line[1100];
    if (rc == 0) {
        snprintf(line, sizeof(line), "ok rc=0: %s", text);
    } else {
        snprintf(line, sizeof(line), "failed rc=%d: %s", rc, text);
    }
    return (*env)->NewStringUTF(env, line);
}

JNIEXPORT jstring JNICALL Java_top_next_strata_GlBridge_nativeSummary(JNIEnv* env, jclass cls) {
    (void)cls;
    char text[1024];
    text[0] = '\0';
    stratum_gl_summary(text, (int32_t)sizeof(text));
    return (*env)->NewStringUTF(env, text);
}

#ifdef __cplusplus
}
#endif
