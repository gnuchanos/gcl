#ifndef GCL_SEMANTIC_H
#define GCL_SEMANTIC_H

#include "gcl_parser.h"
#include "gcl_diag.h"

/* Check source-level control flow and declarations before execution.
   Returns zero if validation failed. Diagnostics use preprocessed coordinates. */
int gcl_validate_program(const GclProgram *program, GclDiagList *diags);

#endif
