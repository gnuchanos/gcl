#include "gcl_semantic.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    GclDiagList *diags;
    int errors;
} Validation;

typedef struct {
    const char *name;
    const GclStmt *stmt;
    int position;
} NameEntry;

static GclSpan stmt_span(const GclStmt *s) {
    GclSpan span = {0, 0, 0};
    if (s) {
        span.line = s->line;
        span.col = s->col;
        span.len = s->len;
    }
    return span;
}

static int compare_names(const void *left, const void *right) {
    const NameEntry *a = (const NameEntry *)left;
    const NameEntry *b = (const NameEntry *)right;
    int cmp = strcmp(a->name, b->name);
    if (cmp) return cmp;
    return (a->position > b->position) - (a->position < b->position);
}

static void check_params(Validation *v, const GclStmt *s) {
    const GclFuncDecl *fn = &s->u.func_decl;
    if (fn->param_count < 2 || !fn->params) return;
    NameEntry *entries = calloc((size_t)fn->param_count, sizeof(*entries));
    if (!entries) {
        v->errors++;
        gcl_diag_add(v->diags, GCL_E_SEM_RUNTIME, GCL_SEV_ERROR, stmt_span(s),
                     "cannot allocate memory to validate function parameters");
        return;
    }
    int count = 0;
    for (int i = 0; i < fn->param_count; ++i) {
        if (!fn->params[i].name) continue;
        entries[count++] = (NameEntry){fn->params[i].name, s, i};
    }
    qsort(entries, (size_t)count, sizeof(*entries), compare_names);
    int first = 0;
    for (int i = 1; i < count; ++i) {
        if (strcmp(entries[first].name, entries[i].name) != 0) {
            first = i;
            continue;
        }
        v->errors++;
        gcl_diag_add(v->diags, GCL_E_SEM_DUPLICATE_PARAM, GCL_SEV_ERROR,
                     stmt_span(s), "function '%s' has duplicate parameter '%s' at positions %d and %d",
                     fn->name ? fn->name : "<unnamed>", entries[i].name,
                     entries[first].position + 1, entries[i].position + 1);
    }
    free(entries);
}

/* Track only declarations in the current explicit block. Function calls use
   the runner's dynamic environment, so outer function/global bindings cannot
   always be resolved safely from the AST alone. */
typedef struct LocalBinding {
    const char *name;
    const GclStmt *decl;
    struct LocalBinding *next;
} LocalBinding;

static GclSpan expr_span(const GclExpr *e) {
    GclSpan span = {0, 0, 0};
    if (e) {
        span.line = e->line;
        span.col = e->col;
        span.len = e->len;
    }
    return span;
}

static void check_writes(Validation *v, const GclExpr *e, const LocalBinding *locals) {
    if (!e) return;
    if (e->kind == AST_EXPR_ASSIGN || e->kind == AST_EXPR_PREINC ||
        e->kind == AST_EXPR_POSTINC) {
        const GclExpr *root = e->left;
        while (root && (root->kind == AST_EXPR_MEMBER || root->kind == AST_EXPR_ARRAY))
            root = root->left;
        if (root && root->kind == AST_EXPR_VAR && root->name) {
            const LocalBinding *b = locals;
            while (b && strcmp(b->name, root->name) != 0) b = b->next;
            if (b && b->decl && b->decl->u.var_decl.is_const) {
                v->errors++;
                GclDiag *d = gcl_diag_add(v->diags, GCL_E_SEM_ASSIGN_CONST, GCL_SEV_ERROR,
                                          expr_span(root), "cannot assign to const '%s'", root->name);
                gcl_diag_relate(d, stmt_span(b->decl), "const declared here");
            }
        }
    }
    /* In an initializer list, a named field is a designator, not a write. */
    check_writes(v, e->left, locals);
    check_writes(v, e->right, locals);
    for (int i = 0; i < e->arg_count; ++i) {
        const GclExpr *arg = e->args[i];
        if (e->kind == AST_EXPR_INIT_LIST && arg && arg->kind == AST_EXPR_ASSIGN) {
            check_writes(v, arg->right, locals);
        } else {
            check_writes(v, arg, locals);
        }
    }
}

/* A declaration used as an unbraced branch can remain in the environment.
   After such a branch its binding depends on the path taken. */
static int may_bind_outside_block(const GclStmt *s) {
    if (!s) return 0;
    switch (s->kind) {
        case STMT_VAR_DECL: return 1;
        case STMT_IF:
            return may_bind_outside_block(s->u.if_.then) ||
                   may_bind_outside_block(s->u.if_.else_);
        case STMT_SWITCH:
            for (int i = 0; i < s->u.switch_.case_count; ++i)
                if (may_bind_outside_block(s->u.switch_.cases[i])) return 1;
            return may_bind_outside_block(s->u.switch_.default_case);
        case STMT_TRY:
            return may_bind_outside_block(s->u.try_.body) ||
                   may_bind_outside_block(s->u.try_.catch_body) ||
                   may_bind_outside_block(s->u.try_.finally_body);
        default: return 0;
    }
}

static void check_sequence(Validation *v, GclStmt *const *stmts, int count) {
    LocalBinding *locals = NULL;
    for (int i = 0; i < count; ++i) {
        const GclStmt *s = stmts[i];
        if (!s) continue;
        switch (s->kind) {
            case STMT_VAR_DECL: {
                const GclVarDecl *decl = &s->u.var_decl;
                if (decl->name) {
                    LocalBinding *b = malloc(sizeof(*b));
                    if (!b) {
                        v->errors++;
                        gcl_diag_add(v->diags, GCL_E_SEM_RUNTIME, GCL_SEV_ERROR, stmt_span(s),
                                     "cannot allocate memory to validate local bindings");
                        goto done;
                    }
                    /* Global and untyped declarations can reuse an existing
                       binding. Hide any earlier binding from this analysis. */
                    b->name = decl->name;
                    b->decl = (!decl->is_global && decl->type_name) ? s : NULL;
                    b->next = locals;
                    locals = b;
                }
                check_writes(v, decl->init, locals);
                break;
            }
            case STMT_EXPR: check_writes(v, s->u.expr, locals); break;
            case STMT_RETURN: check_writes(v, s->u.ret.expr, locals); break;
            case STMT_IF: check_writes(v, s->u.if_.cond, locals); break;
            case STMT_WHILE: check_writes(v, s->u.while_.cond, locals); break;
            case STMT_FOR:
                check_writes(v, s->u.for_.var, locals);
                check_writes(v, s->u.for_.cond, locals);
                check_writes(v, s->u.for_.inc, locals);
                break;
            case STMT_SWITCH: check_writes(v, s->u.switch_.cond, locals); break;
            case STMT_THROW: check_writes(v, s->u.throw_.expr, locals); break;
            default: break;
        }
        if (may_bind_outside_block(s) && s->kind != STMT_VAR_DECL) {
            /* The path may have introduced a shadowing declaration. */
            for (LocalBinding *b = locals; b; b = b->next) b->decl = NULL;
        }
    }
done:
    while (locals) {
        LocalBinding *next = locals->next;
        free(locals);
        locals = next;
    }
}

static void visit_stmt(Validation *v, const GclStmt *s, int loops, int breakables) {
    if (!s) return;
    switch (s->kind) {
        case STMT_BREAK:
            if (!breakables) {
                v->errors++;
                gcl_diag_add(v->diags, GCL_E_SEM_LOOP_CONTROL, GCL_SEV_ERROR,
                             stmt_span(s), "'break' outside a loop or switch");
            }
            break;
        case STMT_CONTINUE:
            if (!loops) {
                v->errors++;
                gcl_diag_add(v->diags, GCL_E_SEM_LOOP_CONTROL, GCL_SEV_ERROR,
                             stmt_span(s), "'continue' outside a loop");
            }
            break;
        case STMT_VAR_DECL: {
            const GclVarDecl *decl = &s->u.var_decl;
            if (decl->array_size > 0 && decl->init &&
                decl->init->kind == AST_EXPR_INIT_LIST &&
                decl->init->arg_count > decl->array_size) {
                v->errors++;
                gcl_diag_add(v->diags, GCL_E_SEM_INITIALIZER_SIZE, GCL_SEV_ERROR,
                             stmt_span(s), "array '%s' has capacity %d but initializer contains %d elements",
                             decl->name ? decl->name : "?", decl->array_size, decl->init->arg_count);
            }
            break;
        }
        case STMT_BLOCK:
            check_sequence(v, s->u.block.stmts, s->u.block.count);
            for (int i = 0; i < s->u.block.count; ++i)
                visit_stmt(v, s->u.block.stmts[i], loops, breakables);
            break;
        case STMT_IF:
            visit_stmt(v, s->u.if_.then, loops, breakables);
            visit_stmt(v, s->u.if_.else_, loops, breakables);
            break;
        case STMT_WHILE:
            visit_stmt(v, s->u.while_.body, loops + 1, breakables + 1);
            break;
        case STMT_FOR:
            visit_stmt(v, s->u.for_.body, loops + 1, breakables + 1);
            break;
        case STMT_SWITCH:
            for (int i = 0; i < s->u.switch_.case_count; ++i)
                visit_stmt(v, s->u.switch_.cases[i], loops, breakables + 1);
            visit_stmt(v, s->u.switch_.default_case, loops, breakables + 1);
            break;
        case STMT_FUNC_DECL:
            check_params(v, s);
            /* A function cannot break or continue a loop in its caller. */
            visit_stmt(v, s->u.func_decl.body, 0, 0);
            break;
        case STMT_TRY:
            visit_stmt(v, s->u.try_.body, loops, breakables);
            visit_stmt(v, s->u.try_.catch_body, loops, breakables);
            visit_stmt(v, s->u.try_.finally_body, loops, breakables);
            break;
        case STMT_DEFER:
            visit_stmt(v, s->u.defer_.stmt, loops, breakables);
            break;
        default:
            break;
    }
}

/* A sorted table of file-level functions supports forward calls. A nested
   declaration can replace a function in the runner's dynamic function list,
   so names declared there are excluded from static arity checking. */
static NameEntry *find_target(NameEntry *entries, int count, const char *name) {
    int lo = 0, hi = count;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        int cmp = strcmp(entries[mid].name, name);
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo < count && strcmp(entries[lo].name, name) == 0 ? &entries[lo] : NULL;
}

static int builtin_call(const char *name) {
    return !strcmp(name, "printf") || !strcmp(name, "scanf") ||
           !strcmp(name, "strlen") || !strcmp(name, "sizeof");
}

static void check_calls_expr(Validation *v, const GclExpr *e, NameEntry *entries, int count) {
    if (!e) return;
    if (e->kind == AST_EXPR_CALL && e->left && e->left->kind == AST_EXPR_VAR &&
        e->left->name && !builtin_call(e->left->name)) {
        NameEntry *target = find_target(entries, count, e->left->name);
        if (target && target->stmt) {
            int expected = target->stmt->u.func_decl.param_count;
            if (e->arg_count != expected) {
                v->errors++;
                GclDiag *d = gcl_diag_add(v->diags, GCL_E_SEM_BAD_ARGC, GCL_SEV_ERROR,
                                          expr_span(e), "function '%s' expects %d arguments but received %d",
                                          e->left->name, expected, e->arg_count);
                gcl_diag_relate(d, stmt_span(target->stmt), "function defined here");
            }
        }
    }
    check_calls_expr(v, e->left, entries, count);
    check_calls_expr(v, e->right, entries, count);
    for (int i = 0; i < e->arg_count; ++i)
        check_calls_expr(v, e->args[i], entries, count);
}

/* First mark names that can be rebound, then inspect expressions. Module
   members and extern calls remain the responsibility of their runtime ABI. */
static void check_calls_stmt(Validation *v, const GclStmt *s, NameEntry *entries,
                             int count, int mark, int top_level) {
    if (!s) return;
    switch (s->kind) {
        case STMT_FUNC_DECL:
            if (mark && !top_level && s->u.func_decl.name) {
                NameEntry *target = find_target(entries, count, s->u.func_decl.name);
                if (target) target->stmt = NULL;
            }
            check_calls_stmt(v, s->u.func_decl.body, entries, count, mark, 0);
            break;
        case STMT_BLOCK:
            for (int i = 0; i < s->u.block.count; ++i)
                check_calls_stmt(v, s->u.block.stmts[i], entries, count, mark, 0);
            break;
        case STMT_EXPR:
            if (!mark) check_calls_expr(v, s->u.expr, entries, count);
            break;
        case STMT_VAR_DECL:
            if (!mark) check_calls_expr(v, s->u.var_decl.init, entries, count);
            break;
        case STMT_RETURN:
            if (!mark) check_calls_expr(v, s->u.ret.expr, entries, count);
            break;
        case STMT_THROW:
            if (!mark) check_calls_expr(v, s->u.throw_.expr, entries, count);
            break;
        case STMT_IF:
            if (!mark) check_calls_expr(v, s->u.if_.cond, entries, count);
            check_calls_stmt(v, s->u.if_.then, entries, count, mark, 0);
            check_calls_stmt(v, s->u.if_.else_, entries, count, mark, 0);
            break;
        case STMT_WHILE:
            if (!mark) check_calls_expr(v, s->u.while_.cond, entries, count);
            check_calls_stmt(v, s->u.while_.body, entries, count, mark, 0);
            break;
        case STMT_FOR:
            if (!mark) {
                check_calls_expr(v, s->u.for_.var, entries, count);
                check_calls_expr(v, s->u.for_.cond, entries, count);
                check_calls_expr(v, s->u.for_.inc, entries, count);
            }
            check_calls_stmt(v, s->u.for_.body, entries, count, mark, 0);
            break;
        case STMT_SWITCH:
            if (!mark) check_calls_expr(v, s->u.switch_.cond, entries, count);
            for (int i = 0; i < s->u.switch_.case_count; ++i) {
                if (!mark && s->u.switch_.case_vals)
                    check_calls_expr(v, s->u.switch_.case_vals[i], entries, count);
                check_calls_stmt(v, s->u.switch_.cases[i], entries, count, mark, 0);
            }
            check_calls_stmt(v, s->u.switch_.default_case, entries, count, mark, 0);
            break;
        case STMT_TRY:
            check_calls_stmt(v, s->u.try_.body, entries, count, mark, 0);
            check_calls_stmt(v, s->u.try_.catch_body, entries, count, mark, 0);
            check_calls_stmt(v, s->u.try_.finally_body, entries, count, mark, 0);
            break;
        case STMT_DEFER:
            check_calls_stmt(v, s->u.defer_.stmt, entries, count, mark, 0);
            break;
        default:
            break;
    }
}

int gcl_validate_program(const GclProgram *program, GclDiagList *diags) {
    if (!program) return 0;
    Validation v = {diags, 0};
    check_sequence(&v, program->stmts, program->count);
    NameEntry *functions = NULL;
    int count = 0;
    if (program->count > 0) {
        functions = calloc((size_t)program->count, sizeof(*functions));
        if (!functions) {
            gcl_diag_add(diags, GCL_E_SEM_RUNTIME, GCL_SEV_ERROR, (GclSpan){0, 0, 0},
                         "cannot allocate memory to validate function declarations");
            return 0;
        }
    }
    for (int i = 0; i < program->count; ++i) {
        const GclStmt *s = program->stmts[i];
        if (s && s->kind == STMT_FUNC_DECL && s->u.func_decl.name)
            functions[count++] = (NameEntry){s->u.func_decl.name, s, i};
        visit_stmt(&v, s, 0, 0);
    }
    if (count > 1) {
        qsort(functions, (size_t)count, sizeof(*functions), compare_names);
        int first = 0;
        for (int i = 1; i < count; ++i) {
            if (strcmp(functions[first].name, functions[i].name) != 0) {
                first = i;
                continue;
            }
            v.errors++;
            GclDiag *d = gcl_diag_add(diags, GCL_E_SEM_DUPLICATE_FUNCTION, GCL_SEV_ERROR,
                                     stmt_span(functions[i].stmt),
                                     "function '%s' is defined more than once", functions[i].name);
            gcl_diag_relate(d, stmt_span(functions[first].stmt), "first definition is here");
        }
    }
    if (count > 0) {
        for (int i = 0; i < program->count; ++i)
            check_calls_stmt(&v, program->stmts[i], functions, count, 1, 1);
        for (int i = 0; i < program->count; ++i)
            check_calls_stmt(&v, program->stmts[i], functions, count, 0, 1);
    }
    free(functions);
    return v.errors == 0;
}
