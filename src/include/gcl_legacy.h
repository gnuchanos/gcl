#ifndef GCL_LEGACY_H
#define GCL_LEGACY_H

#include <stddef.h>

/* Analyze C source without producing or running an executable.
   Returns 0 only when the GCC analyzer and Clang-Tidy checks both pass. */
int gcl_legacy_check_source(const char *source_name,
                            const char *source_dir,
                            const char *source,
                            size_t source_len,
                            unsigned source_line);
int gcl_legacy_crun_source(const char *source_name,
                           const char *source_dir,
                           const char *source,
                           size_t source_len,
                           unsigned source_line,
                           int argc, char **argv);
int gcl_legacy_build_source(const char *source_name,
                            const char *source_dir,
                            const char *source,
                            size_t source_len,
                            unsigned source_line,
                            const char *output_path);

#endif
