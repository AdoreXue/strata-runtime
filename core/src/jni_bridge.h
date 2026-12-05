#pragma once

#include <cstdint>

#include <jni.h>

// Flat C shim over the JNIEnv function table.
//
// JNI entry points are not exported symbols: they live in the JNIEnv struct of
// function pointers. Rust (or any non-C++ caller) must not try to link
// GetStringUTFChars / NewStringUTF directly, so everything goes through here.
extern "C" {

// Returns a NUL terminated modified-UTF-8 copy; nullptr on failure.
const char* strata_jni_utf_chars(JNIEnv* env, jobject string, uint8_t* is_copy);

void strata_jni_release_utf(JNIEnv* env, jobject string, const char* chars);

// Returns a local reference to a new java.lang.String; nullptr on failure.
jobject strata_jni_new_utf(JNIEnv* env, const char* text);

// ANativeWindow_fromSurface with an explicit JNIEnv* so callers stay JNI-free.
void* strata_jni_native_window_from_surface(JNIEnv* env, jobject surface);

}  // extern "C"
