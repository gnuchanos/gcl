#include "gcl_module.h"
#include <stdlib.h>

static double crash_now(int argc, const char **argv) {
    (void)argc;
    (void)argv;
    *(volatile int *)0 = 7;
    return 0.0;
}

static double check_vector_args(int argc, const char **argv) {
    unsigned int expected_color = 68u | (181u << 8) | (232u << 16) | (255u << 24);
    if (!argv || argc != 7) return 1.0;
    return (strtod(argv[0], NULL) == 1.0 &&
            strtod(argv[1], NULL) == 2.0 &&
            strtod(argv[2], NULL) == 3.0 &&
            strtod(argv[3], NULL) > 0.69 &&
            strtod(argv[3], NULL) < 0.71 &&
            strtod(argv[4], NULL) == strtod(argv[3], NULL) &&
            strtod(argv[5], NULL) == strtod(argv[3], NULL) &&
            strtod(argv[6], NULL) == (double)expected_color) ? 0.0 : 1.0;
}

static double color_value(int argc, const char **argv) {
    if (!argv || argc != 4) return 0.0;
    unsigned int r = (unsigned int)strtoul(argv[0], NULL, 10);
    unsigned int g = (unsigned int)strtoul(argv[1], NULL, 10);
    unsigned int b = (unsigned int)strtoul(argv[2], NULL, 10);
    unsigned int a = (unsigned int)strtoul(argv[3], NULL, 10);
    return (double)(r | (g << 8) | (b << 16) | (a << 24));
}

static const GclNativeEntry entries[] = {
    { "Crash", crash_now },
    { "CheckVector", check_vector_args },
    { "Color", color_value }
};

const GclNativeEntry *gcl_nativecrash_get_functions(int *count) {
    if (count) *count = (int)(sizeof(entries) / sizeof(entries[0]));
    return entries;
}
