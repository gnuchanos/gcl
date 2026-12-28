/*
 * GCL project export API.
 *
 * Export templates are normal, prebuilt GCL runtime installations. Each
 * template directory contains the target's gcl executable and Library/.
 * Projects keep named platform presets in export_presets.cfg.
 */
#ifndef GCL_BUILD_H
#define GCL_BUILD_H

#ifdef __cplusplus
extern "C" {
#endif

#define GCL_EXPORT_PRESET_NAME_MAX 128
#define GCL_EXPORT_VALUE_MAX 512

typedef struct {
    char name[GCL_EXPORT_PRESET_NAME_MAX];
    char platform[64];
    char architecture[64];
    char template_name[128];
    char output[GCL_EXPORT_VALUE_MAX];
} GclExportPreset;

typedef struct {
    const char *project_dir;
    const char *preset_name;
    const char *templates_dir;
    const char *output_dir; /* Optional override. */
} GclExportRequest;

/* Loads presets from <project_dir>/export_presets.cfg. Returns the total
   preset count, or -1 when the file or a preset is invalid. */
int gcl_export_presets_load(const char *project_dir, GclExportPreset *presets,
                            int capacity, char *error, unsigned long error_size);

/* Validate a staged template before selecting or exporting it. */
int gcl_export_template_validate(const char *template_dir, const char *platform,
                                 const char *architecture, char *error,
                                 unsigned long error_size);

/* Exports the project with the selected preset. The output contains the target
   executable and <project_name>.gcBundle. Returns 0 on success, -1 on error. */
int gcl_export_project(const GclExportRequest *request,
                       char *error, unsigned long error_size);

#ifdef __cplusplus
}
#endif

#endif
