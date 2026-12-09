/* Logging for the GL compat layer: logcat on device, stderr when host built. */
#ifndef STRATA_GL_LOG_H
#define STRATA_GL_LOG_H

#if defined(__ANDROID__)
#include <android/log.h>
#define GL_LOGTAG "StrataGL"
#define gl_loge(...) __android_log_print(ANDROID_LOG_ERROR, GL_LOGTAG, __VA_ARGS__)
#define gl_logw(...) __android_log_print(ANDROID_LOG_WARN, GL_LOGTAG, __VA_ARGS__)
#define gl_logi(...) __android_log_print(ANDROID_LOG_INFO, GL_LOGTAG, __VA_ARGS__)
#else
#include <stdio.h>
#define gl_loge(...) do { fprintf(stderr, "E/StrataGL: " __VA_ARGS__); fputc('\n', stderr); } while (0)
#define gl_logw(...) do { fprintf(stderr, "W/StrataGL: " __VA_ARGS__); fputc('\n', stderr); } while (0)
#define gl_logi(...) do { fprintf(stderr, "I/StrataGL: " __VA_ARGS__); fputc('\n', stderr); } while (0)
#endif

#endif /* STRATA_GL_LOG_H */
