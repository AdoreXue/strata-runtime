#include "jni_bridge.h"

#include <android/native_window_jni.h>

#include "internal.h"

extern "C" {

const char* strata_jni_utf_chars(JNIEnv* env, jobject string, uint8_t* is_copy) {
    if (env == nullptr || string == nullptr) {
        return nullptr;
    }
    /* Counted so the frame loop can prove it never crosses into Java (A5). */
    ::stratum::note_jni_call();
    jboolean copy = JNI_FALSE;
    const char* chars = env->GetStringUTFChars(static_cast<jstring>(string), &copy);
    if (chars == nullptr) {
        SLOGW("GetStringUTFChars returned null (out of memory)");
        return nullptr;
    }
    if (is_copy != nullptr) {
        *is_copy = copy == JNI_TRUE ? 1u : 0u;
    }
    return chars;
}

void strata_jni_release_utf(JNIEnv* env, jobject string, const char* chars) {
    if (env == nullptr || string == nullptr || chars == nullptr) {
        return;
    }
    ::stratum::note_jni_call();
    env->ReleaseStringUTFChars(static_cast<jstring>(string), chars);
}

jobject strata_jni_new_utf(JNIEnv* env, const char* text) {
    if (env == nullptr || text == nullptr) {
        return nullptr;
    }
    ::stratum::note_jni_call();
    jobject result = env->NewStringUTF(text);
    if (result == nullptr) {
        SLOGW("NewStringUTF returned null");
    }
    return result;
}

void* strata_jni_native_window_from_surface(JNIEnv* env, jobject surface) {
    if (env == nullptr || surface == nullptr) {
        return nullptr;
    }
    ::stratum::note_jni_call();
    return ANativeWindow_fromSurface(env, surface);
}

}  // extern "C"
