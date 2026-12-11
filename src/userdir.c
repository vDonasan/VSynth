#include "userdir.h"
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <direct.h>
#define mkdir_one(p) _mkdir(p)
#define SEP "\\"
#else
#include <sys/stat.h>
#define mkdir_one(p) mkdir(p, 0755)
#define SEP "/"
#endif

int user_data_dir(char *buf, size_t cap)
{
    const char *test = getenv("VSYNTH_DADOS"); /* testes: outra pasta */
    if (test && test[0]) {
        snprintf(buf, cap, "%s", test);
        mkdir_one(buf);
        return 0;
    }
#if defined(_WIN32)
    const char *a = getenv("APPDATA");
    if (!a) return -1;
    snprintf(buf, cap, "%s\\VirtualSynth", a);
#elif defined(__APPLE__)
    const char *h = getenv("HOME");
    if (!h) return -1;
    snprintf(buf, cap, "%s/Library/Application Support/Virtual Synth", h);
#else
    const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
    if (x && x[0]) snprintf(buf, cap, "%s/VirtualSynth", x);
    else {
        if (!h) return -1;
        char tmp[1024];
        snprintf(tmp, sizeof tmp, "%s/.local", h);
        mkdir_one(tmp);
        snprintf(tmp, sizeof tmp, "%s/.local/share", h);
        mkdir_one(tmp);
        snprintf(buf, cap, "%s/.local/share/VirtualSynth", h);
    }
#endif
    mkdir_one(buf);
    return 0;
}

int user_ir_path(char *buf, size_t cap)
{
    char d[900];
    if (user_data_dir(d, sizeof d) < 0) return -1;
    snprintf(buf, cap, "%s" SEP "sua-ir.wav", d);
    return 0;
}
