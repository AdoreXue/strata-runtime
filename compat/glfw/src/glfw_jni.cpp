
/* JNI entry for the GLFW compatibility layer (ADR-0016).
 *
 * The layer must be provable on a phone, so it carries its own native method and
 * its own Java class: loading libglfw.so and asking it to run one whole GLFW
 * cycle is the end-to-end check that the shipped .so, its DT_NEEDED on
 * libstrata.so, and the presenter wiring all work on the device's own linker.
 *
 * Kept out of libstrata.so on purpose: a host that never uses GLFW must not pay
 * for it, and the layer must be able to fail to load without breaking the core.
 */
#include <jni.h>

#include <cstdio>

#include <strata/glfw_bridge.h>

extern "C" {

JNIEXPORT jstring JNICALL
Java_com_strata_core_GlfwBridge_nativeSelftest(JNIEnv* env, jclass cls) {
    (void)cls;
    if (env == nullptr) {
        return nullptr;
    }
    char report[512];
    /* 0 means the whole cycle worked; the text says what ran either way. */
    const int32_t rc = stratum_glfw_selftest(report, static_cast<int32_t>(sizeof(report)));
    const char* prefix = rc == 0 ? "ok" : "failed";
    char line[600];
    std::snprintf(line, sizeof(line), "%s rc=%d: %s", prefix, static_cast<int>(rc), report);
    return env->NewStringUTF(line);
}

JNIEXPORT jint JNICALL
Java_com_strata_core_GlfwBridge_nativeAbi(JNIEnv* env, jclass cls) {
    (void)env;
    (void)cls;
    return 1;
}

}  // extern "C"
