#include "gcl_lexer.h"
#include "gcl_parser.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int parse_case(const char *source, int expected) {
    char *error = NULL;
    GclTokenList *tokens = gcl_lex(source, strlen(source), &error);
    GclProgram *program = tokens ? gcl_parse(tokens, &error) : NULL;
    int ok = (program != NULL) == expected;
    if (!ok) fprintf(stderr, "Unexpected parse result for %s: %s\n",
                     source, error ? error : "no diagnostic");
    gcl_program_free(program);
    gcl_token_free(tokens);
    free(error);
    return ok;
}

/* The input ends at len even when the following bytes could extend a number. */
static int test_slices(void) {
    const char decimal[] = {'1', '2', '3', '4'};
    const char hex[] = {'0', 'x', '1', 'f'};
    const char exponent[] = {'2', 'e', '3'};
    const char *inputs[] = {decimal, hex, exponent};
    const size_t lengths[] = {2, 3, 1};
    const double values[] = {12, 1, 2};
    for (int i = 0; i < 3; i++) {
        GclTokenList *t = gcl_lex(inputs[i], lengths[i], NULL);
        int ok = t && t->count == 2 && t->tokens[0].type == TOK_NUMBER &&
                 t->tokens[0].len == lengths[i] && t->tokens[0].num == values[i] &&
                 t->tokens[1].type == TOK_EOF;
        gcl_token_free(t);
        if (!ok) return 0;
    }
    return 1;
}

static int test_depth_limit(void) {
    char source[4096];
    size_t n = 0;
    n += (size_t)sprintf(source + n, "int main() { return ");
    for (int i = 0; i < 600; i++) source[n++] = '(';
    source[n++] = '1';
    for (int i = 0; i < 600; i++) source[n++] = ')';
    strcpy(source + n, "; }");
    return parse_case(source, 0);
}

int main(void) {
    return !(test_slices() && test_depth_limit() &&
             parse_case("int main() { return 2 + 3 * 4; }", 1) &&
             parse_case("int main() { if (1) { return 4; } return 0; }", 1) &&
             parse_case("int main() { int x = 1; return x.; }", 0) &&
             parse_case("int main() { return ;", 0));
}
