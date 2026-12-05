/* Stand-in for libEGL.so so the bad plugin can be loaded on a Linux host. */
extern "C" int eglSwapBuffers(void* display, void* surface) {
    (void)display;
    (void)surface;
    return 1;
}
