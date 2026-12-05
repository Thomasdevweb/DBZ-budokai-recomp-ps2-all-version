/* FR : Android : variables d'environnement passees en arguments (DEC-118). */
/* Android (DEC-118): the activities pass their variables as leading
 * "--env=NAME=VALUE" arguments as well as with Os.setenv. Under an ARM
 * translator (Android emulator on x86-64, ndk_translation) the arm64 code has
 * its own C library and never sees the variables Java set; arguments reach it
 * on every device. ps2_android_take_env sets each one and removes them from
 * argv; returns the new argc. Header only, used by the launcher and the
 * runner. */
#ifndef PS2_ANDROID_ARGS_H
#define PS2_ANDROID_ARGS_H
#if defined(__ANDROID__)
#include <stdlib.h>
#include <string.h>

static inline int ps2_android_take_env(int argc, char** argv) {
    int out = 1;
    for (int i = 1; i < argc; ++i) {
        char* a = argv[i];
        char* eq = strncmp(a, "--env=", 6) == 0 ? strchr(a + 6, '=') : NULL;
        if (eq && eq > a + 6) {
            *eq = 0;
            setenv(a + 6, eq + 1, 1);
            *eq = '=';
            continue;
        }
        argv[out++] = a;
    }
    argv[out] = NULL;
    return out;
}
#endif
#endif
