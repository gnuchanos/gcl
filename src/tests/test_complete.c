#include "gcl_complete.h"
#include <stdio.h>
#include <string.h>

static int has_label(const GclCompletionResult *r, const char *label) {
    for (int i = 0; i < r->count; i++)
        if (strcmp(r->items[i].label, label) == 0) return 1;
    return 0;
}

int main(void) {
    GclCompletionResult result;
    const char *source = "int counter;\ncount";
    GclContextKind kind = gcl_complete_query("test.gcsf", source, strlen(source),
                                            strlen(source), NULL, &result);
    int ok = kind == CTX_IDENT && has_label(&result, "counter");
    gcl_complete_result_free(&result);
    if (!ok) { fputs("Local variable completion failed\n", stderr); return 1; }
    source = "// comment";
    kind = gcl_complete_query("test.gcsf", source, strlen(source),
                              strlen(source), NULL, &result);
    ok = kind == CTX_NONE && result.suppressed;
    gcl_complete_result_free(&result);
    if (!ok) { fputs("Comment completion must be suppressed\n", stderr); return 1; }
    return 0;
}
