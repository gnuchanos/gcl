// Companion library for 22_extern_register.gcsf.
#ifdef _WIN32
__declspec(dllexport)
#endif
double example_double(double value) {
    return value * 2.0;
}
