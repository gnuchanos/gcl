/*
 * gcl_runner.c — GCL AST executor (part of SimpleRunner).
 *
 * Runs the examples from simple_doc.md:
 *   variable decl, printf("{}", ...), if/else, while, for, break/continue,
 *   arithmetic/comparison/boolean ops, scanf (simple), Math.*, Stdio.*,
 *   struct/enum/typedef, user function definition and calls.
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "gcl_runner.h"
#include "gcl_value_types.h"
#include "gcl_parser.h"
#include "gcl_error.h"
#include "gcl_module.h"
/* Native modul struct alan duzeni (Vector2/Rectangle/...) — tamamlama motoruyla
   AYNI tablo (SharedPipeline). `Raylib.Rectangle r;` bildirimini kurmak icin
   gerekir; tablo olmadan alan okumalari sessizce 0 donerdi. */
#include "gcl_native_types.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <limits.h>   /* LLONG_MAX / LLONG_MIN - the finite-narrowing bounds in gcl_to_ll */
#if defined(__APPLE__) && !defined(_WIN32)
#include <mach-o/dyld.h>
#endif
#ifndef _WIN32
#include <signal.h>
#include <setjmp.h>
#include <unistd.h>
#if defined(__linux__) || defined(__APPLE__)
#include <pthread.h>
#endif
#endif

/* -debug flag: enabled by `gcl -debug -run ...` (set by gcl_main.c).
   During a normal run runtime debug messages are NOT shown. */
int gcl_debug = 0;

/* Single debug gate: ALL runtime debug/trace output goes through here.
   Unless `gcl -debug -run ...` is given, no debug line is printed. */
static void gcl_debugf(const char *fmt, ...) {
    if (!gcl_debug) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

/* ---------- Runtime hata kanali (B17) ----------

   Butun runtime hatalari TEK noktadan gecer: mesaj stderr'e yazilir ve hata
   SAYACI artar. gcl_run_program bu sayaca bakip exit code'u ayarlar.

   Neden global sayac? call_user_func / exec_block ic cagrilari Runner'i
   `memcpy` ile KOPYALAR (bkz. `Runner sub`). Kopyaya yazilan bir BAYRAK
   cagirana geri DONMEZ; bu yuzden bayrak yerine global sayac kullanilir —
   boylece hata en distaki gcl_run_program'a ulasir. Runner'da boyle bir alan
   YOKTUR: bir zamanlar bir `error` alani vardi ve tek bir yerde yazilip hic
   OKUNMUYORDU; TURN 41'de kaldirildi.

   Eskiden her hata yalnizca `fprintf` yapiyordu: program **0** ile
   cikiyordu, CI/IDE hatayi goremiyordu. */
int gcl_runtime_errors = 0;

/* ---------- try/catch hata kanali ----------

   Butun runtime hatalari TEK noktadan gecer (runtime_errorf → error_capture).
   Iki mod vardir:

   * `try` DISINDA (g_try_depth == 0): eski TOLERANSLI davranis aynen korunur —
     mesaj hemen stderr'e yazilir, sayac artar ve program AKMAYA devam eder.
     Altin testler bu sozlesmeye dayanir: `errors/runtime_diagnostics.gcsf`
     "division by zero"dan SONRA `div 0` basmaya devam eder ve surec 1 ile cikar.
   * `try` ICINDE (g_try_depth > 0): mesaj SAKLANIR, ekrana YAZILMAZ ve sayac
     ARTMAZ — yakalanan bir hatanin gorunur izi kalmamalidir. `g_unwinding = 1`
     ile govde bloklari/ donguler hizli cikisa zorlanir; STMT_TRY yakalar.

   Bayraklar GLOBAL'dir: call_user_func ve exec_block Runner'i `memcpy` ile
   KOPYALAR (yukaridaki gerekce), kopyaya yazilan alan cagirana geri donmez.

   TURN 50 - TEK SOZLUK. Eskiden bu ceviri birimi gcl_diag.h'yi include ETMEZ
   ve kodlari `GCL_RT_CODE_*` adiyla ELLE kopyalardi; yorumu da "degerler
   gcl_diag.h'deki GCL3xxx ile AYNIdir" diyordu. Iki sozlugu elle senkron tutmak
   zorunlulugu somut bir hata uretmisti: GCL_RT_CODE_THROW = 3014, gcl_diag.h'de
   HIC YOKTU - yorumlayici, sozlugun tanimadigi bir kod uretiyor ve `-explain`
   onu "diagnostic" diye cevapliyordu. Kodlar artik gercek basliktan gelir
   (yukaridaki include); THROW/LOOP_CONTROL/CALL_DEPTH oraya eklendi. */

#define GCL_ERR_MSG_MAX 512

static char       g_err_msg[GCL_ERR_MSG_MAX];
static GclDiagCode g_err_code;
static int  g_err_line;
static int  g_err_col;
static int  g_err_len;       /* span uzunlugu: alti cizilen karakter sayisi */
static int  g_err_valid;     /* yakalanmayi bekleyen bir hata var mi? */
static int  g_err_is_throw;  /* hata acik `throw` ile mi uretildi? */
static int  g_unwinding;     /* 1 = govdeler hizli cikisa zorlanir */
static int  g_try_depth;     /* kac `try` govdesi icindeyiz? */
static GclSpan g_current_stmt_span;
/* Bir sonraki raporlamaya eklenecek "= help:" satiri (bkz. runtime_errorf_hint).
   Yalnizca hata URETILIRKEN ile RAPORLANANA kadar yasar; `error_capture`
   tuketir, bu yuzden baska bir hataya sizamaz. */
static const char *g_err_hint;

/* Calls are linked while executing. A failure snapshots the chain before
   unwinding, so catch/finally and later reporting retain the original stack. */
typedef struct RuntimeCallFrame {
    const char *name;
    GclSpan call, definition;
    struct RuntimeCallFrame *previous;
    const char *module;
    GclDiagFrameKind kind;
} RuntimeCallFrame;

#define GCL_TRACE_LIMIT 64
typedef struct {
    char name[128];
    GclSpan call, definition;
    GclDiagFrameKind kind;
} TraceEntry;

typedef struct {
    int refs, count, omitted, gap_after;
    TraceEntry entries[];
} TraceSnapshot;

static RuntimeCallFrame *g_call_stack;
static TraceSnapshot *g_error_trace;

static void trace_release(TraceSnapshot *trace) {
    if (trace && --trace->refs == 0) free(trace);
}

static TraceSnapshot *trace_capture(void) {
    int total = 0;
    for (RuntimeCallFrame *f = g_call_stack; f; f = f->previous) ++total;
    if (!total) return NULL;
    int count = total < GCL_TRACE_LIMIT ? total : GCL_TRACE_LIMIT;
    TraceSnapshot *trace = malloc(sizeof(*trace) + (size_t)count * sizeof(TraceEntry));
    if (!trace) return NULL;
    trace->refs = 1;
    trace->count = count;
    trace->omitted = total - count;
    /* Keep both the failing calls and the original entry point. */
    trace->gap_after = trace->omitted ? 48 : count;
    RuntimeCallFrame *f = g_call_stack;
    for (int i = 0; i < count; ++i, f = f->previous) {
        if (i == trace->gap_after)
            for (int skip = 0; skip < trace->omitted; ++skip) f = f->previous;
        if (f->module)
            snprintf(trace->entries[i].name, sizeof(trace->entries[i].name),
                     "%s.%s", f->module, f->name ? f->name : "<member>");
        else
            snprintf(trace->entries[i].name, sizeof(trace->entries[i].name),
                     "%s", f->name ? f->name : "<unknown>");
        trace->entries[i].kind = f->kind;
        trace->entries[i].call = f->call;
        trace->entries[i].definition = f->definition;
    }
    return trace;
}

typedef struct {
    char message[GCL_ERR_MSG_MAX];
    GclDiagCode code;
    int line, col, len, valid, is_throw;
    const char *hint;
    TraceSnapshot *trace;
} PendingError;

static PendingError pending_error_save(void) {
    PendingError saved;
    memcpy(saved.message, g_err_msg, sizeof(saved.message));
    saved.code = g_err_code;
    saved.line = g_err_line; saved.col = g_err_col; saved.len = g_err_len;
    saved.valid = g_err_valid; saved.is_throw = g_err_is_throw;
    saved.hint = g_err_hint;
    saved.trace = g_error_trace;
    if (saved.trace) ++saved.trace->refs;
    return saved;
}

static void pending_error_restore(const PendingError *saved) {
    memcpy(g_err_msg, saved->message, sizeof(g_err_msg));
    g_err_code = saved->code;
    g_err_line = saved->line; g_err_col = saved->col; g_err_len = saved->len;
    g_err_valid = saved->valid; g_err_is_throw = saved->is_throw;
    g_err_hint = saved->hint;
    trace_release(g_error_trace);
    g_error_trace = saved->trace;
    if (g_error_trace) ++g_error_trace->refs;
}

static void pending_error_dispose(PendingError *saved) {
    trace_release(saved->trace);
    saved->trace = NULL;
}
/* A native extension is outside the interpreter's ordinary error channel.
   Keep a small stack of signal guards so a native callback that re-enters GCL
   does not overwrite its caller's recovery point. Faults are fatal to the
   current GCL run: never resume the script after native state may be damaged. */
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#define GCL_NATIVE_GUARD_MAX 32
typedef struct {
    sigjmp_buf jump;
    const char *module;
    const char *member;
    GclSpan span;
} GclNativeGuard;
static _Thread_local GclNativeGuard g_native_guards[GCL_NATIVE_GUARD_MAX];
static _Thread_local volatile sig_atomic_t g_native_guard_depth;
static volatile sig_atomic_t g_native_faulted;
static struct sigaction g_native_old_actions[4];
static const int g_native_signals[4] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL };
static int g_native_handlers_installed;
#else
static int g_native_faulted;
#endif

/* ---------- runtime tanilama HAVUZU (TURN 50) ----------

   Eskiden runtime kendi satirini BURADA bicimlendirip basardi:
   "Runtime error: <mesaj>". Bu seklin kodu yok, spani yok, kaynak cercevesi
   yok - ve ayni hata bir cagri yerinde makine-okunur (kod geciren cagrilar),
   digerinde duz yaziydi (mesaj metnine "(GCL3008)" gomen cagrilar). IDE ise
   yalnizca lexer/parser tanilamalarini okuyabildigi icin runtime hatasini HIC
   okuyamiyordu.

   Artik runtime da lexer/parser gibi bir URETICIDIR: hata bu listeye kodu ve
   spaniyla eklenir, bicimlendirmeyi cagiran yapar
   (gcl_diag_list_print_mapped). Tek sozluk, tek renderer, tek "mesaji ve cikis
   kodunu kim uretiyor" yeri. Liste `main` disinda global'tir cunku hatayi
   URETEN yer ile RAPORLAYAN yer farklidir (bkz. error_escalate). */
static GclDiagList g_rt_diags;
static int g_rt_diags_ready;      /* gcl_diag_list_init cagrildi mi? */
static const char *g_rt_src;      /* fallback kaynak (preprocessed buffer) */
static size_t g_rt_src_len;
static const GclSourceMap *g_rt_map;

static GclDiagList *rt_diags(void) {
    if (!g_rt_diags_ready) {
        gcl_diag_list_init(&g_rt_diags, NULL);
        g_rt_diags_ready = 1;
    }
    return &g_rt_diags;
}

void gcl_runtime_set_source(const char *file, const char *src, size_t len,
                            const GclSourceMap *map) {
    g_rt_src = src;
    g_rt_src_len = len;
    g_rt_map = map;
    rt_diags()->file = file;    /* borrowed default; bkz. gcl_runner.h */
}

const GclDiagList *gcl_runtime_diags(void) { return rt_diags(); }

/* ---------- span helpers ----------

   "span, yapinin BASLADIGI token'dir" - parser'daki stamp_expr()/stamp_stmt()
   ile ayni kural. AST'te karsiligi OLMAYAN bir hata (modul yukleme dongusu,
   bellek yetmezligi yolu) sifir span alir: renderer o zaman line:col'suz bir
   baslik basar, ki "nerede?" sorusuna UYDURMA bir konum vermekten iyidir.
   `len` sifir olsa da renderer `^` isaretini basar (tek karakter). */
static GclSpan span_none(void) {
    GclSpan sp;
    sp.line = 0; sp.col = 0; sp.len = 0;
    return sp;
}
static GclSpan span_of_expr(const GclExpr *e) {
    GclSpan sp;
    sp.line = e ? e->line : 0;
    sp.col  = e ? e->col  : 0;
    sp.len  = e ? e->len  : 0;
    return sp;
}
static GclSpan span_of_stmt(const GclStmt *s) {
    GclSpan sp;
    sp.line = s ? s->line : 0;
    sp.col  = s ? s->col  : 0;
    sp.len  = s ? s->len  : 0;
    return sp;
}

/* ---------- the ONE place a runtime failure becomes a diagnostic ----------

   TURN 50 removed the message-text code sniffing that used to live here
   (`code_from_message`). It existed for ONE reason: about half the call sites
   passed a code as a number while the other half wrote it INTO the sentence
   ("division by zero"), so the error object had to read the prose
   back out to answer `e.code`. Now every call site passes its code and its
   span, the messages are plain sentences, and the code reaches the user
   through the renderer instead of through a parenthesised suffix - so the
   same failure can no longer be machine-readable at one site and prose at
   another, and there is no second table to keep in sync. */
static void runtime_report_pending(void) {
    GclSpan span;
    span.line = g_err_line;
    span.col  = g_err_col;
    span.len  = g_err_len;
    gcl_runtime_errors++;
    GclDiag *diag = gcl_diag_add(rt_diags(), g_err_code, GCL_SEV_ERROR, span,
                                 "%s", g_err_msg);
    if (diag && g_error_trace) {
        int i = 0;
        for (; i < g_error_trace->count; ++i) {
            TraceEntry *entry = &g_error_trace->entries[i];
            GclSpan call = entry->call, definition = entry->definition;
            const char *call_file = rt_diags()->file, *definition_file = rt_diags()->file;
            int original;
            if (g_rt_map && call.line > 0 &&
                gcl_smap_lookup(g_rt_map, call.line, &call_file, NULL, NULL, &original))
                call.line = original;
            if (g_rt_map && definition.line > 0 &&
                gcl_smap_lookup(g_rt_map, definition.line, &definition_file, NULL, NULL, &original))
                definition.line = original;
            if (!gcl_diag_add_frame(diag, entry->kind, entry->name, call.line > 0 ? call_file : NULL,
                                    call, definition.line > 0 ? definition_file : NULL, definition))
                break;
        }
        diag->frames_omitted = g_error_trace->omitted + g_error_trace->count - i;
        diag->frame_gap_after = g_error_trace->gap_after < i ? g_error_trace->gap_after : i;
    }
    const char *hint = g_err_hint;
    if (!hint) {
        switch (g_err_code) {
            case GCL_E_SEM_DIV_ZERO:
                hint = "Check the divisor and the values passed by the callers below.";
                break;
            case GCL_E_SEM_OUT_OF_BOUNDS:
                hint = "Check the index calculation against the array length. Valid indices start at 0.";
                break;
            case GCL_E_SEM_INDEX_TYPE:
                hint = "Use a finite integer index within the supported range.";
                break;
            case GCL_E_SEM_BAD_ARGC:
                hint = "Compare the highlighted call with the function definition in the call stack.";
                break;
            case GCL_E_SEM_ASSIGN_CONST:
                hint = "Initialize the const at its declaration or use a mutable variable.";
                break;
            case GCL_E_SEM_CALL_DEPTH:
                hint = "Check the repeated calls for a missing base case or unintended recursion.";
                break;
            case GCL_E_SEM_NATIVE_LOAD:
                hint = "Check the module ABI, architecture and dependent libraries.";
                break;
            default: break;
        }
    }
    if (diag && hint) gcl_diag_hint(diag, "%s", hint);
    g_err_hint = NULL;
    if (!diag) {
        fprintf(stderr, "Runtime error: %s\n", g_err_msg);
        return;
    }
    /* Render while the source map is alive, then retain physical coordinates
       in the diagnostic list for API clients after the pipeline returns. */
    const char *file = NULL, *source = NULL;
    size_t source_len = 0;
    int original_line = 0;
    int mapped = g_rt_map && span.line > 0 &&
        gcl_smap_lookup(g_rt_map, span.line, &file, &source, &source_len, &original_line);
    char display[GCL_ERR_MSG_MAX + 64];
    int line = mapped ? original_line : span.line;
    if (line > 0)
        snprintf(display, sizeof(display), "Runtime error: %s at %d:%d",
                 g_err_msg, line, span.col > 0 ? span.col : 1);
    else
        snprintf(display, sizeof(display), "Runtime error: %s", g_err_msg);
    GclDiag rendered = *diag;
    rendered.message = display;
    gcl_diag_print_mapped(stderr, &rendered, g_rt_map, g_rt_src, g_rt_src_len);
    if (mapped) {
        char *file_copy = file ? strdup(file) : NULL;
        if (file_copy) {
            free(diag->file);
            diag->file = file_copy;
        }
        diag->span.line = original_line;
    }
}

/* Hatayi kaydet. Raporlama karari modu belirler (bkz. yukaridaki aciklama).
   `span`: hatanin kaynak konumu (yoksa span_none()), `code`: GCL3xxx kodu. */
static void error_capture(const char *msg, GclDiagCode code, GclSpan span,
                          int is_throw) {
    /* Preserve the first failure while an expression is unwinding.
       Cleanup explicitly clears g_unwinding before running new code. */
    if (g_unwinding && g_try_depth > 0) return;
    trace_release(g_error_trace);
    g_error_trace = trace_capture();
    snprintf(g_err_msg, sizeof(g_err_msg), "%s", msg ? msg : "error");
    if (code == GCL_E_NONE) code = GCL_E_SEM_RUNTIME;
    g_err_code = code;
    g_err_line = span.line;
    g_err_col  = span.col;
    g_err_len  = span.len;
    g_err_valid = 1;
    g_err_is_throw = is_throw;
    if (g_try_depth > 0) { g_unwinding = 1; g_err_hint = NULL; return; }   /* try yakalayabilir */
    runtime_report_pending();
    /* Acik `throw` yakalanmadiysa program DURUR (Python gibi); siradan runtime
       hatasi toleransli modda akisa devam eder (legacy sozlesme). */
    if (is_throw) g_unwinding = 1;
}

/* Spansiz varyant: konum bilinmiyorsa (modul yukleme dongusu, bellek
   yetmezligi) cagiran span_none() gecirir ve renderer line:col'suz bir baslik
   basar. Kodu GCL_E_SEM_RUNTIME'dir: "genel runtime hatasi". */
static void runtime_errorf(GclSpan span, const char *fmt, ...) {
    char msg[GCL_ERR_MSG_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    error_capture(msg, GCL_E_SEM_RUNTIME, span, 0);
}

/* Ipucu tasiyan varyant: mesaj kisa kalir (altin testler
   "Runtime error: <mesaj>" satirini birebir sabitler), aciklama ise
   tanilamanin "= help:" satirina gider - IDE onu okur, kullanicinin gordugu
   duz satir degismez. */
static void runtime_errorf_hint(GclSpan span, const char *hint, const char *fmt, ...) {
    char msg[GCL_ERR_MSG_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    g_err_hint = hint;
    error_capture(msg, GCL_E_SEM_RUNTIME, span, 0);
}

/* Kodlu varyant: ayni kod HEM `e.code`a HEM basilacak tanilamaya gider. */
static void runtime_errorcf(GclDiagCode code, GclSpan span, const char *fmt, ...) {
    char msg[GCL_ERR_MSG_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    error_capture(msg, code, span, 0);
}

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
static void native_signal_handler(int sig) {
    sig_atomic_t depth = g_native_guard_depth;
    if (depth > 0 && depth <= GCL_NATIVE_GUARD_MAX)
        siglongjmp(g_native_guards[depth - 1].jump, sig ? sig : 1);

    /* No interpreter/native call recovery point exists. Avoid stdio and
       allocation in the signal handler; these fixed English messages are
       async-signal-safe and deliberately contain no fault address. */
    static const char message[] =
        "GCL runtime error: process received a fatal native signal outside a guarded native call.\n";
    (void)write(STDERR_FILENO, message, sizeof(message) - 1);
    _exit(128 + (sig & 127));
}

static int native_handlers_install(void) {
    if (g_native_handlers_installed) return 1;
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = native_signal_handler;
    sigemptyset(&action.sa_mask);
    for (int i = 0; i < 4; ++i) {
        if (sigaction(g_native_signals[i], &action, &g_native_old_actions[i]) != 0) {
            while (--i >= 0)
                (void)sigaction(g_native_signals[i], &g_native_old_actions[i], NULL);
            return 0;
        }
    }
    g_native_handlers_installed = 1;
    return 1;
}

static void native_handlers_restore(void) {
    if (!g_native_handlers_installed) return;
    for (int i = 0; i < 4; ++i)
        (void)sigaction(g_native_signals[i], &g_native_old_actions[i], NULL);
    g_native_handlers_installed = 0;
}
#endif

/* Invoke every exported native member through this gate. The handler only
   records a synchronous fault and jumps back here; formatting/reporting stays
   in normal execution context. */
static double native_invoke(GclSpan span, const char *module,
                            const char *member, GclNativeFn fn,
                            int argc, const char **argv) {
    if (!fn || g_native_faulted) return 0.0;
    if (span.line <= 0) span = g_current_stmt_span;
    RuntimeCallFrame frame = { member ? member : "<member>", span, span_none(),
                               g_call_stack, module ? module : "<module>", GCL_FRAME_CALL };
    g_call_stack = &frame;
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    sig_atomic_t depth = g_native_guard_depth;
    if (depth >= GCL_NATIVE_GUARD_MAX) {
        g_native_faulted = 1;
        int saved_try_depth = g_try_depth;
        g_try_depth = 0;
        runtime_errorcf(GCL_E_SEM_RUNTIME, span,
                        "native call %s.%s exceeded the supported nested call depth",
                        module ? module : "<module>", member ? member : "<member>");
        g_try_depth = saved_try_depth;
        g_unwinding = 1;
        g_call_stack = frame.previous;
        return 0.0;
    }
    GclNativeGuard *guard = &g_native_guards[depth];
    guard->module = module;
    guard->member = member;
    guard->span = span;
    g_native_guard_depth = depth + 1;
    int fault = sigsetjmp(guard->jump, 1);
    if (fault == 0) {
        double result = fn(argc, argv);
        g_native_guard_depth = depth;
        g_call_stack = frame.previous;
        return result;
    }
    /* A native fault can jump over callback frames on the C stack. */
    g_call_stack = &frame;
    g_native_guard_depth = depth;
    g_native_faulted = 1;
    const char *signal_name = "fatal signal";
    const char *cause = "native code performed an invalid operation";
    if (fault == SIGSEGV) {
        signal_name = "SIGSEGV";
        cause = "native code accessed invalid or expired memory";
    } else if (fault == SIGBUS) {
        signal_name = "SIGBUS";
        cause = "native code made an invalid memory access or alignment operation";
    } else if (fault == SIGFPE) {
        signal_name = "SIGFPE";
        cause = "native code performed an invalid arithmetic operation";
    } else if (fault == SIGILL) {
        signal_name = "SIGILL";
        cause = "native code attempted to execute an invalid instruction";
    }
    int saved_try_depth = g_try_depth;
    g_try_depth = 0; /* a native crash is fatal, not a catchable language error */
    runtime_errorcf(GCL_E_SEM_RUNTIME, span,
                    "native call %s.%s terminated with %s: %s; the GCL run was stopped",
                    module ? module : "<module>", member ? member : "<member>",
                    signal_name, cause);
    g_try_depth = saved_try_depth;
    g_unwinding = 1;
#else
    double result = fn(argc, argv);
    g_call_stack = frame.previous;
    return result;
#endif
    g_call_stack = frame.previous;
    return 0.0;
}

#ifdef _WIN32
#include <windows.h>
#include <io.h>
#define access _access
#else
#include <dlfcn.h>
#include <dirent.h>   /* opendir/readdir — the case-insensitive module lookup */
#include <unistd.h>
#if defined(__linux__) || defined(__APPLE__)
#include <pthread.h>
#endif
#endif

/* ---------- Variable environment ---------- */

typedef struct Var {
    char *name;
    double num;
    char *str;          /* string ise */
    int is_string;
    char *decl_type;    /* declared type (gcChar, char, int, ...) */
    int array_inner;
    int array_size;     /* 0=not an array, -1=empty char[], N=char[N] */
    int is_pointer;     /* char *ptr */
    int is_const;       /* 1=const variable (cannot be assigned) */
    int is_global;      /* 1=global variable (survives function exit) */
    /* int arr[] = {...} numeric array support */
    double *arr_vals;
    int arr_count;
    /* char array of strings: e.g. char texts[3][20] */
    char **arr_strs;
    /* array of struct members (for struct T arr[N]) */
    struct GclStructValue **arr_members;
    struct GclStructValue *members; /* if this is a struct variable */
    struct Var *next;
    struct Var *hash_next;
} Var;

typedef struct TypedefDef {
    char *alias;
    char *base;
    struct TypedefDef *next;
} TypedefDef;

typedef struct StructDef {
    char *name;
    char **member_names;
    char **member_types;
    int member_count;
    struct StructDef *next;
} StructDef;

typedef struct FuncDef {
    char *name;
    /* TURN 26 — ONE array of GclParam {name, type}, copied from the AST.
       Previously the runner kept a SECOND pair of parallel arrays (`params` +
       `param_types`); two structures holding the same fact is what let them
       drift, and the struct-parameter path left the type slot uninitialized. */
    GclParam *params;
    int param_count;
    GclStmt *body;
    GclSpan definition;
    /* Donus tipi. Bir degerin turu fonksiyon sinirindan gecerken kaybolmasin
       diye tasinir: `char pick()`in sonucu karakter, `gcChar greet()`in sonucu
       metin olarak yazdirilir. Parametre tipi artik `params[i].type` alanidir. */
    char *return_type;
    struct FuncDef *next;
} FuncDef;

/* GCL library loaded via #lib <Name> (Name.gclib) */
/* #lib/.gclib support removed — LibModule type eliminated */

/* A loaded native module */
typedef struct NativeModule {
    char *name;
#ifdef _WIN32
    HMODULE handle;
#else
    void *handle;
#endif
    const GclNativeEntry *entries;
    int entry_count;
    struct NativeModule *next;
} NativeModule;

/* Cache only successful lookups. The generation changes whenever the
   variable list changes, so shadowing and scope exits cannot leave stale pointers. */
typedef struct {
    uintptr_t key;
    Var *var;
    unsigned long generation;
} VarCacheEntry;

#define VAR_CACHE_SIZE 64
#define VAR_BUCKET_COUNT 1024

struct GclEnv {
    Var *vars;
    unsigned long vars_generation;
    int has_wide;
    int has_quad;
    VarCacheEntry var_cache[VAR_CACHE_SIZE];
    Var *var_buckets[VAR_BUCKET_COUNT];
    TypedefDef *typedefs;
    StructDef *structs;
    FuncDef *funcs;
    NativeModule *modules;
    /* lib bundles removed */
    GclExternDll extern_dlls[16];
    int extern_dll_count;
    GclExternReg extern_regs[64];
    int extern_reg_count;
    char base_dir[4096];
    /* main(int argc, char *argv[]) support */
    int arg_count;
    char **arg_vals;
};

/* forward declarations */
static void free_struct_members(GclStructValue *m);
static GclStructValue *clone_struct_members(GclStructValue *m);
static StructDef *find_struct(GclEnv *env, const char *name);

static void env_vars_changed(GclEnv *env) {
    if (++env->vars_generation == 0) {
        memset(env->var_cache, 0, sizeof(env->var_cache));
    }
}

/* Buckets preserve insertion order, including shadowed names. The list
   remains the owner and defines scope order. */
static size_t env_name_bucket(const char *name) {
    uint32_t hash = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p)
        hash = (hash ^ *p) * 16777619u;
    return hash & (VAR_BUCKET_COUNT - 1);
}
static void env_unindex_var(GclEnv *env, Var *v) {
    Var **slot = &env->var_buckets[env_name_bucket(v->name)];
    while (*slot && *slot != v) slot = &(*slot)->hash_next;
    if (*slot) *slot = v->hash_next;
}
static void env_link_var(GclEnv *env, Var *v) {
    size_t bucket = env_name_bucket(v->name);
    v->hash_next = env->var_buckets[bucket];
    env->var_buckets[bucket] = v;
    v->next = env->vars;
    env->vars = v;
    env_vars_changed(env);
}

static Var *env_find(GclEnv *env, const char *name) {
    if (!env || !name) return NULL;
    uintptr_t key = (uintptr_t)name;
    size_t slot = ((key >> 4) ^ (key >> 11)) & (VAR_CACHE_SIZE - 1);
    VarCacheEntry *entry = &env->var_cache[slot];
    if (entry->var && entry->generation == env->vars_generation &&
        entry->key == key && strcmp(entry->var->name, name) == 0)
        return entry->var;
    for (Var *v = env->var_buckets[env_name_bucket(name)]; v; v = v->hash_next) {
        if (strcmp(v->name, name) == 0) {
            entry->key = key;
            entry->var = v;
            entry->generation = env->vars_generation;
            return v;
        }
    }
    return NULL;
}

/* Remove a block-scoped variable (like a for-init) from env (end of scope) */
static void env_remove_var(GclEnv *env, const char *name) {
    if (!env || !name) return;
    Var **pp = &env->vars;
    while (*pp) {
        Var *v = *pp;
        if (strcmp(v->name, name) == 0) {
            *pp = v->next;
            env_unindex_var(env, v);
            env_vars_changed(env);
            if (v->name) free(v->name);
            if (v->str) free(v->str);
            if (v->decl_type) free(v->decl_type);
            if (v->members) free_struct_members(v->members);
            if (v->arr_vals) free(v->arr_vals);
            if (v->arr_strs) {
                for (int i = 0; i < v->arr_count; i++) if (v->arr_strs[i]) free(v->arr_strs[i]);
                free(v->arr_strs);
            }
            if (v->arr_members) {
                for (int i = 0; i < v->arr_count; i++) if (v->arr_members[i]) free_struct_members(v->arr_members[i]);
                free(v->arr_members);
            }
            free(v);
            return;
        }
        pp = &v->next;
    }
}

/* Blok cikisi: bir bloga girmeden ONCEKI liste basini (`mark`) alir ve mark'in
   ONUNDE kalan (yani blok ICINDE olusan) degiskenleri siler. Boylece dongu
   govdesinde tanimlanan degiskenler dongu bitince yasar (C blok-scope).
   `global` isaretli degiskenler korunur. `mark` NULL ise env tamamen bloktu. */
static void env_scope_exit(GclEnv *env, Var *mark) {
    if (!env) return;
    Var **pp = &env->vars;
    while (*pp && *pp != mark) {
        Var *v = *pp;
        if (v->is_global) { pp = &v->next; continue; }
        *pp = v->next;
        env_unindex_var(env, v);
        env_vars_changed(env);
        if (v->name) free(v->name);
        if (v->str) free(v->str);
        if (v->decl_type) free(v->decl_type);
        if (v->members) free_struct_members(v->members);
        if (v->arr_vals) free(v->arr_vals);
        if (v->arr_strs) {
            for (int i = 0; i < v->arr_count; i++) if (v->arr_strs[i]) free(v->arr_strs[i]);
            free(v->arr_strs);
        }
        if (v->arr_members) {
            for (int i = 0; i < v->arr_count; i++) if (v->arr_members[i]) free_struct_members(v->arr_members[i]);
            free(v->arr_members);
        }
        free(v);
    }
}

static void env_set_num(GclEnv *env, const char *name, double val) {
    Var *v = env_find(env, name);
    if (!v) {
        v = (Var *)calloc(1, sizeof(Var));
        if (!v) return;
        if (!(v->name = strdup(name))) {
            free(v);
            runtime_errorf(g_current_stmt_span, "out of memory storing variable '%s'", name);
            return;
        }
        env_link_var(env, v);
    }
    /* real overflow/clamp semantics for types like int8/uint8/.../float32 */
    v->num = truncate_to_declared_type(val, v->decl_type);
    v->is_string = 0;
    v->array_size = 0;
    v->is_pointer = 0;
    if (v->str) { free(v->str); v->str = NULL; }
}

static void env_set_str(GclEnv *env, const char *name, const char *val) {
    Var *v = env_find(env, name);
    if (!v) {
        v = (Var *)calloc(1, sizeof(Var));
        if (!v || !(v->name = strdup(name))) {
            free(v);
            runtime_errorf(g_current_stmt_span, "out of memory storing string '%s'", name);
            return;
        }
        env_link_var(env, v);
    }
    /* val may point into v->str. Preserve fixed-size array capacity too. */
    const char *text = val ? val : "";
    size_t length = strlen(text), capacity = length;
    if (v->array_size > 0 && (size_t)v->array_size > capacity)
        capacity = (size_t)v->array_size;
    char *copy = (char *)calloc(capacity + 1, 1);
    if (!copy) {
        runtime_errorf(g_current_stmt_span, "out of memory storing string '%s'", name);
        return;
    }
    memcpy(copy, text, length);
    free(v->str);
    v->str = copy;
    v->is_string = 1;
    v->num = 0;
}

static double env_get_num(GclEnv *env, const char *name) {
    Var *v = env_find(env, name);
    if (!v) return 0.0;
    if (v->is_string && v->str) return atof(v->str);
    return v->num;
}

/* Build the struct member list (recursive nested struct) */
static void build_members_recursive(GclEnv *env, GclStructValue **head, StructDef *def) {
    if (!env || !head || !def) return;
    *head = NULL;
    for (int i = def->member_count - 1; i >= 0; i--) {
        GclStructValue *m = (GclStructValue *)calloc(1, sizeof(GclStructValue));
        if (!m) continue;
        m->name = strdup(def->member_names[i]);
        m->num = 0.0;
        m->is_string = 0;
        m->members = NULL;
        /* the member's declared type — used for clamping types like int8/float32 */
        if (def->member_types && def->member_types[i])
            m->decl_type = strdup(def->member_types[i]);
        /* if the member type is another struct, build it recursively */
        if (def->member_types && def->member_types[i]) {
            StructDef *nsd = find_struct(env, def->member_types[i]);
            if (nsd) build_members_recursive(env, &m->members, nsd);
        }
        m->next = *head;
        *head = m;
    }
}

/* Create a struct variable */
static void env_set_struct(GclEnv *env, const char *name, StructDef *def) {
    Var *v = env_find(env, name);
    if (!v) {
        v = (Var *)calloc(1, sizeof(Var));
        if (!v) return;
        if (!(v->name = strdup(name))) {
            free(v);
            runtime_errorf(g_current_stmt_span, "out of memory storing variable '%s'", name);
            return;
        }
        env_link_var(env, v);
    }
    v->is_string = 0;
    if (v->str) { free(v->str); v->str = NULL; }
    if (v->members) free_struct_members(v->members);
    v->members = NULL;
    build_members_recursive(env, &v->members, def);
}

/* ---------- Native (raylib) struct degiskenleri ----------

   Raylib/Raygui struct'lari GCL'de bir DEGERDIR ve iki yazim gecerlidir:
       Rectangle r;          // duz
       Raylib.Rectangle r;   // modul oneki ile (bkz. complete/complete_type.c)
   Alan listesi gcl_native_types.c'de tek kaynaktan gelir. Bu yol olmadan
   `r.x` SESSIZCE 0 donuyordu: hata yok, yanlis deger var. */

/* Tipi native struct'a coz; modul oneki (`Raylib.Rectangle`) soyulur. */
static const GclNativeStruct *lookup_native_struct(const char *type) {
    if (!type || !type[0]) return NULL;
    const GclNativeStruct *ns = gcl_native_struct(type);
    if (ns) return ns;
    const char *dot = strrchr(type, '.');
    return dot ? gcl_native_struct(dot + 1) : NULL;
}

/* Native struct alanlarini kur (ic ice struct'lar ozyinelemeli). */
static void build_native_members(GclStructValue **head, const GclNativeStruct *ns) {
    if (!head || !ns) return;
    *head = NULL;
    for (int i = ns->field_count - 1; i >= 0; i--) {
        GclStructValue *m = (GclStructValue *)calloc(1, sizeof(GclStructValue));
        if (!m) continue;
        m->name = strdup(ns->fields[i].name ? ns->fields[i].name : "");
        m->num = 0.0;
        m->is_string = 0;
        m->members = NULL;
        if (ns->fields[i].type) {
            m->decl_type = strdup(ns->fields[i].type);
            /* Alan baska bir native struct ise (Vector3 position) icini de kur;
               yoksa `camera.position.x` sessizce 0 donerdi. */
            const GclNativeStruct *sub = gcl_native_struct(ns->fields[i].type);
            if (sub) build_native_members(&m->members, sub);
        }
        m->next = *head;
        *head = m;
    }
}

/* Native struct degiskeni yarat (varsa uzerine yaz). */
static void env_set_native_struct(GclEnv *env, const char *name, const GclNativeStruct *ns) {
    Var *v = env_find(env, name);
    if (!v) {
        v = (Var *)calloc(1, sizeof(Var));
        if (!v) return;
        if (!(v->name = strdup(name))) {
            free(v);
            runtime_errorf(g_current_stmt_span, "out of memory storing variable '%s'", name);
            return;
        }
        env_link_var(env, v);
    }
    v->is_string = 0;
    if (v->str) { free(v->str); v->str = NULL; }
    if (v->members) free_struct_members(v->members);
    v->members = NULL;
    build_native_members(&v->members, ns);
    if (v->decl_type) free(v->decl_type);
    v->decl_type = strdup(ns->type ? ns->type : "");
}

/* Read a struct member value */
static double env_get_member_num(GclEnv *env, const char *var_name, const char *member) {
    Var *v = env_find(env, var_name);
    if (!v || !v->members) return 0.0;
    for (GclStructValue *m = v->members; m; m = m->next) {
        if (strcmp(m->name, member) == 0) return m->num;
    }
    return 0.0;
}

static const char *env_get_member_str(GclEnv *env, const char *var_name, const char *member) {
    Var *v = env_find(env, var_name);
    if (!v || !v->members) return NULL;
    for (GclStructValue *m = v->members; m; m = m->next) {
        if (strcmp(m->name, member) == 0) return m->is_string && m->str ? m->str : NULL;
    }
    return NULL;
}

/* Write a struct member value — clamp according to the member type */
static void env_set_member_num(GclEnv *env, const char *var_name, const char *member, double val) {
    Var *v = env_find(env, var_name);
    if (!v || !v->members) return;
    for (GclStructValue *m = v->members; m; m = m->next) {
        if (strcmp(m->name, member) == 0) {
            m->num = truncate_to_declared_type(val, m->decl_type);
            m->is_string = 0;
            return;
        }
    }
}

/* Write a struct member string value */
static void env_set_member_str(GclEnv *env, const char *var_name, const char *member, const char *val) {
    Var *v = env_find(env, var_name);
    if (!v || !v->members) return;
    for (GclStructValue *m = v->members; m; m = m->next) {
        if (strcmp(m->name, member) == 0) {
            if (m->str) free(m->str);
            m->str = strdup(val ? val : "");
            m->is_string = 1;
            m->num = 0;
            return;
        }
    }
}

/* Struct member listesini temizle (recursive nested) */
static void free_struct_members(GclStructValue *m) {
    while (m) {
        GclStructValue *nx = m->next;
        if (m->name) free(m->name);
        if (m->str) free(m->str);
        if (m->decl_type) free(m->decl_type);
        if (m->members) free_struct_members(m->members);
        free(m);
        m = nx;
    }
}

/* Copy a struct value (deep copy from the same list, recursive nested) */
static GclStructValue *clone_struct_members(GclStructValue *m) {
    GclStructValue *head = NULL, *tail = NULL;
    while (m) {
        GclStructValue *nm = (GclStructValue *)calloc(1, sizeof(GclStructValue));
        if (!nm) break;
        if (m->name) nm->name = strdup(m->name);
        if (m->decl_type) nm->decl_type = strdup(m->decl_type);
        if (m->is_string && m->str) {
            nm->str = strdup(m->str);
            nm->is_string = 1;
        } else {
            nm->num = m->num;
            nm->is_string = 0;
        }
        if (m->members) nm->members = clone_struct_members(m->members);
        if (!head) head = nm; else tail->next = nm;
        tail = nm;
        m = m->next;
    }
    return head;
}

/* Look up a typedef */
static const char *find_typedef_base(GclEnv *env, const char *alias) {
    for (TypedefDef *td = env->typedefs; td; td = td->next) {
        if (strcmp(td->alias, alias) == 0) return td->base;
    }
    return NULL;
}

/* Look up a struct definition */
static StructDef *find_struct(GclEnv *env, const char *name) {
    for (StructDef *sd = env->structs; sd; sd = sd->next) {
        if (strcmp(sd->name, name) == 0) return sd;
    }
    return NULL;
}

/* Look up a function */
static FuncDef *find_func(GclEnv *env, const char *name) {
    for (FuncDef *fd = env->funcs; fd; fd = fd->next) {
        if (strcmp(fd->name, name) == 0) return fd;
    }
    return NULL;
}

/* ---------- Runner ---------- */

typedef struct {
    GclEnv *env;
    int return_flag;
    double return_value;
    int break_flag;
    int continue_flag;
    /* B31 — `break`/`continue` yalnizca bir dongu/switch ICINDE gecerlidir.
       Sayaclar olmadan dongu DISINDAKI bir `break`, exec_block'un dongusunu
       durdurup blogu SESSIZCE bitiriyordu: hata yok, exit 0, kullaniciya
       hicbir sey soylenmiyordu (`bug_33_breakout`).
       INCE NOKTA: call_user_func ve gcl_run_program Runner'i `memcpy` ile
       KOPYALAR, bu yuzden `sub` icinde bu sayaclar SIFIRLANIR — aksi halde
       dongu icinden cagrilan bir fonksiyondaki `break` "gecerli" sayilirdi. */
    int loop_depth;       /* kac dongu icinde? (`continue` icin) */
    int breakable_depth;  /* kac dongu/switch icinde? (`break` icin) */
    GclStructValue *return_struct;  /* struct return value */
    GclExpr *return_init_list;      /* struct literal return { ... } */
    /* Metin donduren fonksiyonlar icin kanal (gcChar / char* / char[N]).
       `return_value` yalnizca bir double tasir; bu kanal olmadan bir
       fonksiyonun dondurdugu METIN kayboluyordu ve `printf("{}", greet())`
       0 yaziyordu. Sahibi bu Runner'dir; tuketiciler yalnizca OKUR. */
    char *return_str;
    char return_exact[64];
    int return_exact_kind; /* 1=signed, 2=unsigned, 3=binary128 */
    const char *return_type;
} Runner;

/* GCC's binary128 arithmetic is available without linking quadmath. Load
   quadmath only for decimal conversion and formatting when float128 is used. */
#if defined(__SIZEOF_FLOAT128__)
typedef __float128 GclQuad;
typedef struct { GclQuad value; int quad; } GclQuadValue;
typedef GclQuad (*GclQuadParse)(const char *, char **);
typedef int (*GclQuadPrint)(char *, size_t, const char *, ...);
typedef GclQuad (*GclQuadMod)(GclQuad, GclQuad);
static GclQuadMod quad_mod_fn;
static GclQuadParse quad_parse_fn;
static GclQuadPrint quad_print_fn;
static int quad_init(void) {
    if (quad_parse_fn && quad_print_fn) return 1;
#ifdef _WIN32
    HMODULE lib = LoadLibraryA("libquadmath-0.dll");
    if (!lib) return 0;
    quad_parse_fn = (GclQuadParse)GetProcAddress(lib, "strtoflt128");
    quad_print_fn = (GclQuadPrint)GetProcAddress(lib, "quadmath_snprintf");
    quad_mod_fn = (GclQuadMod)GetProcAddress(lib, "fmodq");
    if (!quad_parse_fn || !quad_print_fn || !quad_mod_fn) { FreeLibrary(lib); quad_parse_fn = NULL; quad_print_fn = NULL; }
#else
    void *lib = dlopen("libquadmath.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) return 0;
    quad_parse_fn = (GclQuadParse)dlsym(lib, "strtoflt128");
    quad_print_fn = (GclQuadPrint)dlsym(lib, "quadmath_snprintf");
    quad_mod_fn = (GclQuadMod)dlsym(lib, "fmodq");
    if (!quad_parse_fn || !quad_print_fn || !quad_mod_fn) { dlclose(lib); quad_parse_fn = NULL; quad_print_fn = NULL; }
#endif
    return quad_parse_fn && quad_print_fn;
}

static int is_quad_type(const char *type) { return type && !strcmp(type, "float128"); }
static int quad_parse(const char *text, GclQuad *value) {
    if (!text || !*text || !quad_init()) return 0;
    char *end = NULL;
    GclQuad q = quad_parse_fn(text, &end);
    if (!end || end == text || (*end && strcmp(end, "f") && strcmp(end, "F"))) return 0;
    *value = q;
    return 1;
}
static int quad_format(GclQuad value, char text[64]) {
    if (!quad_init()) return 0;
    /* Find the shortest decimal that round-trips to the same binary128. */
    for (int precision = 1; precision <= 36; precision++) {
        if (quad_print_fn(text, 64, "%.*Qg", precision, value) <= 0) return 0;
        if (quad_parse_fn(text, NULL) == value) return 1;
    }
    return 1;
}
static int quad_eval(GclExpr *e, Runner *r, GclQuadValue *out) {
    if (!e) return 0;
    if (e->kind == AST_EXPR_FLOAT) {
        if (e->str && quad_parse(e->str, &out->value)) { out->quad = 0; return 1; }
        return 0;
    }
    if (e->kind == AST_EXPR_VAR) {
        Var *v = env_find(r->env, e->name);
        if (!v || v->is_string) return 0;
        out->quad = is_quad_type(v->decl_type);
        if (out->quad) return quad_parse(v->str, &out->value);
        out->value = (GclQuad)v->num;
        return 1;
    }
    if (e->kind == AST_EXPR_ARRAY && e->left && e->left->kind == AST_EXPR_VAR) {
        Var *v = env_find(r->env, e->left->name);
        GclQuadValue index;
        if (!v || !is_quad_type(v->decl_type) || !v->arr_strs ||
            !quad_eval(e->right, r, &index) || index.value < 0 ||
            index.value >= v->arr_count) return 0;
        int i = (int)index.value;
        if ((GclQuad)i != index.value) return 0;
        out->quad = 1;
        return quad_parse(v->arr_strs[i], &out->value);
    }
    if (e->kind == AST_EXPR_CAST && quad_eval(e->left, r, out)) {
        if (is_quad_type(e->str)) out->quad = 1;
        return 1;
    }
    if (e->kind == AST_EXPR_UNOP) {
        if (!quad_eval(e->right, r, out)) return 0;
        if (e->op == OP_SUB) out->value = -out->value;
        else if (e->op == OP_NOT) { out->value = !out->value; out->quad = 0; }
        else if (e->op != OP_ADD) return 0;
        return 1;
    }
    if (e->kind != AST_EXPR_BINOP) return 0;
    GclQuadValue a, b;
    if (!quad_eval(e->left, r, &a) || !quad_eval(e->right, r, &b)) return 0;
    out->quad = a.quad || b.quad;
    switch (e->op) {
        case OP_ADD: out->value = a.value + b.value; break;
        case OP_SUB: out->value = a.value - b.value; break;
        case OP_MUL: out->value = a.value * b.value; break;
        case OP_DIV:
            if (!b.value) {
                if (out->quad) runtime_errorcf(GCL_E_SEM_DIV_ZERO, span_of_expr(e), "division by zero");
                else return 0;
                out->value = 0;
            } else out->value = a.value / b.value;
            break;
        case OP_MOD:
            if (!b.value) {
                if (out->quad) runtime_errorcf(GCL_E_SEM_DIV_ZERO, span_of_expr(e), "modulo by zero");
                else return 0;
                out->value = 0;
            } else {
                if (!quad_mod_fn) return 0;
                out->value = quad_mod_fn(a.value, b.value);
            }
            break;
        case OP_EQ: out->value = a.value == b.value; break;
        case OP_NE: out->value = a.value != b.value; break;
        case OP_LT: out->value = a.value < b.value; break;
        case OP_LE: out->value = a.value <= b.value; break;
        case OP_GT: out->value = a.value > b.value; break;
        case OP_GE: out->value = a.value >= b.value; break;
        case OP_AND: out->value = a.value && b.value; break;
        case OP_OR: out->value = a.value || b.value; break;
        default: return 0;
    }
    return 1;
}
static void quad_store(Var *v, GclQuad value) {
    char text[64];
    if (!v || !quad_format(value, text)) return;
    char *copy = strdup(text);
    if (!copy) return;
    free(v->str); v->str = copy; v->is_string = 0; v->num = (double)value;
}
static int quad_print_expr(GclExpr *e, Runner *r, char text[64]) {
    GclQuadValue q;
    return quad_eval(e, r, &q) && q.quad && quad_format(q.value, text);
}
#else
static int is_quad_type(const char *type) { (void)type; return 0; }
#endif

/* Integer values wider than double's mantissa retain a canonical decimal
   representation in Var.str / arr_strs. Arithmetic uses unsigned bits so
   signed overflow never invokes C undefined behavior. */
#if defined(__SIZEOF_INT128__)
typedef unsigned __int128 GclWideBits;
typedef struct { GclWideBits bits; int uns; int wide; } GclWide;

static int is_wide_type(const char *type) {
    return type && (!strcmp(type, "int128") || !strcmp(type, "uint128"));
}

static int wide_parse(const char *s, GclWide *out) {
    if (!s || !*s) return 0;
    int neg = *s == '-';
    if (neg || *s == '+') s++;
    int base = 10;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
    GclWideBits n = 0, max = ~(GclWideBits)0;
    int digits = 0;
    while (*s) {
        unsigned d;
        if (*s >= '0' && *s <= '9') d = (unsigned)(*s - '0');
        else if (*s >= 'a' && *s <= 'f') d = (unsigned)(*s - 'a' + 10);
        else if (*s >= 'A' && *s <= 'F') d = (unsigned)(*s - 'A' + 10);
        else break;
        if (d >= (unsigned)base || n > (max - d) / (unsigned)base) return 0;
        n = n * (unsigned)base + d;
        s++; digits++;
    }
    while (*s == 'u' || *s == 'U' || *s == 'l' || *s == 'L') s++;
    if (!digits || *s) return 0;
    out->bits = neg ? (GclWideBits)0 - n : n;
    out->uns = !neg && (n >> 127) != 0;
    out->wide = (n >> 64) != 0;
    return 1;
}

static void wide_format(GclWide value, char out[64]) {
    char reverse[48];
    int n = 0;
    int negative = !value.uns && (value.bits >> 127);
    GclWideBits mag = negative ? (GclWideBits)0 - value.bits : value.bits;
    do { reverse[n++] = (char)('0' + mag % 10); mag /= 10; } while (mag);
    int pos = 0;
    if (negative) out[pos++] = '-';
    while (n) out[pos++] = reverse[--n];
    out[pos] = '\0';
}

static int wide_negative(GclWide v) { return !v.uns && (v.bits >> 127); }

static int wide_eval(GclExpr *e, Runner *r, GclWide *out) {
    if (!e) return 0;
    if (e->kind == AST_EXPR_FLOAT) return wide_parse(e->str, out);
    if (e->kind == AST_EXPR_VAR) {
        Var *v = env_find(r->env, e->name);
        if (!v || v->is_string) return 0;
        if (is_wide_type(v->decl_type) && v->str && wide_parse(v->str, out)) {
            out->uns = !strcmp(v->decl_type, "uint128"); out->wide = 1; return 1;
        }
        if (!v->decl_type || (!strstr(v->decl_type, "int") &&
            strcmp(v->decl_type, "long") && strcmp(v->decl_type, "short") &&
            strcmp(v->decl_type, "char"))) return 0;
        if (!isfinite(v->num) || v->num < -9223372036854775808.0 ||
            v->num >= 9223372036854775808.0 || floor(v->num) != v->num) return 0;
        out->bits = (GclWideBits)(__int128)(long long)v->num;
        out->uns = 0; out->wide = 0; return 1;
    }
    if (e->kind == AST_EXPR_ARRAY && e->left && e->left->kind == AST_EXPR_VAR) {
        Var *v = env_find(r->env, e->left->name);
        GclWide idx;
        if (!v || !is_wide_type(v->decl_type) || !v->arr_strs ||
            !wide_eval(e->right, r, &idx) || idx.bits >= (unsigned)v->arr_count) return 0;
        if (!wide_parse(v->arr_strs[(size_t)idx.bits], out)) return 0;
        out->uns = !strcmp(v->decl_type, "uint128"); out->wide = 1; return 1;
    }
    if (e->kind == AST_EXPR_CAST && wide_eval(e->left, r, out)) {
        if (is_wide_type(e->str)) {
            out->uns = !strcmp(e->str, "uint128"); out->wide = 1;
        }
        return 1;
    }
    if (e->kind == AST_EXPR_UNOP) {
        if (!wide_eval(e->right, r, out)) return 0;
        if (e->op == OP_SUB) out->bits = (GclWideBits)0 - out->bits;
        else if (e->op == OP_BITNOT) out->bits = ~out->bits;
        else if (e->op == OP_NOT) { out->bits = !out->bits; out->uns = 0; }
        else if (e->op != OP_ADD) return 0;
        return 1;
    }
    if (e->kind != AST_EXPR_BINOP) return 0;
    GclWide a, b;
    if (!wide_eval(e->left, r, &a) || !wide_eval(e->right, r, &b)) return 0;
    out->wide = a.wide || b.wide;
    out->uns = a.uns || b.uns;
    GclWideBits x = a.bits, y = b.bits;
    int neg_a = !out->uns && wide_negative(a), neg_b = !out->uns && wide_negative(b);
    int less = neg_a != neg_b ? neg_a : x < y;
    switch (e->op) {
        case OP_ADD: out->bits = x + y; break;
        case OP_SUB: out->bits = x - y; break;
        case OP_MUL: out->bits = x * y; break;
        case OP_DIV: case OP_MOD: {
            if (!y) {
                if (!out->wide) return 0;
                runtime_errorcf(GCL_E_SEM_DIV_ZERO, span_of_expr(e), "integer division by zero");
                out->bits = 0; break;
            }
            GclWideBits ax = neg_a ? (GclWideBits)0 - x : x;
            GclWideBits by = neg_b ? (GclWideBits)0 - y : y;
            GclWideBits z = e->op == OP_DIV ? ax / by : ax % by;
            out->bits = (e->op == OP_DIV ? neg_a != neg_b : neg_a) ? (GclWideBits)0 - z : z;
            break;
        }
        case OP_SHL: case OP_SHR:
            if (y >= 128) {
                runtime_errorcf(GCL_E_SEM_RUNTIME, span_of_expr(e), "invalid 128-bit shift");
                out->bits = 0;
            } else if (e->op == OP_SHL) out->bits = x << (unsigned)y;
            else {
                out->bits = x >> (unsigned)y;
                if (neg_a && y) out->bits |= (~(GclWideBits)0) << (128 - (unsigned)y);
            }
            break;
        case OP_BITAND: out->bits = x & y; break;
        case OP_BITOR: out->bits = x | y; break;
        case OP_BITXOR: out->bits = x ^ y; break;
        case OP_EQ: out->bits = x == y; goto boolean;
        case OP_NE: out->bits = x != y; goto boolean;
        case OP_LT: out->bits = less; goto boolean;
        case OP_LE: out->bits = less || x == y; goto boolean;
        case OP_GT: out->bits = !less && x != y; goto boolean;
        case OP_GE: out->bits = !less; goto boolean;
        case OP_AND: out->bits = !!x && !!y; goto boolean;
        case OP_OR: out->bits = !!x || !!y; goto boolean;
        case OP_XOR: out->bits = (!!x) ^ (!!y); goto boolean;
        default: return 0;
    }
    return 1;
boolean:
    out->uns = 0;
    return 1;
}

static void wide_store(Var *v, GclWide w, const char *type) {
    if (!v) return;
    char text[64];
    w.uns = type && !strcmp(type, "uint128");
    wide_format(w, text);
    char *copy = strdup(text);
    if (!copy) return;
    free(v->str); v->str = copy; v->is_string = 0;
    v->num = w.uns ? (double)w.bits :
        (wide_negative(w) ? -(double)((GclWideBits)0 - w.bits) : (double)w.bits);
}

static int wide_print_expr(GclExpr *e, Runner *r, char text[64]) {
    GclWide w;
    if (!wide_eval(e, r, &w) || !w.wide) return 0;
    wide_format(w, text);
    return 1;
}
#else
static int is_wide_type(const char *type) { (void)type; return 0; }
#endif


/* ---------- Host API: modüllerden GCL'e GERİ ÇAĞRI (callback köprüsü) ----------

   Modüllere `const char **argv` gider; bu yüzden bir GCL fonksiyonu C'ye
   geçirilemiyordu ve C işaretçisi alan raylib üyeleri (SetTraceLogCallback,
   SetLoadFileDataCallback, SetAudioStreamCallback, ...) no-op stub'tı. Bu
   blok, modülün ÇAĞRILACAK GCL fonksiyonunun ADINI alıp gerçekten
   çağırabilmesini sağlar (bkz. include/gcl_module.h).

   İŞ PARÇACICI GÜVENLİĞİ: call_gcl YORUMLAYICININ ORTAMINA girer, bu yüzden
   YALNIZCA ANA iş parçacığından çağrılabilir. Ses callback'i ayrı bir iş
   parçacığında koşar; modül orada ASLA call_gcl çağırmaz, örnekleri halka
   tampona yazar, üretimi gcl_modules_tick() (ana iş parçacığı) üzerinden
   bu fonksiyonla yapar. */

static Runner        *g_active_runner = NULL;
static GclHostApi     g_host_api;

/* B2 — özyineleme derinliği koruması. Kullanıcı fonksiyon çağrıları NATIVE C
   yığını üzerinde koşar (call_user_func → exec_block → eval_expr →
   call_user_func); sınır olmadan derin özyineleme STATUS_STACK_OVERFLOW ile
   ÇÖKÜYORDU (exit 0xC00000FD, mesajsız). Sınırda kontrollü hata verilir. */
/* Recursive GCL calls also consume the interpreter's C stack. The
   environment setting may lower the limit, but cannot remove the guard. */
#if defined(__EMSCRIPTEN__)
#define GCL_MAX_CALL_DEPTH_DEFAULT 128
#elif defined(_WIN32)
#define GCL_MAX_CALL_DEPTH_DEFAULT 8192
#else
#define GCL_MAX_CALL_DEPTH_DEFAULT 2048
#endif
static int g_call_depth = 0;
static int g_max_call_depth = 0;
/* The GCL call limit alone cannot protect a smaller native thread stack.
   Keep a reserve for error reporting and unwinding on downward-growing
   native stacks. Browser builds retain their conservative depth limit. */
static uintptr_t g_stack_low = 0, g_stack_high = 0;
static void init_stack_bounds(void) {
    g_stack_low = g_stack_high = 0;
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    pthread_attr_t attr;
    if (pthread_getattr_np(pthread_self(), &attr) == 0) {
        void *base = NULL;
        size_t size = 0;
        if (pthread_attr_getstack(&attr, &base, &size) == 0 && size) {
            g_stack_low = (uintptr_t)base;
            g_stack_high = g_stack_low + size;
        }
        pthread_attr_destroy(&attr);
    }
#elif defined(__APPLE__) && !defined(__EMSCRIPTEN__)
    uintptr_t high = (uintptr_t)pthread_get_stackaddr_np(pthread_self());
    size_t size = pthread_get_stacksize_np(pthread_self());
    if (high >= size) { g_stack_low = high - size; g_stack_high = high; }
#elif defined(_WIN32)
    volatile char marker;
    MEMORY_BASIC_INFORMATION info;
    if (VirtualQuery((const void *)&marker, &info, sizeof(info)) == sizeof(info)) {
        g_stack_low = (uintptr_t)info.AllocationBase;
        g_stack_high = (uintptr_t)info.BaseAddress + info.RegionSize;
    }
#endif
}
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline, no_sanitize_address))
#endif
static int stack_has_room(void) {
#if defined(__GNUC__) || defined(__clang__)
    uintptr_t current = (uintptr_t)__builtin_frame_address(0);
#else
    volatile char marker;
    uintptr_t current = (uintptr_t)&marker;
#endif
    if (!g_stack_low || current < g_stack_low || current > g_stack_high)
        return g_call_depth < 128;
    return current - g_stack_low > 256u * 1024u;
}


static int max_call_depth(void) {
    if (g_max_call_depth > 0) return g_max_call_depth;
    int limit = GCL_MAX_CALL_DEPTH_DEFAULT;
    const char *setting = getenv("GCL_MAX_CALL_DEPTH");
    if (setting && setting[0]) {
        char *end = NULL;
        long value = strtol(setting, &end, 10);
        if (end != setting && *end == '\0' && value > 0 && value < limit)
            limit = (int)value;
    }
    g_max_call_depth = limit;
    return limit;
}

/* B34 - loop iteration limit. A runaway `while (1)` used to abort with a bare
   `return -1`, which a `try` could NEVER catch: the error was unrecoverable by
   design. The guard now reports through the normal error channel (code
   GCL3009), so `try/catch` can handle it, while an UNCAUGHT runaway loop still
   stops the process with a non-zero exit code - exactly the old behaviour.

   The limit is configurable because a long-running program is not a bug: a
   raylib game loop legitimately runs for hours. `GCL_MAX_LOOP_ITERATIONS`
   overrides the default. The counter is per loop ENTRY, not global, so N
   sequential loops may each run the full budget. */
#define GCL_MAX_LOOP_ITERATIONS_DEFAULT 1000000
static int g_max_loop_iterations = 0;   /* 0 = not read yet */
static int max_loop_iterations(void) {
    if (g_max_loop_iterations > 0) return g_max_loop_iterations;
    int v = GCL_MAX_LOOP_ITERATIONS_DEFAULT;
    const char *env = getenv("GCL_MAX_LOOP_ITERATIONS");
    if (env && env[0]) {
        int n = atoi(env);
        if (n > 0) v = n;
    }
    g_max_loop_iterations = v;
    return v;
}

/* call_user_func aşağıda tanımlı; host köprüsü onu burada çağırdığı için
   önden bildirilir (C99 örtük bildirime izin vermez). */
/* TURN 50 - `call_span` is the span of the CALL EXPRESSION, passed down so
   that "unknown function", "wrong number of arguments" and "call depth" point
   at the call the user wrote instead of at nothing. A callback coming FROM a
   native module has no call site in GCL source, so host_call_gcl passes
   span_none(). */
static double call_user_func(Runner *r, FuncDef *fd, GclExpr **args,
                             int arg_count, GclSpan call_span);

static int host_call_gcl(void *host, const char *fn_name, int argc,
                         const GclHostArg *argv, double *ret) {
    if (ret) *ret = 0.0;
    if (!fn_name || !g_active_runner || !host || host != g_host_api.host) return -1;
    FuncDef *fd = find_func(g_active_runner->env, fn_name);
    if (!fd) return -1;

    /* Argümanları AST düğümlerine çevir: call_user_func bağlamayı normal bir
       çağrıdaki gibi yapar (AST_EXPR_STRING → metin parametresi). Düğümler
       YIĞIN üzerindedir; call_user_func bunları yalnızca okur. */
    GclExpr  nodes[16];
    GclExpr *ptrs[16];
    int n = argc;
    if (n < 0) n = 0;
    if (n > 16) n = 16;
    if (n > fd->param_count) n = fd->param_count;   /* fazlası bağlanamaz */
    for (int i = 0; i < n; i++) {
        memset(&nodes[i], 0, sizeof(nodes[i]));
        if (argv[i].is_string) {
            nodes[i].kind = AST_EXPR_STRING;
            nodes[i].str  = (char *)(argv[i].str ? argv[i].str : "");
        } else {
            nodes[i].kind = AST_EXPR_FLOAT;
            nodes[i].num  = argv[i].num;
        }
        ptrs[i] = &nodes[i];
    }
    double v = call_user_func(g_active_runner, fd, ptrs, n, span_none());
    if (ret) *ret = v;
    return 0;
}

/* Tick: modüllerin ERTELENMİŞ işlerini (ses örneği üretimi gibi) ana iş
   parçacığında çalıştırır. Tick içinde native bir çağrı olursa özyinelemeyi
   keser — aksi hâlde tick → GCL → tick kilitlenirdi. */
#define GCL_MAX_TICK_MODULES 16
static GclModuleTickFn g_tick_fns[GCL_MAX_TICK_MODULES];
static int             g_tick_count = 0;

static void gcl_modules_tick(void) {
    static int in_tick = 0;
    if (in_tick) return;
    in_tick = 1;
    for (int i = 0; i < g_tick_count; i++)
        if (g_tick_fns[i]) g_tick_fns[i](&g_host_api);
    in_tick = 0;
}

/* eval_expr forward declaration */
static double eval_expr(GclExpr *e, Runner *r);
/* PLAYER.Camera gibi bir uyeden kopyalanan native struct degiskenleri canli
   kalir: her native modul cagrisindan once bu yardimci onlari tazeler. */
static void refresh_native_aliases(GclEnv *env);

/* Modul sahipli struct tipleri (FPS/Terrain): alanlar modulun LastSlot
   kanalindan gelir. Tanim asagida; call_native_member kullanir. */
typedef struct {
    const char *type;
    const char *module;
    int         count;
} GclNativeSlotMap;
static const GclNativeStruct *lookup_native_struct(const char *type);
static int collect_var_leaves(GclEnv *env, const char *var_name,
                              GclStructValue **leaves, int cap);
static const GclNativeSlotMap *native_slot_map_for_type(const char *type);
static int store_slots_into_var(GclEnv *env, const char *var_name,
                                const char *module, int count);
static void write_back_struct_args(Runner *r, const char *module,
                                   GclExpr **args, int arg_count);
static double call_native_struct_method(GclSpan span, const char *var_name,
                                        const char *member, Runner *r, int *handled);
/* Forward declaration for nested struct init — fill_members_from_init_list is recursive */
static void fill_members_from_init_list(Runner *r, GclStructValue *members, GclExpr *init);

/* Write a value to a struct member — string if it is a string, number if it is a number */
static void set_member_value(GclStructValue *m, GclExpr *item, Runner *r) {
    if (!m || !item) return;
    /* Nested struct init: Vector3 position = { 10, 20, 30 } → apply recursively to sub-members */
    if (item->kind == AST_EXPR_INIT_LIST && m->members) {
        fill_members_from_init_list(r, m->members, item);
        return;
    }
    if (item->kind == AST_EXPR_STRING) {
        if (m->str) free(m->str);
        m->str = strdup(item->str ? item->str : "");
        m->is_string = 1;
        m->num = 0;
    } else if (item->kind == AST_EXPR_VAR) {
        Var *sv = env_find(r->env, item->name);
        if (sv && sv->is_string && sv->str) {
            if (m->str) free(m->str);
            m->str = strdup(sv->str);
            m->is_string = 1;
            m->num = 0;
        } else {
            m->num = truncate_to_declared_type(sv ? sv->num : eval_expr(item, r), m->decl_type);
            m->is_string = 0;
        }
    } else {
        m->num = truncate_to_declared_type(eval_expr(item, r), m->decl_type);
        m->is_string = 0;
    }
}

/* Apply a struct init list to the member list (positional + designated) */
static void fill_members_from_init_list(Runner *r, GclStructValue *members, GclExpr *init) {
    if (!members || !init || init->kind != AST_EXPR_INIT_LIST) return;
    GclStructValue *m = members;
    for (int i = 0; i < init->arg_count; i++) {
        GclExpr *item = init->args[i];
        if (!item) continue;
        if (item->kind == AST_EXPR_ASSIGN && item->left) {
            /* designated: .member = value */
            if (item->left->kind == AST_EXPR_MEMBER && item->left->left) {
                const char *mname = item->left->member_name;
                for (GclStructValue *ms = members; ms; ms = ms->next) {
                    if (ms->name && strcmp(ms->name, mname) == 0) {
                        set_member_value(ms, item->right, r);
                        break;
                    }
                }
            } else if (item->left->kind == AST_EXPR_VAR) {
                /* .member = value → AST_EXPR_VAR + member_name in some cases */
                const char *mname = item->left->name;
                for (GclStructValue *ms = members; ms; ms = ms->next) {
                    if (ms->name && strcmp(ms->name, mname) == 0) {
                        set_member_value(ms, item->right, r);
                        break;
                    }
                }
            }
        } else if (m) {
            /* positional: { val1, val2, ... } */
            set_member_value(m, item, r);
            m = m->next;
        }
    }
}

/* Fill struct init — VAR copy, CALL return, INIT_LIST (positional + designated) */
static void fill_struct_init(Runner *r, const char *var_name, GclExpr *init) {
    Var *v = env_find(r->env, var_name);
    if (!v || !v->members || !init) return;

    if (init->kind == AST_EXPR_INIT_LIST) {
        fill_members_from_init_list(r, v->members, init);
        return;
    }

    /* init is a variable: copy from the same struct (Hello f = e;) */
    if (init->kind == AST_EXPR_VAR) {
        Var *sv = env_find(r->env, init->name);
        if (sv && sv->members) {
            free_struct_members(v->members);
            v->members = clone_struct_members(sv->members);
        }
        return;
    }

    /* init is a function call: return { ... } or return struct */
    if (init->kind == AST_EXPR_CALL) {
        /* when call_expr is evaluated, return_struct/return_init_list gets filled */
        double dummy = eval_expr(init, r);
        (void)dummy;
        if (r->return_struct) {
            free_struct_members(v->members);
            v->members = clone_struct_members(r->return_struct);
            free_struct_members(r->return_struct);
            r->return_struct = NULL;
        } else if (r->return_init_list) {
            fill_members_from_init_list(r, v->members, r->return_init_list);
            r->return_init_list = NULL;
        }
        return;
    }
}

/* `Raylib.Rectangle r = Raylib.Rectangle(x, y, w, h);`

   Modul cagrisi degeri KENDI durumunda tutar (raylib: g_last_rect); degiskene
   bir sey kopyalamaz. Argumanlar bu yuzden alanlara sirayla yazilir — yoksa
   `r` sifirlarla dolu kalir ve `r.width` sessizce 0 okunurdu. Cagri tipin
   KURUCUSU degilse (baska bir fonksiyon/ad) hicbir sey yapilmaz.

   Donus: alanlar doldurulduysa 1. */
static int fill_native_from_constructor(Runner *r, const char *var_name,
                                        const GclNativeStruct *ns, GclExpr *call) {
    if (!r || !ns || !ns->type || !call || call->kind != AST_EXPR_CALL) return 0;
    GclExpr *callee = call->left;
    if (!callee || callee->kind != AST_EXPR_MEMBER || !callee->member_name) return 0;
    if (strcmp(callee->member_name, ns->type) != 0) return 0;
    Var *v = env_find(r->env, var_name);
    if (!v || !v->members) return 0;
    GclStructValue *m = v->members;
    for (int i = 0; i < call->arg_count && m; i++) {
        if (!call->args[i]) continue;
        set_member_value(m, call->args[i], r);
        m = m->next;
    }
    return 1;
}

/* ---------- GCL lib modules (#lib <Name>) ---------- */

/* Forward declaration of eval_expr and call_user_func */
static double eval_expr(GclExpr *e, Runner *r);
static double call_user_func(Runner *r, FuncDef *fd, GclExpr **args,
                             int arg_count, GclSpan call_span);

/* Resolve an AST_EXPR_MEMBER chain: p.addr.city -> the final GclStructValue */
static int eval_array_index(GclExpr *expr, Runner *r, int *index);

/* Some callers probe for a struct value while dispatching arguments. Only
   actual source-level reads and writes request diagnostics. */
static GclStructValue *resolve_member_chain_impl(GclExpr *e, Runner *r, int report) {
    if (!e) return NULL;
    if (e->kind == AST_EXPR_VAR) {
        Var *v = env_find(r->env, e->name);
        if (report && !v)
            runtime_errorcf(GCL_E_SEM_UNKNOWN_VAR, span_of_expr(e),
                            "undefined variable '%s'", e->name);
        else if (report && !v->members)
            runtime_errorcf(GCL_E_SEM_NOT_STRUCT, span_of_expr(e),
                            "'%s' of type '%s' has no struct members", e->name,
                            v->decl_type ? v->decl_type : "unknown");
        return v ? v->members : NULL;
    }
    if (e->kind == AST_EXPR_ARRAY && e->left && e->left->kind == AST_EXPR_VAR) {
        Var *v = env_find(r->env, e->left->name);
        if (!v) {
            if (report) runtime_errorcf(GCL_E_SEM_UNKNOWN_VAR, span_of_expr(e->left),
                                        "undefined variable '%s'", e->left->name);
            return NULL;
        }
        if (!v->arr_members) {
            if (report) runtime_errorcf(GCL_E_SEM_NOT_STRUCT, span_of_expr(e),
                                        "'%s' is not an array of structs", e->left->name);
            return NULL;
        }
        int index;
        if (!eval_array_index(e->right, r, &index)) return NULL;
        if (index < 0 || index >= v->arr_count) {
            if (report) runtime_errorcf(GCL_E_SEM_OUT_OF_BOUNDS, span_of_expr(e),
                                        "array index %d out of bounds for '%s' (size %d)",
                                        index, e->left->name, v->arr_count);
            return NULL;
        }
        return v->arr_members[index];
    }
    if (e->kind == AST_EXPR_MEMBER) {
        GclStructValue *parent = resolve_member_chain_impl(e->left, r, report);
        if (!parent) return NULL;
        GclStructValue *members = parent;
        if (e->left && e->left->kind == AST_EXPR_MEMBER) {
            members = parent->members;
            if (!members) {
                if (report) runtime_errorcf(GCL_E_SEM_NOT_STRUCT, span_of_expr(e),
                                            "member '%s' has no struct members", parent->name);
                return NULL;
            }
        }
        for (GclStructValue *m = members; m; m = m->next)
            if (m->name && strcmp(m->name, e->member_name) == 0) return m;
        if (report) {
            char available[256] = "";
            size_t used = 0;
            for (GclStructValue *m = members; m && used + 4 < sizeof(available); m = m->next) {
                if (!m->name) continue;
                int n = snprintf(available + used, sizeof(available) - used, "%s%s",
                                 used ? ", " : "", m->name);
                if (n < 0 || (size_t)n >= sizeof(available) - used) break;
                used += (size_t)n;
            }
            runtime_errorcf(GCL_E_SEM_UNKNOWN_MEMBER, span_of_expr(e),
                            "unknown struct member '%s' (available: %s)",
                            e->member_name, used ? available : "none");
        }
    }
    return NULL;
}

static GclStructValue *resolve_member_chain(GclExpr *e, Runner *r) {
    return resolve_member_chain_impl(e, r, 0);
}

static GclStructValue *resolve_member_checked(GclExpr *e, Runner *r) {
    return resolve_member_chain_impl(e, r, 1);
}

/* B5 - the TEXT an initializer expression denotes, or NULL when it has none.

   `gcChar`/`char[N]`/2D-char declarations used to accept only a string LITERAL;
   every other spelling of the same string silently became "". Three live misses:
   `gcChar c = f();` (the text a call returns travels in Runner.return_str, not in
   the double `v`), `char buf[N] = s;` (a variable) and
   `char names[N][M] = { s, "x" };` (a variable inside the init list).
   One rule for all of them: a string-valued initializer is a literal, a string
   VARIABLE, or a CALL that left its text in return_str. Anything else - a plain
   number, a vanilla `char`, a struct - returns NULL and the caller keeps its
   numeric behaviour. */
static const char *init_text_value(Runner *r, GclExpr *init) {
    if (!r || !init) return NULL;
    if (init->kind == AST_EXPR_STRING) return init->str ? init->str : "";
    if (init->kind == AST_EXPR_VAR) {
        Var *src = env_find(r->env, init->name);
        if (src && src->is_string && src->str) return src->str;
        return NULL;
    }
    /* The caller has already evaluated the call, so the text it returned is in
       the channel - reading the channel is the only way to see it. */
    if (init->kind == AST_EXPR_CALL) return r->return_str;
    return NULL;
}

/* B5 (2D half) - resolve one ROW of a `char a[N][M] = { ... };` initializer.

   The row gate used to accept only AST_EXPR_STRING entries, so every other
   spelling of the same text fell through to the numeric branch:
   `char names[2][16] = { a, "two" };` stored atof("hello")=0 for `a` and the
   single byte 't' for "two", and `names[0]` printed "" while `names[1]` printed
   "t" instead of "two". An entry is TEXT when it is a literal, a string
   VARIABLE, or a CALL - the same three spellings init_text_value() already
   serves for the 1D case.

   Each entry is evaluated EXACTLY ONCE: a call must not run twice, and its text
   lives in Runner.return_str only until the next call refreshes it, so it is
   read immediately after the call that produced it.

   `vals[i]` always receives the entry's numeric value (0 for a text entry).
   Returns 1 when EVERY entry denotes text - the caller then keeps `texts` as
   the row table; otherwise it keeps `vals` and frees `texts`. */
static int collect_text_row(Runner *r, GclExpr *init, int cnt, double *vals, char **texts) {
    int all_text = cnt > 0;
    for (int ai = 0; ai < cnt; ai++) {
        GclExpr *it = init ? init->args[ai] : NULL;
        const char *t = NULL;
        if (it) {
            if (it->kind == AST_EXPR_CALL) {
                vals[ai] = eval_expr(it, r);
                t = r->return_str;   /* set by call_user_func, NULL for a numeric return */
            } else {
                t = init_text_value(r, it);
                vals[ai] = t ? 0.0 : eval_expr(it, r);
            }
        }
        if (t) texts[ai] = strdup(t);
        else all_text = 0;
    }
    return all_text;
}

/* ---------- TEK KURAL (TUR 22): bir `char` degeri KARAKTERDIR ----------

   `printf`in `{}` yer tutucusu bir degeri STATIK TIPINE gore yazar:

       gcChar / char* / char[N]  ->  metin           ("abc")
       char                      ->  TEK KARAKTER    ('A' -> "A")
       diger her sey             ->  sayi            (65)

   Sayisal baglam (int'e atama, aritmetik, karsilastirma, bitsel islemler)
   HER ZAMAN kodu gorur: `int m = c;` -> 65, `c + 1` -> 66. Kuralin tamami
   budur: char degerleri karakter, sayilar sayidir.

   Eskiden bu kural ARGUMAN DONUSTURUCUSUNE dagitilmisti ve yalnizca BAZI
   dugum turlerinde uygulaniyordu — ayni deger ifade bicimine gore iki farkli
   sey basiyordu:

       `char c`     -> 'A'   (VAR dali)     DOGRU
       `char a[i]`  -> 'b'   (ARRAY dali)   DOGRU
       `s[i]`       -> 'b'   (is_string)    DOGRU
       `pick()`     -> 'Z'   (CALL dali)    DOGRU
       `'A'`        -> 65    (int sabiti)   DOGRU  <-- C'de de `'A'` int'tir
       `(char)65`   -> 65    (else dali)    YANLIS
       `p.letter`   -> 65    (MEMBER dali)  YANLIS

   Donus: 1 = ifadenin STATIK tipi `char` (tek karakter), *code = kodu.
          0 = char DEGIL — cagiran kendi yolundan devam eder. */
static int expr_is_char_value(GclExpr *e, Runner *r, int *code) {
    if (!e) return 0;
    /* Not: `'A'` bir int sabitidir (B29/TUR 22), char DEGILDIR. */
    /* Cast: `(char)65` — hedef tip dogrudan karakterdir. */
    if (e->kind == AST_EXPR_CAST && e->str && strcmp(e->str, "char") == 0) {
        *code = (int)eval_expr(e->left, r);
        return 1;
    }
    /* `char c` — skaler, isaretcisiz, dizi olmayan char degiskeni. */
    if (e->kind == AST_EXPR_VAR) {
        Var *v = env_find(r->env, e->name);
        if (v && !v->is_string && !v->is_pointer && v->array_size == 0 &&
            !v->members && v->decl_type && strcmp(v->decl_type, "char") == 0) {
            *code = (int)v->num;
            return 1;
        }
        return 0;
    }
    /* `p.letter` — tipi `char` olan struct alani (metin alani DEGIL). */
    if (e->kind == AST_EXPR_MEMBER) {
        GclStructValue *mv = resolve_member_chain(e, r);
        if (mv && !mv->is_string && !mv->members &&
            mv->decl_type && strcmp(mv->decl_type, "char") == 0) {
            *code = (int)mv->num;
            return 1;
        }
        return 0;
    }
    return 0;
}

/* Flatten struct members recursively for a native module: the sub-float members
   of a nested struct (Vector3 etc.) are also expanded in order. Camera3D.position → 3 args. */
static void flatten_struct_members(GclStructValue *m, const char **argv,
                                   char (*numbuf)[64], char (*chbuf)[2], int *ac, int cap) {
    for (; m && *ac < cap; m = m->next) {
        if (m->members) {
            flatten_struct_members(m->members, argv, numbuf, chbuf, ac, cap);
        } else if (m->is_string && m->str) {
            argv[*ac] = m->str;
            (*ac)++;
        } else {
            int idx = *ac;
            snprintf(numbuf[idx], sizeof(numbuf[idx]), "%.17g", m->num);
            argv[idx] = numbuf[idx];
            (*ac)++;
        }
    }
}

/* A C-style compound literal such as `(Raylib.Vector3){x, y, z}` is parsed
   as an initializer-list AST, not as a named struct variable. Native modules
   use a flattened scalar ABI, so append each initializer leaf just like the
   corresponding declared struct fields. */
static void flatten_native_init_list(GclExpr *init, Runner *r,
                                     const char **argv, char (*numbuf)[64],
                                     char (*chbuf)[2], int *ac, int cap) {
    if (!init || !r || !argv || !numbuf || !chbuf || !ac || *ac >= cap) return;
    if (init->kind == AST_EXPR_CAST && init->left) {
        flatten_native_init_list(init->left, r, argv, numbuf, chbuf, ac, cap);
        return;
    }
    if (init->kind != AST_EXPR_INIT_LIST) return;
    for (int i = 0; i < init->arg_count && *ac < cap; ++i) {
        GclExpr *item = init->args[i];
        if (!item) continue;
        if (item->kind == AST_EXPR_ASSIGN && item->right) item = item->right;
        if (item->kind == AST_EXPR_INIT_LIST) {
            flatten_native_init_list(item, r, argv, numbuf, chbuf, ac, cap);
            continue;
        }
        int char_code = 0;
        if (expr_is_char_value(item, r, &char_code)) {
            chbuf[*ac][0] = (char)char_code;
            chbuf[*ac][1] = '\0';
            argv[*ac] = chbuf[*ac];
            (*ac)++;
        } else if (item->kind == AST_EXPR_STRING) {
            argv[(*ac)++] = item->str ? item->str : "";
        } else {
            int idx = *ac;
            snprintf(numbuf[idx], sizeof(numbuf[idx]), "%.17g", eval_expr(item, r));
            argv[idx] = numbuf[idx];
            (*ac)++;
        }
    }
}

/* #lib support removed */

/* Find a module */
/* Module names are compared WITHOUT regard to case.
 *
 * A module is named twice: once in the `#native <Name>` line and once as the
 * prefix of every call it is used with — `Name.Member(...)`. The two are
 * written by hand in different places, and nothing stops them from disagreeing.
 * The shipped FPS demo does exactly that: it declares `#native <RaylibSkybox>`
 * and then calls `RaylibSKYBOX.CreateSimpleSkybox()`.
 *
 * On Windows the disagreement is invisible — both the filesystem and the DLL
 * loader are case-insensitive, so `RaylibSKYBOX.dll` resolves to
 * `RaylibSkybox.dll` — and on Linux it is fatal: the file is not found, the
 * module is never loaded, and every call reports "unknown module
 * 'RaylibSKYBOX'" while the .so sits right there in Library/. A script that
 * runs on one platform and dies on the other for a difference of capital
 * letters is not a defensible behaviour.
 *
 * The export SYMBOL was already matched case-insensitively (`gcl_<Name>_
 * get_functions` is lowered before it is looked up), so treating the name
 * itself as exact was the odd one out. */
static int module_name_equals(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a;
        unsigned char cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca != cb) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

static NativeModule *native_find(GclEnv *env, const char *name) {
    for (NativeModule *m = env->modules; m; m = m->next) {
        if (module_name_equals(m->name, name)) return m;
    }
    return NULL;
}

/* Find `<dir>/<name>.<ext>`, taking the first directory entry whose name
   matches without regard to case. Returns 1 and writes the FULL path when it
   finds one.
 *
 * A directory that cannot be read answers 0 — the same answer as "not there" —
 * so the caller simply moves on to the next place to look. The exact spelling
 * is tried with a single access() first, both because it is the common case and
 * because on Windows it is the ONLY case: that filesystem is already
 * case-insensitive, so the scan below would only repeat the same answer. */
static int find_module_in_dir(const char *dir, const char *name,
                              const char *ext, char *out, size_t outsz) {
    char want[1024];
    if (!dir || !dir[0] || !name || !name[0] || !ext || !ext[0]) return 0;

    int wn = snprintf(want, sizeof(want), "%s.%s", name, ext);
    if (wn < 0 || (size_t)wn >= sizeof(want)) return 0;
    int on = snprintf(out, outsz, "%s/%s", dir, want);
    if (on < 0 || (size_t)on >= outsz) return 0;
    if (access(out, 0) == 0) return 1;
#ifdef _WIN32
    return 0;
#else
    {
        DIR *d = opendir(dir);
        struct dirent *ent;
        int found = 0;
        if (!d) return 0;
        while (!found && (ent = readdir(d)) != NULL) {
            if (module_name_equals(ent->d_name, want)) {
                int n = snprintf(out, outsz, "%s/%s", dir, ent->d_name);
                found = n >= 0 && (size_t)n < outsz;
            }
        }
        closedir(d);
        return found;
    }
#endif
}

/* scanf(name) or scanf("format", var...) — safe input, writes to env */
static double do_scanf(Runner *r, GclExpr **args, int arg_count) {
    if (arg_count < 1 || !args[0]) return 0.0;
    GclExpr *var = NULL;
    if (args[0]->kind == AST_EXPR_VAR) {
        /* scanf(name) — single argument: read into the variable */
        var = args[0];
    } else if (args[0]->kind == AST_EXPR_STRING && arg_count >= 2 &&
               args[1] && args[1]->kind == AST_EXPR_VAR) {
        /* scanf("format", var) — format + target variable */
        var = args[1];
    } else {
        return 0.0;
    }
    Var *v = env_find(r->env, var->name);
    if (!v) return 0.0;
    /* vanilla char — single character */
    if (v->decl_type && strcmp(v->decl_type, "char") == 0 && !v->is_pointer && v->array_size == 0) {
        char c;
        if (scanf("%c", &c) == 1) {
            env_set_num(r->env, var->name, (double)c);
            int ch; while ((ch = getchar()) != '\n' && ch != EOF);
        }
        return 1.0;
    }
    /* gcChar / char* / char[N] — fgets */
    if (v->is_string || (v->decl_type && strcmp(v->decl_type, "gcChar") == 0) ||
        v->is_pointer || v->array_size >= 1) {
        int limit = (v->array_size >= 1) ? v->array_size : 1024;
        char buf[1024];
        if (fgets(buf, sizeof(buf), stdin)) {
            size_t len = strlen(buf);
            if (len > 0 && buf[len-1] == '\n') buf[len-1] = '\0';
            if ((int)len >= limit) { buf[limit-1] = '\0'; }
            env_set_str(r->env, var->name, buf);
        }
        return 1.0;
    }
    /* Numeric read: scanf("%lf") reads the number but the trailing '\n'
       stays in the buffer. The next fgets-based string scanf would read it
       as an EMPTY line ("second scanf is not working"). So after the number,
       consume the rest of the line (including the newline) — this way
       consecutive scanf(int) + scanf(gcChar) works correctly. */
    double n;
    if (scanf("%lf", &n) == 1) env_set_num(r->env, var->name, n);
    { int ch; while ((ch = getchar()) != '\n' && ch != EOF) { } }
    return 1.0;
}

static NativeModule *native_load(GclEnv *env, const char *name);
/* Report loader failures once, at the source location of the caller. */
static char g_native_load_error[768];

/* Call a module function: Modul.member(args) */
static double call_native_member(GclSpan call_span, const char *module_name,
                                 const char *member, GclExpr **args,
                                 int arg_count, Runner *r) {
    /* Ertelenmiş callback işlerini (ses üretimi) ana iş parçacığında koştur.
       Modül çağrıları bir oyun döngüsünde her karede olduğu için bu, ses
       tamponunun düzenli beslenmesi için doğal ve yeterli kancadır. */
    gcl_modules_tick();
    /* PLAYER.Camera gibi uyelerden kopyalanan degiskenler, cagri aninda
       kaynagiyla ayni degeri tasimalidir: kopya bir kez alinip donmus olsa da
       her native cagridan once tazelenir. */
    refresh_native_aliases(r->env);
    NativeModule *mod = native_find(r->env, module_name);
    if (!mod) {
        /* If it is a built-in module (Math/Stdio/Embed), load lazily — for bare printf/scanf */
        mod = native_load(r->env, module_name);
    }
    if (!mod) {
        /* `X.method()` where X is a VARIABLE, not a module.
           Saying "unknown module 'CUBE'" here blamed a module that was never
           involved: CUBE is a variable whose type has no slot map, so
           call_native_struct_method() declined and the call fell through to
           this branch (the real fix for that case is the slot-map entry in
           g_native_slot_maps[]). Name the actual mistake so the next such
           failure is diagnosed from the message alone. */
        Var *bv = env_find(r->env, module_name);
        if (bv) {
            runtime_errorcf(GCL_E_SEM_UNKNOWN_MEMBER, call_span,
                            "'%s.%s' is not a module call: '%s' is a variable of type '%s'",
                            module_name, member ? member : "?",
                            module_name,
                            (bv->decl_type && bv->decl_type[0]) ? bv->decl_type : "unknown");
        } else if (g_native_load_error[0]) {
            runtime_errorcf(GCL_E_SEM_NATIVE_LOAD, call_span,
                            "could not load module '%s': %s", module_name, g_native_load_error);
        } else {
            runtime_errorcf(GCL_E_SEM_UNKNOWN_MODULE, call_span,
                            "unknown module '%s'", module_name);
        }
        return 0.0;
    }
    /* Stdio.scanf — real input read, writes to env (same as bare scanf) */
    if (strcmp(module_name, "Stdio") == 0 && strcmp(member, "scanf") == 0) {
        return do_scanf(r, args, arg_count);
    }
    for (int i = 0; i < mod->entry_count; i++) {
        if (strcmp(mod->entries[i].name, member) == 0) {
            /* Convert GclExpr arguments into a string array.
               STRUCT VARIABLE argument: its members are expanded in declaration order.
               E.g. Camera3D camera → BeginMode3D(camera) → 11 args (position.x,y,z,
               target.x,y,z, up.x,y,z, fovy, projection). This is the real bridge from
               the GCL typedef struct system to native modules. */
            const char *argv[256];
            char numbuf[256][64];
            char chbuf[256][2];
            int ac = 0;
            for (int j = 0; j < arg_count && ac < 255; j++) {
                GclExpr *a = args[j];
                if (!a) { argv[ac++] = ""; continue; }
#if defined(__SIZEOF_FLOAT128__)
                if (r->env->has_quad && a->kind != AST_EXPR_VAR && a->kind != AST_EXPR_ARRAY &&
                    quad_print_expr(a, r, numbuf[ac])) {
                    argv[ac] = numbuf[ac]; ac++; continue;
                }
#endif
#if defined(__SIZEOF_INT128__)
                if (a->kind != AST_EXPR_VAR && a->kind != AST_EXPR_ARRAY &&
                    wide_print_expr(a, r, numbuf[ac])) {
                    argv[ac] = numbuf[ac]; ac++; continue;
                }
#endif
                /* `f(void)`: C'nin BOS parametre listesi. `void` bir degisken
                   degil, yer tutucudur; argüman olarak gecirilmez. Dokumante
                   edilen yazim tam olarak budur:
                       Raylib.EndMode3D(void);
                   Bu satir olmadan yer tutucu "undefined variable 'void'"
                   hatasi uretiyordu. */
                if (a->kind == AST_EXPR_VAR && strcmp(a->name, "void") == 0) continue;
                if (a->kind == AST_EXPR_INIT_LIST ||
                    (a->kind == AST_EXPR_CAST && a->left &&
                     a->left->kind == AST_EXPR_INIT_LIST)) {
                    flatten_native_init_list(a, r, argv, numbuf, chbuf, &ac, 255);
                    continue;
                }
                /* TEK KURAL (bkz. expr_is_char_value): char tipli argüman
                   modüle KARAKTER olarak geçer. `'A'`, `(char)65`, `char c`
                   ve `p.letter` ayni sekilde davranir. */
                {
                    int char_code = 0;
                    if (expr_is_char_value(a, r, &char_code)) {
                        int ci = ac;
                        chbuf[ci][0] = (char)char_code;
                        chbuf[ci][1] = '\0';
                        argv[ac++] = chbuf[ci];
                        continue;
                    }
                }
                /* Address-of: &camera → flatten the underlying struct members (UpdateCamera(&camera, ...)) */
                if (a->kind == AST_EXPR_UNOP && a->op == OP_BITAND && a->right) {
                    GclExpr *inner = a->right;
                    if (inner->kind == AST_EXPR_VAR) {
                        Var *v = env_find(r->env, inner->name);
                        if (v && v->members) {
                            flatten_struct_members(v->members, argv, numbuf, chbuf, &ac, 255);
                            continue;
                        }
                    }
                }
                if (a->kind == AST_EXPR_VAR) {
                    Var *v = env_find(r->env, a->name);
                    /* B18: native çağrı argümanında TANIMSIZ değişken eskiden
                       SESSİZCE 0 olarak geçiyordu (eval_expr'in "undefined
                       variable" kontrolü bu yoldan geçmiyordu):
                       printf("{}", undefined_xyz) → "0", uyarı yok. */
                    if (!v) {
                        runtime_errorcf(GCL_E_SEM_UNKNOWN_VAR, span_of_expr(a),
                                        "undefined variable '%s'", a->name);
                        /* B33: inside a `try` body the native call must NOT run at
                           all. Previously this fell through to the `else` branch
                           below, wrote "0" into argv, and `printf("{}", undefined)`
                           printed that "0" BEFORE unwinding started (partial
                           output). In tolerant mode (outside `try`) g_unwinding
                           stays 0, so the legacy behaviour is preserved exactly. */
                        if (g_unwinding) return 0.0;
                    }
                    /* Struct variable → expand its members in declaration order */
                    if (v && v->members) {
                        flatten_struct_members(v->members, argv, numbuf, chbuf, &ac, 255);
                        continue;
                    }
                    if (v && v->is_string) {
                        argv[ac++] = v->str ? v->str : "";
                    } else if (v && v->decl_type && (strcmp(v->decl_type, "uint64") == 0 || is_wide_type(v->decl_type) || is_quad_type(v->decl_type)) && v->str) {
                        argv[ac++] = v->str;
                    } else {
                        /* Not: `char` degiskeni buraya HIC gelmez — dongu
                           basindaki expr_is_char_value() onu zaten KARAKTER
                           olarak alir. Kural TEK yerde yasar. */
                        int idx = ac;
                        snprintf(numbuf[idx], sizeof(numbuf[idx]), "%.17g", v ? v->num : 0.0);
                        argv[ac++] = numbuf[idx];
                    }
                } else if (a->kind == AST_EXPR_ASSIGN && a->right) {
                    /* named/positional assignment argument: use the value on the right side */
                    GclExpr *right = a->right;
                    if (right->kind == AST_EXPR_STRING) {
                        argv[ac++] = right->str ? right->str : "";
                    } else if (right->kind == AST_EXPR_VAR) {
                        Var *rv = env_find(r->env, right->name);
                        if (rv && rv->is_string) {
                            argv[ac++] = rv->str ? rv->str : "";
                        } else {
                            int idx = ac;
                            snprintf(numbuf[idx], sizeof(numbuf[idx]), "%.17g", rv ? rv->num : 0.0);
                            argv[ac++] = numbuf[idx];
                        }
                    } else {
                        int idx = ac;
                        snprintf(numbuf[idx], sizeof(numbuf[idx]), "%.17g", eval_expr(right, r));
                        argv[ac++] = numbuf[idx];
                    }
                    continue;
                } else if (a->kind == AST_EXPR_STRING) {
                    /* String argument: titles like InitWindow(..., "GCL 3D Project")
                       must be passed through correctly. The old code converted this to
                       a number via eval_expr and sent "0" (the window title became "0"). */
                    argv[ac++] = a->str ? a->str : "";
                } else if (a->kind == AST_EXPR_ARRAY) {
                    /* argv[i] — pass as a string; also supports a normal array arr[i]. */
                    if (a->left && a->left->kind == AST_EXPR_VAR &&
                        strcmp(a->left->name, "argv") == 0 && r->env->arg_vals) {
                        int idx = (int)eval_expr(a->right, r);
                        if (idx >= 0 && idx < r->env->arg_count && r->env->arg_vals[idx])
                            argv[ac++] = r->env->arg_vals[idx];
                        else
                            argv[ac++] = "";
                    } else if (a->left && a->left->kind == AST_EXPR_VAR) {
                        Var *arr = env_find(r->env, a->left->name);
                        int idx = (int)eval_expr(a->right, r);
                        if (arr && idx >= 0) {
                            int bounds = arr->arr_count > 0 ? arr->arr_count : arr->array_size;
                            if (bounds <= 0) bounds = (int)(arr->str ? strlen(arr->str) : 0);
                            if (arr->arr_strs && idx < arr->arr_count) {
                                argv[ac++] = arr->arr_strs[idx] ? arr->arr_strs[idx] : "";
                            } else if (arr->arr_vals && idx < arr->arr_count) {
                                if (arr->decl_type && strcmp(arr->decl_type, "char") == 0) {
                                    int ci = ac;
                                    chbuf[ci][0] = (char)(int)arr->arr_vals[idx];
                                    chbuf[ci][1] = '\0';
                                    argv[ac++] = chbuf[ci];
                                } else {
                                    int idx2 = ac;
                                    snprintf(numbuf[idx2], sizeof(numbuf[idx2]), "%.17g", arr->arr_vals[idx]);
                                    argv[ac++] = numbuf[idx2];
                                }
                            } else if (arr->is_string && arr->str && idx < bounds) {
                                int ci = ac;
                                chbuf[ci][0] = arr->str[idx];
                                chbuf[ci][1] = '\0';
                                argv[ac++] = chbuf[ci];
                            } else {
                                int idx2 = ac;
                                snprintf(numbuf[idx2], sizeof(numbuf[idx2]), "%.17g", eval_expr(a, r));
                                argv[ac++] = numbuf[idx2];
                            }
                        } else {
                            int idx2 = ac;
                            snprintf(numbuf[idx2], sizeof(numbuf[idx2]), "%.17g", eval_expr(a, r));
                            argv[ac++] = numbuf[idx2];
                        }
                    } else {
                        int idx2 = ac;
                        snprintf(numbuf[idx2], sizeof(numbuf[idx2]), "%.17g", eval_expr(a, r));
                        argv[ac++] = numbuf[idx2];
                    }
                    continue;
                } else if (a->kind == AST_EXPR_MEMBER) {
                    /* Native module constant: like Raylib.WHITE (without parentheses). */
                    int native_resolved = 0;
                    if (a->left && a->left->kind == AST_EXPR_VAR) {
                        NativeModule *nm = native_find(r->env, a->left->name);
                        if (nm && a->member_name) {
                            for (int k = 0; k < nm->entry_count; k++) {
                                if (strcmp(nm->entries[k].name, a->member_name) == 0) {
                                    int idx = ac;
                                    double nv = native_invoke(span_of_expr(a), nm->name,
                                                              nm->entries[k].name,
                                                              nm->entries[k].fn, 0, NULL);
                                    snprintf(numbuf[idx], sizeof(numbuf[idx]), "%.17g", nv);
                                    argv[ac++] = numbuf[idx];
                                    native_resolved = 1;
                                    break;
                                }
                            }
                        }
                    }
                    if (!native_resolved) {
                        /* struct member fallback (nested supported) */
                        GclStructValue *mv = resolve_member_chain(a, r);
                        if (mv && mv->is_string && mv->str) {
                            argv[ac++] = mv->str;
                        } else if (mv) {
                            int idx = ac;
                            snprintf(numbuf[idx], sizeof(numbuf[idx]), "%.17g", mv->num);
                            argv[ac++] = numbuf[idx];
                        } else {
                            int idx = ac;
                            snprintf(numbuf[idx], sizeof(numbuf[idx]), "%.17g", eval_expr(a, r));
                            argv[ac++] = numbuf[idx];
                        }
                    }
                    continue;
                } else if (a->kind == AST_EXPR_CALL) {
                    /* Bir CAGRI sonucu TURUNU korusun. Eskiden bu arguman genel
                       dala dusuyor ve `%.17g` ile sayiya cevriliyordu:
                       `printf("{}", greet())` (gcChar) → 0,
                       `printf("{}", pick())`  (char)  → 90 yaziyordu. */
                    int idx = ac;
                    double cv = eval_expr(a, r);
                    if (r->return_exact_kind) {
                        snprintf(numbuf[idx], sizeof(numbuf[idx]), "%s", r->return_exact);
                        argv[ac++] = numbuf[idx];
                    } else if (r->return_str) {
                        argv[ac++] = r->return_str;   /* Runner'a ait; kopyalanmaz */
                    } else {
                        FuncDef *cfd = a->name ? find_func(r->env, a->name) : NULL;
                        if (cfd && cfd->return_type && strcmp(cfd->return_type, "char") == 0) {
                            chbuf[idx][0] = (char)(int)cv;
                            chbuf[idx][1] = '\0';
                            argv[ac++] = chbuf[idx];
                        } else {
                            snprintf(numbuf[idx], sizeof(numbuf[idx]), "%.17g", cv);
                            argv[ac++] = numbuf[idx];
                        }
                    }
                } else {
                    /* All other argument kinds (number, binop, etc.) */
                    int idx = ac;
                    snprintf(numbuf[idx], sizeof(numbuf[idx]), "%.17g", eval_expr(a, r));
                    argv[ac++] = numbuf[idx];
                }
            }
            /* B33: if an error was raised while converting the arguments
               (`eval_expr`, unknown member, out-of-bounds array, ...) the native
               call is NOT executed at all. Otherwise it would run with
               half-converted arguments and cause a side effect
               (e.g. `printf("{}", undefined + 1)` used to print "1"). */
            if (g_unwinding) return 0.0;
            return native_invoke(call_span, mod->name, mod->entries[i].name,
                                 mod->entries[i].fn, ac, argv);
        }
    }
    runtime_errorcf(GCL_E_SEM_UNKNOWN_MEMBER, call_span,
                    "unknown member '%s.%s'", module_name, member);
    return 0.0;
}

/* The old code block below was removed (the new extended logic is above) */
#if 0
    for (int i = 0; i < mod->entry_count; i++) {
        if (strcmp(mod->entries[i].name, member) == 0) {
            /* Convert GclExpr arguments into a string array */
            const char *argv[32];
            char numbuf[32][64];
            char chbuf[32][2];
            int ac = arg_count < 32 ? arg_count : 32;
            for (int j = 0; j < ac; j++) {
                GclExpr *a = args[j];
                if (!a) { argv[j] = ""; continue; }
                if (a->kind == AST_EXPR_STRING) {
                    argv[j] = a->str ? a->str : "";
                } else if (a->kind == AST_EXPR_VAR) {
                    Var *v = env_find(r->env, a->name);
                    if (v && v->is_string) argv[j] = v->str ? v->str : "";
                    else if (v && v->decl_type && (strcmp(v->decl_type, "uint64") == 0 || is_wide_type(v->decl_type) || is_quad_type(v->decl_type)) && v->str) {
                        argv[j] = v->str;
                    }
                    else if (v && v->decl_type && strcmp(v->decl_type, "char") == 0 &&
                             v->array_size == 0 && !v->is_pointer && !v->is_string) {
                        /* vanilla char -> tek karakter */
                        chbuf[j][0] = (char)(int)v->num;
                        chbuf[j][1] = '\0';
                        argv[j] = chbuf[j];
                    } else { snprintf(numbuf[j], sizeof(numbuf[j]), "%.17g", v ? v->num : 0.0); argv[j] = numbuf[j]; }
                } else if (a->kind == AST_EXPR_ASSIGN && a->right) {
                    /* named argument: file="file", text="", value=..., type="python" */
                    GclExpr *val = a->right;
                    if (val->kind == AST_EXPR_STRING) argv[j] = val->str ? val->str : "";
                    else if (val->kind == AST_EXPR_VAR) {
                        Var *v = env_find(r->env, val->name);
                        if (v && v->is_string) argv[j] = v->str ? v->str : "";
                        else { snprintf(numbuf[j], sizeof(numbuf[j]), "%.17g", v ? v->num : 0.0); argv[j] = numbuf[j]; }
                    } else {
                        snprintf(numbuf[j], sizeof(numbuf[j]), "%.17g", eval_expr(val, r));
                        argv[j] = numbuf[j];
                    }
                } else if (a->kind == AST_EXPR_MEMBER) {
                    /* Native module constant: like Raylib.WHITE (without parentheses).
                       Search it first as a member of this module — not a struct member! */
                    int native_resolved = 0;
                    if (a->left && a->left->kind == AST_EXPR_VAR) {
                        NativeModule *nm = native_find(r->env, a->left->name);
                        if (nm && a->member_name) {
                            for (int k = 0; k < nm->entry_count; k++) {
                                if (strcmp(nm->entries[k].name, a->member_name) == 0) {
                                    double nv = native_invoke(span_of_expr(a), nm->name,
                                                              nm->entries[k].name,
                                                              nm->entries[k].fn, 0, NULL);
                                    snprintf(numbuf[j], sizeof(numbuf[j]), "%.17g", nv);
                                    argv[j] = numbuf[j];
                                    native_resolved = 1;
                                    break;
                                }
                            }
                        }
                    }
                    if (!native_resolved) {
                        /* struct member fallback (nested destekli) */
                        GclStructValue *mv = resolve_member_chain(a, r);
                        if (mv && mv->is_string && mv->str) {
                            argv[j] = mv->str;
                        } else if (mv) {
                            snprintf(numbuf[j], sizeof(numbuf[j]), "%.17g", mv->num);
                            argv[j] = numbuf[j];
                        } else {
                            snprintf(numbuf[j], sizeof(numbuf[j]), "%.17g", eval_expr(a, r));
                            argv[j] = numbuf[j];
                        }
                    }
                } else if (a->kind == AST_EXPR_ARRAY) {
                    /* argv[i] — pass as a string */
                    if (a->left && a->left->kind == AST_EXPR_VAR &&
                        strcmp(a->left->name, "argv") == 0 && r->env->arg_vals) {
                        int idx = (int)eval_expr(a->right, r);
                        if (idx >= 0 && idx < r->env->arg_count && r->env->arg_vals[idx]) {
                            argv[j] = r->env->arg_vals[idx];
                        } else {
                            argv[j] = "";
                        }
                    } else if (a->left && a->left->kind == AST_EXPR_VAR) {
                        /* Regular array: arr[i] → get the element value */
                        Var *arr = env_find(r->env, a->left->name);
                        int idx = (int)eval_expr(a->right, r);
                        if (arr && idx >= 0) {
                            int bounds = arr->arr_count > 0 ? arr->arr_count : arr->array_size;
                            if (bounds <= 0) bounds = (int)(arr->str ? strlen(arr->str) : 0);
                            if (arr->arr_strs && idx < arr->arr_count) {
                                argv[j] = arr->arr_strs[idx];
                            } else if (arr->arr_vals && idx < arr->arr_count) {
                                /* If declared as char, present as single-char string */
                                if (arr->decl_type && strcmp(arr->decl_type, "char") == 0) {
                                    chbuf[j][0] = (char)(int)arr->arr_vals[idx];
                                    chbuf[j][1] = '\0';
                                    argv[j] = chbuf[j];
                                } else {
                                                /* For unsigned 64/128 types, if arr_strs is available prefer it. */
                                                if (arr->decl_type && (strcmp(arr->decl_type, "uint64") == 0 || strcmp(arr->decl_type, "uint128") == 0) && arr->arr_strs && idx < arr->arr_count) {
                                                    argv[j] = arr->arr_strs[idx];
                                                } else {
                                                    snprintf(numbuf[j], sizeof(numbuf[j]), "%.17g", arr->arr_vals[idx]);
                                                    argv[j] = numbuf[j];
                                                }
                                }
                            } else if (arr->is_string && arr->str) {
                                /* string var with index: return single-character string if in bounds */
                                if (idx >= 0 && idx < bounds && arr->str[idx]) {
                                    chbuf[j][0] = arr->str[idx];
                                    chbuf[j][1] = '\0';
                                    argv[j] = chbuf[j];
                                } else {
                                    argv[j] = "";
                                }
                            } else {
                                snprintf(numbuf[j], sizeof(numbuf[j]), "%.17g", eval_expr(a, r));
                                argv[j] = numbuf[j];
                            }
                        } else {
                            snprintf(numbuf[j], sizeof(numbuf[j]), "%.17g", eval_expr(a, r));
                            argv[j] = numbuf[j];
                        }
                    } else {
                        snprintf(numbuf[j], sizeof(numbuf[j]), "%.17g", eval_expr(a, r));
                        argv[j] = numbuf[j];
                    }
                } else {
                    snprintf(numbuf[j], sizeof(numbuf[j]), "%.17g", eval_expr(a, r));
                    argv[j] = numbuf[j];
                }
            }
            return native_invoke(call_span, mod->name, mod->entries[i].name,
                                 mod->entries[i].fn, ac, argv);
        }
    }
    runtime_errorcf(GCL_RT_CODE_UNKNOWN_MEMBER, "unknown member '%s.%s'", module_name, member);
    return 0.0;
#endif

#ifdef __EMSCRIPTEN__
/* Browser builds link modules into the runtime, sharing one Raylib instance. */
#define GCL_BUILTIN_DECL(name) extern const GclNativeEntry *gcl_##name##_get_functions(int *)
GCL_BUILTIN_DECL(math);
GCL_BUILTIN_DECL(stdio);
#ifdef GCL_BROWSER_GRAPHICS
GCL_BUILTIN_DECL(raylib);
GCL_BUILTIN_DECL(raygui);
GCL_BUILTIN_DECL(raylibfps);
GCL_BUILTIN_DECL(raylibsimplecollision);
GCL_BUILTIN_DECL(raylibsimplemesh);
GCL_BUILTIN_DECL(raylibshader);
GCL_BUILTIN_DECL(raylibsimplelight);
GCL_BUILTIN_DECL(raylibskybox);
GCL_BUILTIN_DECL(raylibfog);
GCL_BUILTIN_DECL(raylibsimplewater);
GCL_BUILTIN_DECL(raylibrender);
GCL_BUILTIN_DECL(voxel);
extern void gcl_module_set_host(const GclHostApi *);
extern void gcl_module_tick(const GclHostApi *);
#endif
#ifdef GCL_BROWSER_BOX3D
GCL_BUILTIN_DECL(box3d);
#endif
#undef GCL_BUILTIN_DECL

static NativeModule *browser_native_load(GclEnv *env, const char *name) {
    static const struct {
        const char *name;
        GclModuleGetFunctions get_functions;
    } modules[] = {
        { "Math", gcl_math_get_functions }, { "Stdio", gcl_stdio_get_functions },
#ifdef GCL_BROWSER_GRAPHICS
        { "Raylib", gcl_raylib_get_functions }, { "Raygui", gcl_raygui_get_functions },
        { "RaylibFPS", gcl_raylibfps_get_functions },
        { "RaylibSimpleCollision", gcl_raylibsimplecollision_get_functions },
        { "RaylibSimpleMesh", gcl_raylibsimplemesh_get_functions },
        { "RaylibShader", gcl_raylibshader_get_functions },
        { "RaylibSimpleLight", gcl_raylibsimplelight_get_functions },
        { "RaylibSkybox", gcl_raylibskybox_get_functions },
        { "RaylibFOG", gcl_raylibfog_get_functions },
        { "RaylibSimpleWater", gcl_raylibsimplewater_get_functions },
        { "RaylibRender", gcl_raylibrender_get_functions },
        { "Voxel", gcl_voxel_get_functions },
#endif
#ifdef GCL_BROWSER_BOX3D
        { "Box3D", gcl_box3d_get_functions },
#endif
    };
    for (size_t i = 0; i < sizeof(modules) / sizeof(modules[0]); ++i) {
        if (!module_name_equals(name, modules[i].name)) continue;
        NativeModule *m = (NativeModule *)calloc(1, sizeof(*m));
        if (!m) return NULL;
        m->name = strdup(modules[i].name);
        if (!m->name) { free(m); return NULL; }
        m->entries = modules[i].get_functions(&m->entry_count);
#ifdef GCL_BROWSER_GRAPHICS
        if (module_name_equals(name, "Raylib")) {
            gcl_module_set_host(&g_host_api);
            if (g_tick_count < GCL_MAX_TICK_MODULES)
                g_tick_fns[g_tick_count++] = gcl_module_tick;
        }
#endif
        m->next = env->modules;
        env->modules = m;
        return m;
    }
    return NULL;
}
#endif

/* Load a module: #native <Name> — in the order exe/Library, base_dir/Library, cwd/Library, PATH */
static NativeModule *native_load(GclEnv *env, const char *name) {
    g_native_load_error[0] = '\0';
    /* Module names are identifiers, never filesystem paths. */
    if (!name || !name[0]) return NULL;
    for (size_t i = 0; name[i]; i++) {
        unsigned char ch = (unsigned char)name[i];
        if (!(ch == '_' || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
              (i > 0 && ch >= '0' && ch <= '9'))) return NULL;
    }
    if (native_find(env, name)) return native_find(env, name);
#ifdef __EMSCRIPTEN__
    return browser_native_load(env, name);
#endif
    char path[4096];
    const char *dll_ext = "dll";
#ifdef _WIN32
    dll_ext = "dll";
#elif defined(__EMSCRIPTEN__)
    dll_ext = "wasm";
#elif defined(__APPLE__)
    dll_ext = "dylib";
#else
    dll_ext = "so";
#endif
    NativeModule *m = (NativeModule *)calloc(1, sizeof(NativeModule));
    if (!m) return NULL;
    m->name = strdup(name);

    /* Find the directory containing the exe (Library/ is under it) */
    char exe_dir[4096] = "";
#ifdef _WIN32
    GetModuleFileNameA(NULL, exe_dir, (DWORD)sizeof(exe_dir));
    char *bs = strrchr(exe_dir, '\\');
    if (bs) *bs = '\0';
    else { char *sl = strrchr(exe_dir, '/'); if (sl) *sl = '\0'; }
#elif defined(__EMSCRIPTEN__)
    snprintf(exe_dir, sizeof(exe_dir), ".");
#elif defined(__APPLE__)
    {
        char executable[4096];
        uint32_t executable_size = (uint32_t)sizeof(executable);
        if (_NSGetExecutablePath(executable, &executable_size) == 0) {
            char resolved[4096];
            const char *path = realpath(executable, resolved) ? resolved : executable;
            snprintf(exe_dir, sizeof(exe_dir), "%s", path);
            char *sl = strrchr(exe_dir, '/');
            if (sl) *sl = '\0';
        }
    }
#else
    {
        ssize_t n = readlink("/proc/self/exe", exe_dir, sizeof(exe_dir) - 1);
        if (n > 0) { exe_dir[n] = '\0'; char *sl = strrchr(exe_dir, '/'); if (sl) *sl = '\0'; }
    }
#endif

    int found = 0;
    /* The four places a module is looked for, in order: beside the executable,
       the project directory, the working directory, and PATH. Each Library
       lookup matches WITHOUT regard to case (see find_module_in_dir), so a
       `#native <RaylibSKYBOX>` line finds `RaylibSkybox.so`: on Linux the
       filesystem would otherwise answer "no such file" for a module sitting
       right there, and the mismatch would be visible on only one platform. */
    /* 1) exe_dir/Library/name.(dll|so) */
    if (exe_dir[0]) {
        char lib_dir[4096];
        int n = snprintf(lib_dir, sizeof(lib_dir), "%s/Library", exe_dir);
        if (n >= 0 && (size_t)n < sizeof(lib_dir))
            found = find_module_in_dir(lib_dir, name, dll_ext, path, sizeof(path));
    }
    /* 2) base_dir/Library/name.(dll|so) */
    if (!found && env->base_dir[0]) {
        char lib_dir[4096];
        int n = snprintf(lib_dir, sizeof(lib_dir), "%s/Library", env->base_dir);
        if (n >= 0 && (size_t)n < sizeof(lib_dir))
            found = find_module_in_dir(lib_dir, name, dll_ext, path, sizeof(path));
    }
    /* 3) cwd/Library/name.(dll|so) */
    if (!found) {
        found = find_module_in_dir("Library", name, dll_ext, path, sizeof(path));
    }
    /* 4) name.(dll|so) — resolved by the loader itself, through PATH */
    if (!found) {
        snprintf(path, sizeof(path), "%s.%s", name, dll_ext);
        if (access(path, 0) != 0) { free(m->name); free(m); return NULL; }
        found = 1;
    }
    if (!found) { free(m->name); free(m); return NULL; }

#ifdef _WIN32
    m->handle = LoadLibraryA(path);
    if (!m->handle) {
        DWORD error = GetLastError();
        snprintf(g_native_load_error, sizeof(g_native_load_error),
                 "LoadLibrary failed (Windows error %lu)", (unsigned long)error);
        free(m->name); free(m); return NULL;
    }
#else
    /* RTLD_GLOBAL is what lets the modules see each other. `Raylib` owns the
       single raylib state and the others ask it for the shader it bound, the
       texture behind a handle, the resolved asset path — all through
       gcl_module_symbol() (see gcl_module.h). Without RTLD_GLOBAL each module
       is loaded into its own namespace and every one of those lookups answers
       NULL, which is exactly how the FPS demo came to load its models from the
       wrong directory on Linux while working on Windows. */
    m->handle = dlopen(path, RTLD_LAZY | RTLD_GLOBAL);
    if (!m->handle) {
        const char *reason = dlerror();
        snprintf(g_native_load_error, sizeof(g_native_load_error),
                 "%s", reason ? reason : "unknown loader error");
        free(m->name); free(m); return NULL;
    }
#endif
    /* Export name: gcl_<name>_get_functions — convert to lowercase */
    char export_name[256];
    snprintf(export_name, sizeof(export_name), "gcl_%s_get_functions", name);
    for (char *p = export_name; *p; p++) {
        if (*p >= 'A' && *p <= 'Z') *p += ('a' - 'A');
    }
#ifdef _WIN32
    GclModuleGetFunctions gf = NULL;
    {
        void *sym2 = (void *)GetProcAddress(m->handle, export_name);
        memcpy(&gf, &sym2, sizeof(gf));
    }
#else
    GclModuleGetFunctions gf = (GclModuleGetFunctions)dlsym(m->handle, export_name);
#endif
    if (!gf) {
        snprintf(g_native_load_error, sizeof(g_native_load_error),
                 "required export '%s' is missing", export_name);
#ifdef _WIN32
        FreeLibrary(m->handle);
#else
        dlclose(m->handle);
#endif
        free(m->name); free(m); return NULL;
    }
    m->entries = gf(&m->entry_count);

    /* Host API'yi modüle ver (varsa). İhraç etmeyen modüller eskisi gibi
       çalışır; bu yüzden ABI geriye uyumludur. */
    {
        GclModuleSetHostFn set_host = NULL;
#ifdef _WIN32
        void *sym = (void *)GetProcAddress(m->handle, "gcl_module_set_host");
        memcpy(&set_host, &sym, sizeof(set_host));
#else
        set_host = (GclModuleSetHostFn)dlsym(m->handle, "gcl_module_set_host");
#endif
        if (set_host) set_host(&g_host_api);
    }
    /* Tick ihraç ediyorsa kaydet: ertelenmiş işler ana iş parçacığında
       (her native çağrıdan önce) burada çalıştırılır. */
    {
        GclModuleTickFn tick = NULL;
#ifdef _WIN32
        void *sym = (void *)GetProcAddress(m->handle, "gcl_module_tick");
        memcpy(&tick, &sym, sizeof(tick));
#else
        tick = (GclModuleTickFn)dlsym(m->handle, "gcl_module_tick");
#endif
        if (tick && g_tick_count < GCL_MAX_TICK_MODULES)
            g_tick_fns[g_tick_count++] = tick;
    }

    m->next = env->modules;
    env->modules = m;
    return m;
}

/* ---------- #extern DLL + #register functions ---------- */

/* Find an extern DLL */
static GclExternDll *extern_dll_find(GclEnv *env, const char *dll_name) {
    for (int i = 0; i < env->extern_dll_count; i++) {
        if (strcmp(env->extern_dlls[i].dll_name, dll_name) == 0) return &env->extern_dlls[i];
    }
    return NULL;
}

/* Load an extern DLL — searched in exe_dir, base_dir, cwd, in order */
static GclExternDll *extern_dll_load(GclEnv *env, const char *name) {
    GclExternDll *d = extern_dll_find(env, name);
    if (d) return d;
    if (env->extern_dll_count >= (int)(sizeof(env->extern_dlls) / sizeof(env->extern_dlls[0]))) return NULL;

    char path[4096];
    char exe_dir[4096] = "";
#ifdef _WIN32
    GetModuleFileNameA(NULL, exe_dir, (DWORD)sizeof(exe_dir));
    char *bs = strrchr(exe_dir, '\\');
    if (bs) *bs = '\0';
    else { char *sl = strrchr(exe_dir, '/'); if (sl) *sl = '\0'; }
#else
    {
        ssize_t n = readlink("/proc/self/exe", exe_dir, sizeof(exe_dir) - 1);
        if (n > 0) { exe_dir[n] = '\0'; char *sl = strrchr(exe_dir, '/'); if (sl) *sl = '\0'; }
    }
#endif

    int found = 0;
    if (exe_dir[0]) { snprintf(path, sizeof(path), "%s/%s", exe_dir, name); if (access(path, 0) == 0) found = 1; }
    if (!found && env->base_dir[0]) { snprintf(path, sizeof(path), "%s/%s", env->base_dir, name); if (access(path, 0) == 0) found = 1; }
    if (!found) { snprintf(path, sizeof(path), "%s", name); if (access(path, 0) != 0) return NULL; }
    if (!found) return NULL;

    GclExternDll *new_d = &env->extern_dlls[env->extern_dll_count];
    memset(new_d, 0, sizeof(*new_d));
    new_d->dll_name = strdup(name);
#ifdef _WIN32
    new_d->handle = (void *)LoadLibraryA(path);
#else
    new_d->handle = dlopen(path, RTLD_LAZY);
#endif
    if (!new_d->handle) { free(new_d->dll_name); memset(new_d, 0, sizeof(*new_d)); return NULL; }
    env->extern_dll_count++;
    return new_d;
}

/* Parse the "ret|func|params" registration string and write it into GclExternReg */
static GclExternType extern_parse_type(const char *s) {
    if (!s) return GCL_EXT_VOID;
    /* Including the parameter name: "int width" → INT, "const char *title" → STRING,
       "char *buf" → STRING, "double x" → DOUBLE, "float f" → INT. */
    if (strstr(s, "char")) return GCL_EXT_STRING;
    if (strstr(s, "int") || strstr(s, "float") || strstr(s, "long")) return GCL_EXT_INT;
    if (strstr(s, "double")) return GCL_EXT_DOUBLE;
    return GCL_EXT_VOID;
}

static void extern_register_parse(GclEnv *env, const char *reg) {
    if (!reg || env->extern_reg_count >= (int)(sizeof(env->extern_regs) / sizeof(env->extern_regs[0]))) return;
    /* format: ret|func|params */
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", reg);
    char *p1 = strchr(buf, '|');
    if (!p1) return;
    *p1 = '\0';
    char *p2 = strchr(p1 + 1, '|');
    if (!p2) return;
    *p2 = '\0';

    GclExternReg *er = &env->extern_regs[env->extern_reg_count];
    memset(er, 0, sizeof(*er));

    er->dll_name = strdup("");  /* for now the DLL name is independent of the register — searched in all extern DLLs */
    er->func_name = strdup(p1 + 1);
    er->ret = extern_parse_type(buf);

    /* params: "int width, int height, const char *title" */
    char *params = p2 + 1;
    er->param_count = 0;
    char *save = NULL;
    char *tok = strtok_r(params, ",", &save);
    while (tok && er->param_count < 8) {
        while (*tok == ' ' || *tok == '\t') tok++;
        /* trim trailing spaces and ')' ';' characters (the last token keeps the closing ");") */
        char *e = tok + strlen(tok) - 1;
        while (e >= tok && (*e == ' ' || *e == '\t' || *e == ')' || *e == ';')) *e-- = '\0';
        /* strip the parameter name: "const char *title" → type "const char *" */
        er->params[er->param_count++] = extern_parse_type(tok);
        tok = strtok_r(NULL, ",", &save);
    }
    env->extern_reg_count++;
}

/* Find an extern function: return fn_ptr if the name matches */
static void *extern_func_find(GclEnv *env, const char *func_name) {
    for (int i = 0; i < env->extern_reg_count; i++) {
        GclExternReg *er = &env->extern_regs[i];
        if (strcmp(er->func_name, func_name) == 0) {
            if (er->fn_ptr) return er->fn_ptr;
            /* if there is no fn_ptr, search all DLLs */
            for (int j = 0; j < env->extern_dll_count; j++) {
                if (!env->extern_dlls[j].handle) continue;
#ifdef _WIN32
                void *sym = (void *)GetProcAddress((HMODULE)env->extern_dlls[j].handle, func_name);
#else
                void *sym = dlsym(env->extern_dlls[j].handle, func_name);
#endif
                if (sym) {
                    er->fn_ptr = sym;
                    return sym;
                }
            }
        }
    }
    return NULL;
}

/* Call an extern C function — performing the type conversions */
static double call_extern_func(GclEnv *env, GclSpan call_span, const char *func_name,
                               GclExpr **args, int arg_count, Runner *r) {
    GclExternReg *er = NULL;
    for (int i = 0; i < env->extern_reg_count; i++) {
        if (strcmp(env->extern_regs[i].func_name, func_name) == 0) { er = &env->extern_regs[i]; break; }
    }
    if (!er) {
        runtime_errorcf(GCL_E_SEM_UNKNOWN_FUNC, call_span,
                        "unknown function '%s'", func_name);
        return 0.0;
    }
    void *fp = er->fn_ptr;
    if (!fp) fp = extern_func_find(env, func_name);
    if (!fp) {
        runtime_errorcf(GCL_E_SEM_UNKNOWN_FUNC, call_span,
                        "cannot resolve external function '%s'", func_name);
        return 0.0;
    }

    /* Convert GCL values to C types and call */
    int n = arg_count < er->param_count ? arg_count : er->param_count;

    /* Basit: en fazla 8 int/double/char* destekle */
    long long a_ll[8];
    double a_dd[8];
    char *a_ss[8];
    for (int i = 0; i < n; i++) {
        GclExpr *a = args[i];
        if (!a) { a_ll[i] = 0; a_dd[i] = 0; a_ss[i] = NULL; continue; }
        switch (er->params[i]) {
            case GCL_EXT_INT:
                a_ll[i] = (long long)eval_expr(a, r);
                break;
            case GCL_EXT_DOUBLE:
                a_dd[i] = eval_expr(a, r);
                break;
            case GCL_EXT_STRING:
                if (a->kind == AST_EXPR_STRING) a_ss[i] = a->str ? a->str : (char *)"";
                else if (a->kind == AST_EXPR_VAR) {
                    Var *v = env_find(env, a->name);
                    a_ss[i] = (v && v->is_string && v->str) ? v->str : (char *)"";
                } else a_ss[i] = (char *)"";
                break;
            default:
                a_ll[i] = 0; a_dd[i] = 0; a_ss[i] = NULL;
        }
    }

    /* ret tipine göre çağır — 0(n) fonksiyonlar:
       Basit ABI: ilk 4 arg register (x86-64 Windows: rcx, rdx, r8, r9) */
    switch (er->ret) {
        case GCL_EXT_VOID: {
            /* void fonksiyonlar: f(a0, a1, ...) — sadece int/double/char* */
            /* x86-64 System V / Windows'da küçük fonksiyonlar için ortak:
               en basit yol: int argümanlar için int, double için double, char* için char* — union yok */
            /* Burada sadece ilk 4 argümanı basitça kullanıyoruz */
            /* f(int,int,char*) örneği: InitWindow(800,600,"title") */
            /* Fonksiyon imzasına göre tek tek call yapmak yerine, tüm tipleri ayrı çağırmak zor.
               Pratik: int ve string için en yaygın kombinasyon:
               - (int,int) → 2 int
               - (int,int,char*) → 2 int + 1 string
               Burada tüm kombinasyonları desteklemek için switch-case — ama çok fazla.
               En basit: ints, doubles, strings dizilerini hazırla ve imzasına göre çağır. */
            /* Sınırlı destek: ilk 4 param int/double/string karışımı — ayrı ayrı */
            /* Aşağıda N parametreli void fonksiyonlar için 8'e kadar kombinasyon:
               Ancak C'de aynı fonksiyon farklı tiplerle çağrılamaz — imza sabittir.
               Bu yüzden imzadaki tipleri kullanarak doğrudan çağırıyoruz. */
            /* Pratik yaklaşım: int,double,string olarak ayrı ayrı 3 varyant */
            switch (er->param_count) {
                case 0: ((void (*)(void))fp)(); break;
                case 1:
                    switch (er->params[0]) {
                        case GCL_EXT_INT: ((void (*)(long long))fp)(a_ll[0]); break;
                        case GCL_EXT_DOUBLE: ((void (*)(double))fp)(a_dd[0]); break;
                        case GCL_EXT_STRING: ((void (*)(char *))fp)(a_ss[0]); break;
                        default: break;
                    }
                    break;
                case 2:
                    if (er->params[0] == GCL_EXT_INT && er->params[1] == GCL_EXT_INT)
                        ((void (*)(long long, long long))fp)(a_ll[0], a_ll[1]);
                    break;
                case 3:
                    if (er->params[0] == GCL_EXT_INT && er->params[1] == GCL_EXT_INT && er->params[2] == GCL_EXT_STRING)
                        ((void (*)(long long, long long, char *))fp)(a_ll[0], a_ll[1], a_ss[2]);
                    break;
                default: break;
            }
            return 0.0;
        }
        case GCL_EXT_INT: {
            if (er->param_count == 0) return (double)((long long (*)(void))fp)();
            if (er->param_count == 1 && er->params[0] == GCL_EXT_INT)
                return (double)((long long (*)(long long))fp)(a_ll[0]);
            return 0.0;
        }
        case GCL_EXT_DOUBLE: {
            if (er->param_count == 1 && er->params[0] == GCL_EXT_DOUBLE)
                return ((double (*)(double))fp)(a_dd[0]);
            return 0.0;
        }
        default: return 0.0;
    }
}

/* ---------- Expression eval ---------- */

static double eval_expr(GclExpr *e, Runner *r);

/* exec_block/exec_stmt ön bildirimi (call_user_func bunları kullanır) */
static int exec_stmt(GclStmt *s, Runner *r);
static int exec_block(GclStmt *blk, Runner *r);

/* Forward declarations for the two body runners. `defers_run_frame` is
   defined before them and needs `run_cleanup_body`; `run_cleanup_body` in
   turn needs `run_nested`. */
static int run_nested(GclStmt *body, Runner *r);
static int run_cleanup_body(GclStmt *body, Runner *r);

/* Kullanıcı fonksiyonunu çağır */
/* B14 — struct argümanını parametreye ÜYE LİSTESİYLE kopyala.
   Eskiden call_user_func yalnızca skaler bağlıyordu; `P v` parametresine
   `a` geçilince üyeler kayboluyor ve `v.id` sessizce 0 dönüyordu. */
static void env_set_members_copy(GclEnv *env, const char *name, Var *src) {
    if (!env || !name) return;
    Var *v = env_find(env, name);
    if (!v) {
        v = (Var *)calloc(1, sizeof(Var));
        if (!v) return;
        if (!(v->name = strdup(name))) {
            free(v);
            runtime_errorf(g_current_stmt_span, "out of memory storing variable '%s'", name);
            return;
        }
        env_link_var(env, v);
    }
    v->is_string = 0;
    if (v->str) { free(v->str); v->str = NULL; }
    v->num = 0;
    if (v->members) free_struct_members(v->members);
    v->members = (src && src->members) ? clone_struct_members(src->members) : NULL;
    if (v->decl_type) { free(v->decl_type); v->decl_type = NULL; }
    if (src && src->decl_type) v->decl_type = strdup(src->decl_type);
}

/* B6 — dizi argümanını parametreye kopyala (değer semantiği).
   `int last(int arr[3]) { return arr[2]; }` + `last(nums)` eskiden 0
   dönüyordu: dizi argümanı eval_expr ile skalerleşiyor (v->num = 0) ve
   parametrede arr_vals hiç oluşmuyordu. */
static void env_set_array_copy(GclEnv *env, const char *name, Var *src) {
    if (!env || !name || !src) return;
    Var *v = env_find(env, name);
    if (!v) {
        v = (Var *)calloc(1, sizeof(Var));
        if (!v) return;
        if (!(v->name = strdup(name))) {
            free(v);
            runtime_errorf(g_current_stmt_span, "out of memory storing variable '%s'", name);
            return;
        }
        env_link_var(env, v);
    }
    v->is_string = 0;
    if (v->str) { free(v->str); v->str = NULL; }
    if (v->members) { free_struct_members(v->members); v->members = NULL; }
    if (v->arr_vals) { free(v->arr_vals); v->arr_vals = NULL; }
    if (v->arr_strs) {
        for (int i = 0; i < v->arr_count; i++) if (v->arr_strs[i]) free(v->arr_strs[i]);
        free(v->arr_strs);
        v->arr_strs = NULL;
    }
    if (v->arr_members) {
        for (int i = 0; i < v->arr_count; i++) if (v->arr_members[i]) free_struct_members(v->arr_members[i]);
        free(v->arr_members);
        v->arr_members = NULL;
    }
    v->arr_count = src->arr_count;
    v->array_size = src->array_size;
    v->array_inner = src->array_inner;
    if (src->arr_vals && src->arr_count > 0) {
        v->arr_vals = (double *)calloc((size_t)src->arr_count, sizeof(double));
        if (v->arr_vals) memcpy(v->arr_vals, src->arr_vals, (size_t)src->arr_count * sizeof(double));
    }
    if (src->arr_strs && src->arr_count > 0) {
        v->arr_strs = (char **)calloc((size_t)src->arr_count, sizeof(char *));
        if (v->arr_strs) {
            for (int i = 0; i < src->arr_count; i++)
                v->arr_strs[i] = src->arr_strs[i] ? strdup(src->arr_strs[i]) : NULL;
        }
    }
    if (src->arr_members && src->arr_count > 0) {
        v->arr_members = (GclStructValue **)calloc((size_t)src->arr_count, sizeof(GclStructValue *));
        if (v->arr_members) {
            for (int i = 0; i < src->arr_count; i++)
                v->arr_members[i] = src->arr_members[i] ? clone_struct_members(src->arr_members[i]) : NULL;
        }
    }
    if (v->decl_type) { free(v->decl_type); v->decl_type = NULL; }
    if (src->decl_type) v->decl_type = strdup(src->decl_type);
}

/* TUR 25 — parametre kaydetme alani artik SABIT BOYUTLU DEGIL.
   Eskiden `Var *saved[32]` + uc paralel dizi vardi ve `saved_count < 32`
   ile sinirlaniyordu: 32'den fazla parametreli bir fonksiyonda 33. ve
   sonraki parametreler HIC kaydedilmiyor, dolayisiyla geri de
   yuklenmiyordu. Sonuc, TUR 23'te duzeltilen B35 ile AYNI sinifta bir
   hataydi (cagiranin degiskeni kalici olarak eziliyordu), yalnizca keyfi
   bir sinirin otesinde. Kaydetme alani artik `fd->param_count` kadar
   ayrilir; `saved_slot` dizisi her parametrenin hangi slota gittigini
   tutar, boylece geri yukleme ARAMA yapmaz (eski kod her parametre icin
   tum slotlari tarayip O(n^2) idi). */
typedef struct {
    Var   *var;        /* cagiranin Var'i (env_set_* onu YERINDE gunceller) */
    double num;        /* ezilmeden ONCEKI sayisal deger */
    int    is_string;  /* ezilmeden ONCEKI tur */
    char  *str;        /* strdup kopyasi — use-after-free onlemi */
    char  *decl_type;
} SavedParam;

static double call_user_func(Runner *r, FuncDef *fd, GclExpr **args,
                             int arg_count, GclSpan call_span) {
    /* B2: derinlik sınırı — aşılırsa çökme yerine kontrollü hata. */
    if (g_call_depth >= max_call_depth() || !stack_has_room()) {
        RuntimeCallFrame attempted = { fd ? fd->name : "?", call_span,
                                       fd ? fd->definition : span_none(), g_call_stack, NULL,
                                       call_span.line > 0 ? GCL_FRAME_CALL : GCL_FRAME_CALLBACK };
        g_call_stack = &attempted;
        if (g_call_depth >= max_call_depth())
            runtime_errorcf(GCL_E_SEM_CALL_DEPTH, call_span,
                            "call depth limit exceeded (%d) in '%s'",
                            max_call_depth(), (fd && fd->name) ? fd->name : "?");
        else
            runtime_errorcf(GCL_E_SEM_CALL_DEPTH, call_span,
                            "native stack space exhausted in '%s' (GCL call depth %d)",
                            (fd && fd->name) ? fd->name : "?", g_call_depth);
        g_call_stack = attempted.previous;
        return 0.0;
    }
    /* B26 — argüman sayısı denetimi. Eskiden yalnızca
       `min(param_count, arg_count)` kadar bağlanıyordu: EKSİK argümanda
       parametre env'de tanımsız kalıp daha sonra kafa karıştırıcı bir
       "undefined variable" üretiyor, FAZLA argüman ise tamamen sessizce
       düşüyordu (GCL_E_SEM_BAD_ARGC hiç üretilmiyordu).
       main() bu yoldan DEĞİL (exec_block ile, argv doğrudan) çağrılır. */
    if (fd && arg_count != fd->param_count) {
        RuntimeCallFrame attempted = { fd->name, call_span, fd->definition, g_call_stack, NULL,
                                       call_span.line > 0 ? GCL_FRAME_CALL : GCL_FRAME_CALLBACK };
        g_call_stack = &attempted;
        runtime_errorcf(GCL_E_SEM_BAD_ARGC, call_span,
                        "'%s' expects %d argument(s), got %d",
                        fd->name ? fd->name : "?", fd->param_count, arg_count);
        g_call_stack = attempted.previous;
        return 0.0;
    }
    g_call_depth++;
    /* Fonksiyon çağrısından ÖNCE var listesinin başını kaydet —
       içeride yeni oluşturulan local (global olmayan) değişkenleri
       fonksiyon çıkışında temizlemek için. */
    Var *orig_head = r->env->vars;
    /* Parametreleri env'e bağla — geçici: eski değerleri sakla ve geri yükle.
       env_set_num, mevcut string değişkenin str alanını free ettiği için
       restore'da dangling pointer okumamak adına str kopyasını sakla. */
    /* TUR 23 — ONCEKI DEGERIN KENDISI de saklanmali. Eskiden yalnizca
       POINTER (`saved[j]`) ve string kopyasi tutuluyordu; `v->num` zaten
       `env_set_num` ile EZILMIS oldugu icin geri yukleme dongusundeki
       `v->num = saved[j]->num` bir KENDINE ATAMA idi ve cagiranin degeri
       kalici olarak bozuluyordu:
           int x = 99;  int h(int x) { return x; }  h(7);
           printf("{}", x);   // 99 olmali, eskiden 7 yaziyordu
       C'de parametre DEGER ile gecer; cagiranin degiskeni degismemelidir.
       TUR 25 — alan artik `fd->param_count` kadar ayrilir (eskiden 32 sabit). */
    int save_cap = fd->param_count > 0 ? fd->param_count : 1;
    SavedParam *saved = (SavedParam *)calloc((size_t)save_cap, sizeof(SavedParam));
    int *saved_slot = (int *)malloc((size_t)save_cap * sizeof(int));
    if (!saved || !saved_slot) {
        free(saved);
        free(saved_slot);
        g_call_depth--;
        runtime_errorf(call_span, "out of memory while saving the parameters of '%s'",
                       fd->name ? fd->name : "?");
        return 0.0;
    }
    for (int i = 0; i < save_cap; i++) saved_slot[i] = -1;
    int saved_count = 0;
    /* Onceki cagridan kalan metin sonucunu temizle: argumanlar
       degerlendirilirken return_str tazelenmelidir (bayat deger okunmasin). */
    if (r->return_str) { free(r->return_str); r->return_str = NULL; }
    for (int i = 0; i < fd->param_count && i < arg_count; i++) {
        const char *pname = fd->params[i].name;
        Var *existing = env_find(r->env, pname);
        if (existing) {
            /* Kaydetme alani `fd->param_count` kadar ve bu dongu de
               param_count ile sinirli — tasma artik YAPISAL olarak
               imkansiz (eskiden 32. parametreden sonrasi sessizce
               kaydedilmiyordu). */
            saved_slot[i] = saved_count;
            saved[saved_count].var = existing;
            saved[saved_count].num = existing->num;   /* degerin KENDISI */
            saved[saved_count].is_string = existing->is_string;
            saved[saved_count].str = existing->str ? strdup(existing->str) : NULL;
            saved[saved_count].decl_type = existing->decl_type ? strdup(existing->decl_type) : NULL;
            saved_count++;
        }
        /* String argümanlar env_set_num ile bağlanırsa AST_EXPR_STRING 0.0
           döndürür ve string değer kaybolur. String ise env_set_str kullan. */
        GclExpr *arg = args[i];
        int exact_bound = 0;
#if defined(__SIZEOF_INT128__)
        GclWide wide_arg;
        int bind_wide = fd->params[i].type && is_wide_type(fd->params[i].type) &&
                        wide_eval(arg, r, &wide_arg);
        if (bind_wide) {
            env_set_num(r->env, pname, 0);
            Var *pv = env_find(r->env, pname);
            if (pv) {
                free(pv->decl_type); pv->decl_type = strdup(fd->params[i].type);
                wide_store(pv, wide_arg, fd->params[i].type);
            }
            exact_bound = 1;
        }
#endif
#if defined(__SIZEOF_FLOAT128__)
        GclQuadValue quad_arg;
        if (!exact_bound && fd->params[i].type && is_quad_type(fd->params[i].type) &&
            quad_eval(arg, r, &quad_arg)) {
            env_set_num(r->env, pname, 0);
            Var *pv = env_find(r->env, pname);
            if (pv) {
                free(pv->decl_type); pv->decl_type = strdup(fd->params[i].type);
                quad_store(pv, quad_arg.value);
            }
            exact_bound = 1;
        }
#endif
        if (exact_bound) {
            /* Already bound without converting through double. */
        } else if (arg && arg->kind == AST_EXPR_STRING) {
            env_set_str(r->env, pname, arg->str ? arg->str : "");
        } else if (arg && arg->kind == AST_EXPR_VAR) {
            Var *av = env_find(r->env, arg->name);
            if (av && av->members) {
                /* B14: struct argümanı — üyeleri kopyala (değer semantiği). */
                env_set_members_copy(r->env, pname, av);
            } else if (av && (av->arr_vals || av->arr_strs || av->arr_members)) {
                /* B6: dizi argümanı — elemanları kopyala. */
                env_set_array_copy(r->env, pname, av);
            } else if (av && av->is_string) {
                env_set_str(r->env, pname, av->str ? av->str : "");
            } else {
                double av_num = eval_expr(arg, r);
                /* Arguman bir CAGRI ise ve metin dondurduyse metni bagla:
                   `f(g())` icinde g()'nin metni kaybolmasin. */
                if (r->return_str) {
                    env_set_str(r->env, pname, r->return_str);
                    free(r->return_str);
                    r->return_str = NULL;
                } else {
                    env_set_num(r->env, pname, av_num);
                }
            }
        } else {
            double av_num = arg ? eval_expr(arg, r) : 0.0;
            if (r->return_str) {
                env_set_str(r->env, pname, r->return_str);
                free(r->return_str);
                r->return_str = NULL;
            } else {
                env_set_num(r->env, pname, av_num);
            }
        }
        /* Parametre TIPINI isaretle: `void show(char x)` icinde `x`'in char
           oldugunu runner ancak boylece bilir. Eskiden tip dusuyordu ve
           `printf("{}", x)` karakter yerine sayisal kodu (81) yaziyordu.
           DIKKAT: yalnizca fonksiyona OZEL (cagiranda olmayan) parametre icin.
           Cagiranin kendi degiskeni varsa onun tipi korunur — geri yukleme
           dongusu `decl_type`i geri koymaz, oraya yazmak cagiranin tipini
           kalici olarak bozardi. */
        if (!existing && i < fd->param_count && fd->params[i].type) {
            Var *pv = env_find(r->env, pname);
            if (pv) {
                if (pv->decl_type) free(pv->decl_type);
                pv->decl_type = strdup(fd->params[i].type);
            }
        }
    }
    Runner sub;
    memcpy(&sub, r, sizeof(sub));
    sub.return_flag = 0;
    sub.return_value = 0;
    sub.break_flag = 0;
    sub.continue_flag = 0;
    /* B31: cagrilan fonksiyon dongu/switch baglamini DEVRALMAZ. */
    sub.loop_depth = 0;
    sub.breakable_depth = 0;
    sub.return_struct = NULL;
    sub.return_init_list = NULL;
    sub.return_str = NULL;
    sub.return_exact_kind = 0;
    sub.return_type = fd->return_type;
    RuntimeCallFrame frame = { fd->name, call_span, fd->definition, g_call_stack, NULL,
                               call_span.line > 0 ? GCL_FRAME_CALL : GCL_FRAME_CALLBACK };
    g_call_stack = &frame;
    if (fd->body && fd->body->kind == STMT_BLOCK) exec_block(fd->body, &sub);
    else if (fd->body) exec_stmt(fd->body, &sub);
    g_call_stack = frame.previous;
    double ret = sub.return_value;
    r->return_exact_kind = sub.return_exact_kind;
    if (sub.return_exact_kind) memcpy(r->return_exact, sub.return_exact, sizeof(r->return_exact));
    if (sub.return_struct) {
        if (r->return_struct) free_struct_members(r->return_struct);
        r->return_struct = clone_struct_members(sub.return_struct);
        free_struct_members(sub.return_struct);
    }
    if (sub.return_init_list) {
        r->return_init_list = sub.return_init_list;
    }
    /* Metin sonucu cagirana tasi (cagiranda bayat deger kalmasin). */
    if (r->return_str) { free(r->return_str); r->return_str = NULL; }
    if (sub.return_str) {
        r->return_str = strdup(sub.return_str);
        free(sub.return_str);
        sub.return_str = NULL;
    }
    /* eski değerleri geri yükle — str kopyası saved_str'den (use-after-free önlemi).
       TUR 25: slot indeksi ile dogrudan; eskiden her parametre icin tum
       slotlar taranirdi ve 32'den sonrasi hic bulunamazdi. */
    for (int i = 0; i < fd->param_count; i++) {
        int slot = saved_slot[i];
        if (slot < 0) continue;              /* bu parametre cagiranda yoktu */
        Var *v = env_find(r->env, fd->params[i].name);
        if (!v) continue;
        /* Kayitli DEGER — `saved[slot].var->num` artik ezilmis degerdir. */
        v->num = saved[slot].num;
        v->is_string = saved[slot].is_string;
        if (v->str) free(v->str);
        v->str = saved[slot].str ? strdup(saved[slot].str) : NULL;
        free(v->decl_type);
        v->decl_type = saved[slot].decl_type ? strdup(saved[slot].decl_type) : NULL;
    }
    for (int i = 0; i < saved_count; i++) {
        free(saved[i].str);
        free(saved[i].decl_type);
    }
    free(saved);
    free(saved_slot);
    /* New locals are prepended; globals survive scope exit. Avoid scanning
       the entire old environment for every new variable on every return. */
    env_scope_exit(r->env, orig_head);
    g_call_depth--;
    return ret;
}

/* B7 — bir ifade STRING değeri üretiyor mu? String literali veya string
   DEĞİŞKENİ ise metni döndürür; değilse NULL. `"abc" == "xyz"` eskiden iki
   taraf da sayısal 0'a indiği için DAİMA 1 (true) veriyordu. */
static const char *expr_string_value(GclExpr *e, Runner *r) {
    if (!e) return NULL;
    if (e->kind == AST_EXPR_STRING) return e->str ? e->str : "";
    if (e->kind == AST_EXPR_VAR) {
        Var *v = env_find(r->env, e->name);
        if (v && v->is_string && v->str) return v->str;
    }
    return NULL;
}

/* Validate before converting: casting NaN, infinity or an out-of-range
   floating value to int has undefined behavior in C. Evaluate once. */
static int eval_array_index(GclExpr *expr, Runner *r, int *index) {
    double value = eval_expr(expr, r);
    if (!isfinite(value) || value < (double)INT_MIN || value > (double)INT_MAX ||
        trunc(value) != value) {
        runtime_errorcf(GCL_E_SEM_INDEX_TYPE, span_of_expr(expr),
                        "array index must be a finite integer in [%d, %d], got %.17g",
                        INT_MIN, INT_MAX, value);
        return 0;
    }
    *index = (int)value;
    return 1;
}

static double eval_expr(GclExpr *e, Runner *r) {
    if (!e) return 0.0;
    switch (e->kind) {
        case AST_EXPR_FLOAT: return e->num;
        /* TUR 22 — `'A'` bir `char` DEGERIDIR; sayisal baglamda degeri KODdur
           (65), tipki `int m = c;` gibi. printf'in `{}` yer tutucusunun onu
           KARAKTER basmasi "tek kural"in parcasi; bkz. expr_is_char_value(). */
        case AST_EXPR_STRING: return 0.0;
        case AST_EXPR_VAR: {
            Var *v = env_find(r->env, e->name);
            if (!v) {
        runtime_errorcf(GCL_E_SEM_UNKNOWN_VAR, span_of_expr(e),
                        "undefined variable '%s'", e->name);
                return 0.0;
            }
            return env_get_num(r->env, e->name);
        }
        /* B9 — `i++` ESKİ değeri, `++i` YENİ değeri verir (C). Yeni değer,
           mevcut atama yolları (VAR / MEMBER / ARRAY lvalue) kullanılarak
           yazılır; böylece struct alanı ve dizi elemanı için de çalışır. */
        case AST_EXPR_POSTINC:
        case AST_EXPR_PREINC: {
#if defined(__SIZEOF_INT128__) || defined(__SIZEOF_FLOAT128__)
            if (e->left && e->left->kind == AST_EXPR_ARRAY && e->left->left &&
                e->left->left->kind == AST_EXPR_VAR) {
                Var *dst = env_find(r->env, e->left->left->name);
                if (dst && !dst->is_const && (is_wide_type(dst->decl_type) || is_quad_type(dst->decl_type))) {
                    double old = eval_expr(e->left, r);
                    GclExpr one = {0}, sum = {0}, assign = {0};
                    one.kind = AST_EXPR_FLOAT; one.num = 1; one.str = (char *)"1";
                    sum.kind = AST_EXPR_BINOP; sum.op = e->op; sum.left = e->left; sum.right = &one;
                    assign.kind = AST_EXPR_ASSIGN; assign.left = e->left; assign.right = &sum;
                    double updated = eval_expr(&assign, r);
                    return e->kind == AST_EXPR_POSTINC ? old : updated;
                }
            }
#endif
            if (e->left && e->left->kind == AST_EXPR_VAR) {
                Var *dst = env_find(r->env, e->left->name);
#if defined(__SIZEOF_INT128__)
                GclWide w;
                if (dst && !dst->is_const && is_wide_type(dst->decl_type) && wide_eval(e->left, r, &w)) {
                    double old = dst->num;
                    w.bits = e->op == OP_ADD ? w.bits + 1 : w.bits - 1;
                    wide_store(dst, w, dst->decl_type);
                    return e->kind == AST_EXPR_POSTINC ? old : dst->num;
                }
#endif
#if defined(__SIZEOF_FLOAT128__)
                GclQuadValue q;
                if (dst && !dst->is_const && is_quad_type(dst->decl_type) && quad_eval(e->left, r, &q)) {
                    double old = dst->num;
                    q.value += e->op == OP_ADD ? 1 : -1;
                    quad_store(dst, q.value);
                    return e->kind == AST_EXPR_POSTINC ? old : dst->num;
                }
#endif
            }
            double old_value = eval_expr(e->left, r);
            double new_value = (e->op == OP_ADD) ? old_value + 1.0 : old_value - 1.0;
            GclExpr literal;
            memset(&literal, 0, sizeof(literal));
            literal.kind = AST_EXPR_FLOAT;
            literal.num  = new_value;
            GclExpr store;
            memset(&store, 0, sizeof(store));
            store.kind  = AST_EXPR_ASSIGN;
            store.left  = e->left;      /* lvalue: değişken / alan / dizi elemanı */
            store.right = &literal;
            eval_expr(&store, r);       /* yan etki: lvalue = yeni değer */
            return (e->kind == AST_EXPR_POSTINC) ? old_value : new_value;
        }
        /* B11 — C-tipi cast: `(int)7.5`. Operand değerlendirilir, sonra hedef
           tipin aralığına kırpılır (truncate_to_declared_type). Eskiden bu
           sözdizimi hiç desteklenmiyordu → "expected ';'". */
        case AST_EXPR_CAST: {
            double v = eval_expr(e->left, r);
            if (!e->str || !e->str[0]) return v;
            return truncate_to_declared_type(v, e->str);
        }
        case AST_EXPR_BINOP: {
#if defined(__SIZEOF_FLOAT128__)
            if (r->env->has_quad) {
                GclQuadValue q;
                if (quad_eval(e, r, &q) && q.quad) return (double)q.value;
            }
#endif
#if defined(__SIZEOF_INT128__)
            GclWide exact;
            int large_literal =
                (e->left && e->left->kind == AST_EXPR_FLOAT && e->left->num >= 18446744073709551616.0) ||
                (e->right && e->right->kind == AST_EXPR_FLOAT && e->right->num >= 18446744073709551616.0);
            if ((r->env->has_wide || large_literal) && wide_eval(e, r, &exact) && exact.wide) {
                return wide_negative(exact) ? -(double)((GclWideBits)0 - exact.bits) : (double)exact.bits;
            }
#endif
            double l = eval_expr(e->left, r);
            double rr = eval_expr(e->right, r);
            switch (e->op) {
                case OP_ADD: return l + rr;
                case OP_SUB: return l - rr;
                case OP_MUL: return l * rr;
                /* B13 — sıfıra bölme/modül eskiden TAMAMEN SESSİZ 0.0 dönüyordu.
                   Artık C semantiğine uygun sonuç (+/-inf, nan) ve bir tanılama
                   (GCL_E_SEM_DIV_ZERO = GCL3008) üretilir. */
                case OP_DIV:
                    if (rr == 0.0) {
                        runtime_errorcf(GCL_E_SEM_DIV_ZERO, span_of_expr(e),
                                        "division by zero");
                        if (l == 0.0) return NAN;              /* 0/0 */
                        return (l > 0.0) ? HUGE_VAL : -HUGE_VAL;
                    }
                    return l / rr;
                case OP_MOD:
                    if (rr == 0.0) {
                        runtime_errorcf(GCL_E_SEM_DIV_ZERO, span_of_expr(e),
                                        "modulo by zero");
                        return NAN;
                    }
                    return fmod(l, rr);
                /* B7: operandlardan biri STRING ise metin karşılaştırması yap. */
                case OP_EQ: case OP_NE: {
                    const char *ls = expr_string_value(e->left, r);
                    const char *rs = expr_string_value(e->right, r);
                    if (ls || rs) {
                        int eq = (ls && rs) ? (strcmp(ls, rs) == 0) : 0;
                        return (double)(e->op == OP_EQ ? eq : !eq);
                    }
                    return (double)(e->op == OP_EQ ? (l == rr) : (l != rr));
                }
                case OP_LT: return l < rr;
                case OP_GT: return l > rr;
                case OP_LE: return l <= rr;
                case OP_GE: return l >= rr;
                case OP_AND: return (l != 0) && (rr != 0);
                case OP_OR: return (l != 0) || (rr != 0);
                case OP_XOR: return (l != 0) ^ (rr != 0);
                case OP_SHL: return (double)((long long)l << (int)rr);
                case OP_SHR: return (double)((long long)l >> (int)rr);
                case OP_BITAND: return (double)((long long)l & (long long)rr);
                case OP_BITOR: return (double)((long long)l | (long long)rr);
                case OP_BITXOR: return (double)((long long)l ^ (long long)rr);
                default: return 0.0;
            }
        }
        case AST_EXPR_UNOP: {
            double v = eval_expr(e->right, r);
            if (e->op == OP_SUB) return -v;
            if (e->op == OP_NOT) return (v == 0.0);   /* ! */
            if (e->op == OP_BITNOT) return (double)(~(long long)v); /* ~ */
            return v;
        }
        case AST_EXPR_ASSIGN: {
            /* Mutability belongs to the root object, including its fields
               and elements. Check before any assignment fast path. */
            GclExpr *root = e->left;
            while (root && (root->kind == AST_EXPR_MEMBER || root->kind == AST_EXPR_ARRAY))
                root = root->left;
            if (root && root->kind == AST_EXPR_VAR) {
                Var *target = env_find(r->env, root->name);
                if (target && target->is_const) {
                    runtime_errorcf(GCL_E_SEM_ASSIGN_CONST, span_of_expr(e->left),
                                    "cannot assign to const '%s'", root->name);
                    return 0.0;
                }
                if (!target && root->line > 0) {
                    runtime_errorcf(GCL_E_SEM_UNKNOWN_VAR, span_of_expr(root),
                                    "undefined assignment target '%s'", root->name);
                    return 0.0;
                }
            }
#if defined(__SIZEOF_FLOAT128__)
            if (e->left && e->left->kind == AST_EXPR_VAR) {
                Var *dst = env_find(r->env, e->left->name);
                GclQuadValue q;
                if (dst && !dst->is_const && is_quad_type(dst->decl_type) && quad_eval(e->right, r, &q)) {
                    quad_store(dst, q.value);
                    return dst->num;
                }
            }
            if (e->left && e->left->kind == AST_EXPR_ARRAY && e->left->left &&
                e->left->left->kind == AST_EXPR_VAR) {
                Var *dst = env_find(r->env, e->left->left->name);
                GclQuadValue q;
                if (dst && !dst->is_const && is_quad_type(dst->decl_type) && dst->arr_strs &&
                    quad_eval(e->right, r, &q)) {
                    double index = eval_expr(e->left->right, r);
                    char text[64];
                    if (index >= 0 && index < dst->arr_count && floor(index) == index && quad_format(q.value, text)) {
                        char *copy = strdup(text);
                        if (copy) { free(dst->arr_strs[(int)index]); dst->arr_strs[(int)index] = copy; }
                        return (double)q.value;
                    }
                }
            }
#endif
#if defined(__SIZEOF_INT128__)
            if (e->left && e->left->kind == AST_EXPR_VAR) {
                Var *dst = env_find(r->env, e->left->name);
                GclWide exact;
                if (dst && !dst->is_const && is_wide_type(dst->decl_type) &&
                    wide_eval(e->right, r, &exact)) {
                    wide_store(dst, exact, dst->decl_type);
                    return dst->num;
                }
            }
            if (e->left && e->left->kind == AST_EXPR_ARRAY && e->left->left &&
                e->left->left->kind == AST_EXPR_VAR) {
                Var *dst = env_find(r->env, e->left->left->name);
                GclWide exact;
                if (dst && !dst->is_const && is_wide_type(dst->decl_type) && dst->arr_strs &&
                    wide_eval(e->right, r, &exact)) {
                    double index = eval_expr(e->left->right, r);
                    if (index >= 0 && index < dst->arr_count && floor(index) == index) {
                        char text[64];
                        exact.uns = !strcmp(dst->decl_type, "uint128");
                        wide_format(exact, text);
                        char *copy = strdup(text);
                        if (copy) { free(dst->arr_strs[(int)index]); dst->arr_strs[(int)index] = copy; }
                        return dst->num;
                    }
                }
            }
#endif
            r->return_exact_kind = 0;
            double v = eval_expr(e->right, r);
            if (g_unwinding || g_native_faulted) return 0.0;
#if defined(__SIZEOF_FLOAT128__) || defined(__SIZEOF_INT128__)
            if (e->right->kind == AST_EXPR_CALL && r->return_exact_kind && e->left &&
                e->left->kind == AST_EXPR_ARRAY && e->left->left && e->left->left->kind == AST_EXPR_VAR) {
                Var *dst = env_find(r->env, e->left->left->name);
                double index = eval_expr(e->left->right, r);
                if (dst && !dst->is_const && dst->arr_strs && index >= 0 &&
                    index < dst->arr_count && floor(index) == index &&
                    ((r->return_exact_kind == 3 && is_quad_type(dst->decl_type)) ||
                     (r->return_exact_kind != 3 && is_wide_type(dst->decl_type)))) {
                    char *copy = strdup(r->return_exact);
                    if (copy) { free(dst->arr_strs[(int)index]); dst->arr_strs[(int)index] = copy; }
                    return v;
                }
            }
#endif
#if defined(__SIZEOF_FLOAT128__)
            if (e->right->kind == AST_EXPR_CALL && r->return_exact_kind == 3 &&
                e->left && e->left->kind == AST_EXPR_VAR) {
                Var *dst = env_find(r->env, e->left->name);
                GclQuad q;
                if (dst && !dst->is_const && is_quad_type(dst->decl_type) && quad_parse(r->return_exact, &q)) {
                    quad_store(dst, q); return dst->num;
                }
            }
#endif
#if defined(__SIZEOF_INT128__)
            if (e->right->kind == AST_EXPR_CALL && (r->return_exact_kind == 1 || r->return_exact_kind == 2) &&
                e->left && e->left->kind == AST_EXPR_VAR) {
                Var *dst = env_find(r->env, e->left->name);
                GclWide w;
                if (dst && !dst->is_const && is_wide_type(dst->decl_type) && wide_parse(r->return_exact, &w)) {
                    wide_store(dst, w, dst->decl_type); return dst->num;
                }
            }
#endif
            if (e->left && e->left->kind == AST_EXPR_VAR) {
                Var *tv = env_find(r->env, e->left->name);
                if (tv && tv->is_const) {
                    /* Hata GLOBAL sayaca gider (bkz. `gcl_runtime_errors` ve
                       Runner'in `memcpy` kopyasi notu): bu `r` bir KOPYA
                       olabilir ve kopyaya yazilan bir bayrak cagirana
                       DONMEZ — bu yuzden Runner'da boyle bir alan TUTULMAZ.
                       `return` yine de sart: const'un degeri KORUNMALI
                       (errors/try_catch_kinds.gcsf). */
                    runtime_errorcf(GCL_E_SEM_ASSIGN_CONST, span_of_expr(e->left),
                                    "cannot assign to const '%s'", e->left->name);
                    return 0.0;
                }
                /* struct atama: student1 = getStudent(); */
                if (r->return_struct) {
                    Var *dst = env_find(r->env, e->left->name);
                    if (dst && dst->members) {
                        free_struct_members(dst->members);
                        dst->members = clone_struct_members(r->return_struct);
                        free_struct_members(r->return_struct);
                        r->return_struct = NULL;
                        return 0.0;
                    }
                }
                if (r->return_init_list) {
                    Var *dst = env_find(r->env, e->left->name);
                    if (dst && dst->members) {
                        fill_members_from_init_list(r, dst->members, r->return_init_list);
                        r->return_init_list = NULL;
                    }
                }
                /* String atama: gcChar/char* var — string değeri yaz */
                if (e->right->kind == AST_EXPR_STRING) {
                    env_set_str(r->env, e->left->name, e->right->str);
                } else if (e->right->kind == AST_EXPR_VAR) {
                    Var *rsv = env_find(r->env, e->right->name);
                    if (rsv && rsv->is_string) {
                        env_set_str(r->env, e->left->name, rsv->str ? rsv->str : "");
                    } else {
                        env_set_num(r->env, e->left->name, v);
                    }
                } else {
                    env_set_num(r->env, e->left->name, v);
                }
            } else if (e->left && e->left->kind == AST_EXPR_MEMBER) {
                /* nested destekli member atama: p.addr.city = "Ankara" */
                GclStructValue *mv = resolve_member_checked(e->left, r);
                if (mv) {
                    /* Nested struct atama: camera.position = (Vector3){...} → compound literal */
                    if (e->right->kind == AST_EXPR_INIT_LIST && mv->members) {
                        fill_members_from_init_list(r, mv->members, e->right);
                    } else if (e->right->kind == AST_EXPR_STRING) {
                        if (mv->str) free(mv->str);
                        mv->str = strdup(e->right->str ? e->right->str : "");
                        mv->is_string = 1;
                        mv->num = 0;
                    } else if (e->right->kind == AST_EXPR_VAR) {
                        Var *rsv = env_find(r->env, e->right->name);
                        if (rsv && rsv->is_string) {
                            if (mv->str) free(mv->str);
                            mv->str = strdup(rsv->str ? rsv->str : "");
                            mv->is_string = 1;
                            mv->num = 0;
                        } else {
                            mv->num = truncate_to_declared_type(v, mv->decl_type);
                            mv->is_string = 0;
                        }
                    } else {
                        mv->num = truncate_to_declared_type(v, mv->decl_type);
                        mv->is_string = 0;
                    }
                }
            } else if (e->left && e->left->kind == AST_EXPR_ARRAY) {
                /* dizi eleman ataması: a[0] = 5; — daha önce no-op'du */
                GclExpr *arr_expr = e->left;
                GclExpr *arr_base = arr_expr->left;
                GclExpr *idx_expr = arr_expr->right;
                if (arr_base && arr_base->kind == AST_EXPR_VAR && idx_expr) {
                    Var *arr = env_find(r->env, arr_base->name);
                    int idx;
                    if (!eval_array_index(idx_expr, r, &idx)) return 0.0;
                    if (arr && !arr->arr_vals && !arr->arr_strs && !arr->arr_members &&
                        !arr->is_string && arr->array_size == 0) {
                        runtime_errorcf(GCL_E_SEM_NOT_INDEXABLE, span_of_expr(arr_expr),
                                        "'%s' of type '%s' cannot be indexed",
                                        arr_base->name, arr->decl_type ? arr->decl_type : "unknown");
                        return 0.0;
                    }
                    if (arr && idx < 0) {
                        /* B12 — negatif index eskiden tamamen sessizdi. */
                        runtime_errorcf(GCL_E_SEM_OUT_OF_BOUNDS, span_of_expr(arr_expr),
                                        "negative array index %d for '%s'",
                                        idx, arr_base->name);
                    } else if (arr && idx >= 0) {
                        int bounds = arr->arr_count > 0 ? arr->arr_count : arr->array_size;
                        if (bounds <= 0) bounds = (int)(arr->str ? strlen(arr->str) : 0);
                        /* B12 — aralik disi YAZMA eskiden SESSIZCE ATILIYORDU
                           (ne hata ne uyari vardi). Artik tanilama uretilir. */
                        if (bounds > 0 && idx >= bounds) {
                            runtime_errorcf(GCL_E_SEM_OUT_OF_BOUNDS, span_of_expr(arr_expr),
                                            "array index %d out of bounds for '%s' (size %d)",
                                            idx, arr_base->name, bounds);
                        } else if (arr->arr_vals && idx < arr->arr_count) {
                            /* String değer verilirse arr_strs'e, sayı verilirse arr_vals'e yaz */
                            if (e->right->kind == AST_EXPR_STRING) {
                                if (!arr->arr_strs) {
                                    arr->arr_strs = (char **)calloc((size_t)arr->arr_count + 1, sizeof(char *));
                                    if (!arr->arr_strs) {
                                        runtime_errorf(span_of_expr(arr_expr), "out of memory allocating array storage");
                                        return 0.0;
                                    }
                                }
                                if (arr->arr_strs[idx]) free(arr->arr_strs[idx]);
                                arr->arr_strs[idx] = strdup(e->right->str ? e->right->str : "");
                            } else {
                                double nv = v;
                                /* elemanı da bildirilen tipin sınırına kırp */
                                arr->arr_vals[idx] = truncate_to_declared_type(nv, arr->decl_type);
                            }
                        } else if (arr->arr_strs && idx < arr->arr_count) {
                            if (arr->arr_strs[idx]) free(arr->arr_strs[idx]);
                            arr->arr_strs[idx] = strdup(e->right->kind == AST_EXPR_STRING ?
                                                        (e->right->str ? e->right->str : "") :
                                                        "");
                        } else if (arr->is_string && arr->str && idx < bounds) {
                            /* char[N] string: tek karakter ata — SADECE karakteri yaz,
                               null-terminator EKLEME. strdup'lanmış tamponu taşırmasın
                               ve mevcut string'i ("Ali") "B" gibi kısaltmasın. */
                            if (e->right->kind == AST_EXPR_STRING && e->right->str && e->right->str[0]) {
                                arr->str[idx] = e->right->str[0];
                            } else {
                                arr->str[idx] = (char)truncate_to_declared_type(v, "char");
                            }
                        }
                    }
                }
            } else if (e->left) {
                /* B32 — atanamayan hedef (rvalue): `5 = 3`, `f(x) = 1`, `a + b = 2`.
                   Eskiden bu ifade TAMAMEN SESSIZDI: sag taraf hesaplaniyor, atama
                   yapilmiyor, hicbir hata da verilmiyordu (exit 0) — kullanici
                   yazim hatasini asla goremiyordu. */
                const char *what = "an expression";
                switch (e->left->kind) {
                    case AST_EXPR_FLOAT:
                    case AST_EXPR_INT:    what = "a number literal"; break;
                    case AST_EXPR_STRING: what = "a string literal"; break;
                    case AST_EXPR_CALL:   what = "a function call"; break;
                    case AST_EXPR_BINOP:  what = "an arithmetic expression"; break;
                    case AST_EXPR_CAST:   what = "a cast expression"; break;
                    case AST_EXPR_UNOP:   what = "a unary expression"; break;
                    default: break;
                }
                runtime_errorf_hint(span_of_expr(e->left),
                                    "the left side of '=' must be a variable, "
                                    "a struct member or an array element",
                                    "cannot assign to %s", what);
            }
            return v;
        }
        case AST_EXPR_CALL: {
            GclExpr *callee = e->left;
            if (callee && callee->kind == AST_EXPR_VAR) {
                const char *fn = callee->name;
                /* Bare printf("{}", ...) — simple_doc.md giriş dilinde Stdio. öneki yok */
                if (strcmp(fn, "printf") == 0) {
                    return call_native_member(span_of_expr(e), "Stdio", "printf",
                                              e->args, e->arg_count, r);
                }
                /* Bare scanf(name) / scanf("format", var) — simple_doc.md giriş dili */
                if (strcmp(fn, "scanf") == 0) {
                    return do_scanf(r, e->args, e->arg_count);
                }
                /* strlen(s) — string/char* uzunluğu */
                if (strcmp(fn, "strlen") == 0 && e->arg_count > 0) {
                    GclExpr *arg = e->args[0];
                    if (arg->kind == AST_EXPR_STRING) return (double)strlen(arg->str ? arg->str : "");
                    if (arg->kind == AST_EXPR_VAR) {
                        Var *v = env_find(r->env, arg->name);
                        if (v && v->is_string && v->str) return (double)strlen(v->str);
                    }
                    return 0.0;
                }
                /* sizeof(expr) — boyut (string: uzunluk, sayı: 8, dizi: eleman sayısı) */
                if (strcmp(fn, "sizeof") == 0 && e->arg_count > 0) {
                    GclExpr *arg = e->args[0];
                    /* sizeof(argv) — tüm argv pointer dizisi */
                    if (arg->kind == AST_EXPR_VAR && strcmp(arg->name, "argv") == 0)
                        return (double)(r->env->arg_count * (int)sizeof(char *));
                    /* sizeof(argv[0]) — tek pointer */
                    if (arg->kind == AST_EXPR_ARRAY &&
                        arg->left && arg->left->kind == AST_EXPR_VAR &&
                        strcmp(arg->left->name, "argv") == 0)
                        return (double)sizeof(char *);
                    /* Arrays report byte sizes, including fixed-size char arrays.
                       A row of char a[N][M] occupies M bytes. */
                    if (arg->kind == AST_EXPR_VAR) {
                        Var *v = env_find(r->env, arg->name);
                        if (v) {
                            int width = decl_type_size(v->decl_type);
                            if (v->is_pointer) return (double)sizeof(char *);
                            if (v->array_size > 0 && width > 0)
                                return (double)v->array_size * width *
                                       (v->array_inner > 0 ? v->array_inner : 1);
                            if (v->array_size == -1 && v->is_string && v->str)
                                return (double)(strlen(v->str) + 1);
                            if (width > 0) return width;
                            /* Struct arrays retain their element-count convention
                               until a complete struct layout is available. */
                            if (v->arr_members && v->arr_count > 0) return v->arr_count;
                            if (v->is_string && v->str) return (double)(strlen(v->str) + 1);
                        } else {
                            int width = decl_type_size(arg->name);
                            if (width > 0) return width;
                        }
                    }
                    if (arg->kind == AST_EXPR_ARRAY && arg->left &&
                        arg->left->kind == AST_EXPR_VAR) {
                        Var *v = env_find(r->env, arg->left->name);
                        if (v) {
                            int width = decl_type_size(v->decl_type);
                            if (width > 0) return (double)width *
                                (v->array_inner > 0 ? v->array_inner : 1);
                            if (v->arr_members) return 1;
                        }
                    }
                    if (arg->kind == AST_EXPR_STRING) return (double)(strlen(arg->str ? arg->str : "") + 1);
                    return 8.0; /* double varsayımı */
                }
                /* kullanıcı fonksiyonu */
                FuncDef *fd = find_func(r->env, fn);
                if (fd) {
                    return call_user_func(r, fd, e->args, e->arg_count, span_of_expr(e));
                }
                /* #extern + #register ile kayıtlı C fonksiyonu */
                return call_extern_func(r->env, span_of_expr(e), fn, e->args, e->arg_count, r);
            }
            /* modül member çağrısı: Math.fn(...), Stdio.fn(...), Embed.fn(...) */
            if (callee && callee->kind == AST_EXPR_MEMBER) {
                GclExpr *base = callee->left;
                /* Generated UI modules expose name.ui.start() and name.ui.end().
                   Their bodies remain ordinary GCL functions. */
                if (base && base->kind == AST_EXPR_MEMBER && base->member_name &&
                    strcmp(base->member_name, "ui") == 0 && base->left &&
                    base->left->kind == AST_EXPR_VAR && callee->member_name &&
                    (!strcmp(callee->member_name, "start") || !strcmp(callee->member_name, "end"))) {
                    char function_name[128];
                    int n = snprintf(function_name, sizeof(function_name), "%s_ui_%s",
                                     base->left->name, callee->member_name);
                    FuncDef *fd = n > 0 && (size_t)n < sizeof(function_name)
                                      ? find_func(r->env, function_name) : NULL;
                    if (!fd) {
                        runtime_errorf(span_of_expr(e), "UI '%s' is not loaded; add #native <%s>",
                                       base->left->name, base->left->name);
                        return 0.0;
                    }
                    return call_user_func(r, fd, e->args, e->arg_count, span_of_expr(e));
                }
                if (base && base->kind == AST_EXPR_VAR) {
                    /* Modul sahipli struct uzerinde metot cagrisi (PLAYER.Move(),
                       Terrain.Draw()): once LastSlot tasiyici modul denenir.
                       Oyle bir tip degilse normal modul yolu isler. */
                    int handled = 0;
                    double method_result = call_native_struct_method(span_of_expr(e), base->name,
                                                                     callee->member_name, r,
                                                                     &handled);
                    if (handled) return method_result;
                    /* #lib/.gclib feature removed — always dispatch to native modules */
                    double call_result = call_native_member(span_of_expr(e), base->name,
                                                            callee->member_name, e->args,
                                                            e->arg_count, r);
                    /* Struct-var argümanlar yerinde güncellenir:
                       RaylibSimpleCollision.TerrainCollision(PLAYER, Terrain)
                       PLAYER'in konumunu yazar. */
                    write_back_struct_args(r, base->name, e->args, e->arg_count);
                    return call_result;
                }
            }
            return 0.0;
        }
        case AST_EXPR_MEMBER: {
            /* Native modül sabiti: Raylib.RED, Raylib.RAYWHITE gibi (parantezsiz) */
            if (e->left && e->left->kind == AST_EXPR_VAR && native_find(r->env, e->left->name)) {
                return call_native_member(span_of_expr(e), e->left->name,
                                          e->member_name, NULL, 0, r);
            }
            /* Struct member oku (nested destekli) */
            GclStructValue *mv = resolve_member_checked(e, r);
            if (mv) {
                if (mv->is_string && mv->str) return atof(mv->str);
                return mv->num;
            }
            return 0.0;
        }
        case AST_EXPR_ARRAY: {
            int idx;
            if (!eval_array_index(e->right, r, &idx)) return 0.0;
            if (e->left && e->left->kind == AST_EXPR_VAR &&
                strcmp(e->left->name, "argv") == 0 && r->env->arg_vals) {
                /* argv[i] — sayısal bağlamda string ise 0, index döndür */
                if (idx >= 0 && idx < r->env->arg_count && r->env->arg_vals[idx])
                    return atof(r->env->arg_vals[idx]);
                runtime_errorcf(GCL_E_SEM_OUT_OF_BOUNDS, span_of_expr(e),
                                "argv index %d out of bounds (size %d)", idx, r->env->arg_count);
                return 0.0;
            } else if (e->left && e->left->kind == AST_EXPR_VAR) {
                /* Normal sayısal dizi: arr[i] → eleman değerini döndür.
                   Daha önce yalnızca argv destekleniyordu; int8 a[2]={...} gibi
                   diziler expression bağlamında hep 0 dönüyordu. */
                Var *arr = env_find(r->env, e->left->name);
                if (!arr) {
                    runtime_errorcf(GCL_E_SEM_UNKNOWN_VAR, span_of_expr(e->left),
                                    "undefined variable '%s'", e->left->name);
                    return 0.0;
                }
                if (!arr->arr_vals && !arr->arr_strs && !arr->arr_members &&
                    !arr->is_string && arr->array_size == 0) {
                    runtime_errorcf(GCL_E_SEM_NOT_INDEXABLE, span_of_expr(e),
                                    "'%s' of type '%s' cannot be indexed",
                                    e->left->name, arr->decl_type ? arr->decl_type : "unknown");
                    return 0.0;
                }
                if (arr && idx < 0) {
                    /* B12 — negatif index sessizdi (0.0 donerdi). */
                    runtime_errorcf(GCL_E_SEM_OUT_OF_BOUNDS, span_of_expr(e),
                                    "negative array index %d for '%s'",
                                    idx, e->left->name);
                } else if (arr && idx >= 0) {
                    int bounds = arr->arr_count > 0 ? arr->arr_count : arr->array_size;
                    if (bounds <= 0) bounds = (int)(arr->str ? strlen(arr->str) : 0);
                    /* B12 — aralik disi OKUMA eskiden tamamen sessizdi (0.0).
                       GCL_E_SEM_OUT_OF_BOUNDS tanilamasi uretilsin. */
                    if (bounds > 0 && idx >= bounds) {
                        runtime_errorcf(GCL_E_SEM_OUT_OF_BOUNDS, span_of_expr(e),
                                        "array index %d out of bounds for '%s' (size %d)",
                                        idx, e->left->name, bounds);
                        return 0.0;
                    }
                    if (arr->arr_vals && idx < arr->arr_count)
                        return arr->arr_vals[idx];
                    if (arr->arr_strs && idx < arr->arr_count)
                        return atof(arr->arr_strs[idx] ? arr->arr_strs[idx] : "0");
                    if (arr->is_string && arr->str && idx < bounds)
                        return (double)(unsigned char)arr->str[idx];
                }
            }
            return 0.0;
        }
        default:
            return 0.0;
    }
}

/* ---------- Slot -> struct degiskeni koprusu ----------------------------

   raylib'de struct donduren cagrilar (GetMousePosition, GetWindowScaleDPI,
   MeasureTextEx, GetWorldToScreen, ...) sonucu modulun g_last_* slotuna yazar
   ve 0.0 dondurur: modul ABI'si tek bir double tasir. Modul bu degerleri
   LastV2X, LastRectW, LastCamPosX gibi uyelerle parca parca yayinlar.

   Eskiden `Raylib.Vector2 m = Raylib.GetMousePosition();` SESSIZCE (0,0)
   veriyordu: bildirim baslaticisi bir cagri oldugunda yorumlayici yalnizca
   kurucu bicimini (`Raylib.Vector2(a,b)`) biliyordu; slotu degiskene
   kopyalayan hicbir yol yoktu (hata yok, yanlis deger var). Asagidaki tablo
   her native struct tipinin DUZLESMIS skaler alanlarini sirayla okuyan
   Last* uye adlarini tutar; modul cagrisindan sonra bunlar modulden cagrilip
   degiskenin alanlarina yazilir. Sira, flatten_struct_members ile AYNIDIR. */

typedef struct {
    const char *type;
    const char *const *accessors;
    int count;
} NativeLastMap;

static const char *const last_vec2[]  = {"LastV2X","LastV2Y"};
static const char *const last_vec3[]  = {"LastV3X","LastV3Y","LastV3Z"};
static const char *const last_vec4[]  = {"LastV4X","LastV4Y","LastV4Z","LastV4W"};
static const char *const last_rect[]  = {"LastRectX","LastRectY","LastRectW","LastRectH"};
static const char *const last_cam[]   = {
    "LastCamPosX","LastCamPosY","LastCamPosZ",
    "LastCamTargetX","LastCamTargetY","LastCamTargetZ",
    "LastCamUpX","LastCamUpY","LastCamUpZ",
    "LastCamFovy","LastCamProjection"
};
static const char *const last_cam2d[] = {
    "LastCam2DOffsetX","LastCam2DOffsetY",
    "LastCam2DTargetX","LastCam2DTargetY",
    "LastCam2DRotation","LastCam2DZoom"
};
static const char *const last_ray[]   = {
    "LastRayX","LastRayY","LastRayZ","LastRayDirX","LastRayDirY","LastRayDirZ"
};
static const char *const last_raycol[] = {
    "LastRayColHit","LastRayColDistance",
    "LastRayColPX","LastRayColPY","LastRayColPZ",
    "LastRayColNX","LastRayColNY","LastRayColNZ"
};
static const char *const last_bbox[]  = {
    "LastBoxMinX","LastBoxMinY","LastBoxMinZ","LastBoxMaxX","LastBoxMaxY","LastBoxMaxZ"
};
static const char *const last_quat[]  = {"LastQuatX","LastQuatY","LastQuatZ","LastQuatW"};
static const char *const last_xform[] = {
    "LastTransformTX","LastTransformTY","LastTransformTZ",
    "LastTransformRX","LastTransformRY","LastTransformRZ",
    "LastTransformSX","LastTransformSY","LastTransformSZ"
};
static const char *const last_npatch[] = {
    "LastNPatchX","LastNPatchY","LastNPatchW","LastNPatchH",
    "LastNPatchLeft","LastNPatchTop","LastNPatchRight","LastNPatchBottom","LastNPatchLayout"
};
static const char *const last_glyph[] = {
    "LastGlyphValue","LastGlyphOffsetX","LastGlyphOffsetY","LastGlyphAdvanceX",
    "LastGlyphImgWidth","LastGlyphImgHeight"
};
static const char *const last_aevent[] = {
    "LastAEventFrame","LastAEventType","LastAEventP0","LastAEventP1","LastAEventP2","LastAEventP3"
};
/* Modul sahipli tipler (RaylibShader/RaylibSimpleLight). Bunlarin degerleri
   raylib'in g_last_* yuvalarinda degil, modulun kendi durumundadir; bu yuzden
   erisimciler raylib'in Last* adlari yerine modulun KENDI uye adlaridir
   (RaylibShader: Handle; RaylibSimpleLight: Handle + RotX/RotY/RotZ).
   Sira, gcl_native_types.c'deki alan listesinin SKALER YAPRAK sirasidir. */
static const char *const last_simpleshader[] = { "Handle" };
static const char *const last_sunlight[] = {
    "Handle", "PosX", "PosY", "PosZ", "RotX", "RotY", "RotZ", "Sun"
};
/* RaylibFOG.FOG: mesafe sisi. Raylib'in Last* adlari DEGIL, modulun KENDI
   erisimci adlari kullanilir — degerler g_last_* yuvalarinda degil modulun
   kendi durumundadir (bkz. Modules/gcl_fog.c). Sira,
   gcl_native_types.c'deki `f_fog` alan listesinin SKALER YAPRAK sirasidir ve
   sayi 12'dir; ucu de (tip tablosu, bu tablo, slot map) AYNI olmak zorundadir. */
static const char *const last_fog[] = {
    "Handle", "Color", "Density", "Start", "End", "Mode",
    "Enabled", "Height", "Falloff", "Alpha", "Noise", "HeightFog"
};
/* RaylibSKYBOX.Skybox: ayni sekilde MODUL SAHIPLI bir tip. Erisimci adlari
   modulun KENDI uye adlaridir (bkz. Modules/gcl_skybox.c) ve sira, tipin
   gcl_native_types.c'deki skaler yaprak sirasidir. */
static const char *const last_skybox[] = {
    "Handle", "DailyCycle", "Time", "DayLength",
    "CloudAmount", "CloudSpeed", "StarAmount", "SunSize", "SunBrightness",
    "CloudON"
};
/* RaylibSimpleWater.Water: modul sahipli tip. Alanlarin SKALER YAPRAK sirasi
   gcl_native_types.c'deki `f_water` ile AYNI olmak zorundadir: Color, Handle,
   sonra Position/Rotate/Scale'in her biri AYRI x/y/z yapragi olarak acilir
   (3x3 = 9 yaprak), ardindan su parametreleri. Ic ice alanlarin adlari
   NOKTASIZDIR ("PosX", "Rotate.x" degil) â€” bkz. last_sunlight[] yukarida.
   Toplam 19 yaprak; sayac g_native_slot_maps[] ile de ayni olmalidir.

   Bu tip YALNIZCA SUYU TANIMLAR: yuzme esigi, kapsul olcusu ya da "yuzuyor
   sayilma" karari BURADA YASAMAZ. Boyle bir esik tutmak, ekranin "yuzuyorum"
   dedigi an ile fizigin yuzdugu ani birbirinden ayirirdi; karar tek bir
   yerde, oyuncunun kendi modulunde verilir (bkz. Modules/gcl_raylib_fps.c).
   Modulun WATER_SLOT_COUNT'u ve gcl_native_types.c'deki f_water[] ile
   BIREBIR ayni olmak zorundadir. */
static const char *const last_water[] = {
    "Color", "Handle",
    "PosX", "PosY", "PosZ",
    "RotX", "RotY", "RotZ",
    "ScaleX", "ScaleY", "ScaleZ",
    "Alpha", "Reflection", "Refraction", "Fresnel",
    "WaveStrength", "WaveSpeed", "WaveScale", "Foam"
};

static const NativeLastMap g_native_last_maps[] = {
    { "Vector2",         last_vec2,   (int)(sizeof(last_vec2)   / sizeof(last_vec2[0]))   },
    { "Vector3",         last_vec3,   (int)(sizeof(last_vec3)   / sizeof(last_vec3[0]))   },
    { "Vector4",         last_vec4,   (int)(sizeof(last_vec4)   / sizeof(last_vec4[0]))   },
    { "Rectangle",       last_rect,   (int)(sizeof(last_rect)   / sizeof(last_rect[0]))   },
    { "Camera",          last_cam,    (int)(sizeof(last_cam)    / sizeof(last_cam[0]))    },
    { "Camera3D",        last_cam,    (int)(sizeof(last_cam)    / sizeof(last_cam[0]))    },
    { "Camera2D",        last_cam2d,  (int)(sizeof(last_cam2d)  / sizeof(last_cam2d[0]))  },
    { "Ray",             last_ray,    (int)(sizeof(last_ray)    / sizeof(last_ray[0]))    },
    { "RayCollision",    last_raycol, (int)(sizeof(last_raycol) / sizeof(last_raycol[0])) },
    { "BoundingBox",     last_bbox,   (int)(sizeof(last_bbox)   / sizeof(last_bbox[0]))   },
    { "Quaternion",      last_quat,   (int)(sizeof(last_quat)   / sizeof(last_quat[0]))   },
    { "Transform",       last_xform,  (int)(sizeof(last_xform)  / sizeof(last_xform[0]))  },
    { "NPatchInfo",      last_npatch, (int)(sizeof(last_npatch) / sizeof(last_npatch[0])) },
    { "GlyphInfo",       last_glyph,  (int)(sizeof(last_glyph)  / sizeof(last_glyph[0]))  },
    { "AutomationEvent", last_aevent, (int)(sizeof(last_aevent) / sizeof(last_aevent[0])) },
    { "SimpleShader",    last_simpleshader, (int)(sizeof(last_simpleshader) / sizeof(last_simpleshader[0])) },
    { "SunLight",        last_sunlight,     (int)(sizeof(last_sunlight)     / sizeof(last_sunlight[0]))     },
    /* PointLight, SunLight ile AYNI yapraklari paylasir (bkz.
       gcl_native_types.c: f_sunlight). Modul iki isik turunu tek struct'la
       temsil eder; erisimci adlari ve sira degismez. */
    { "PointLight",      last_sunlight,     (int)(sizeof(last_sunlight)     / sizeof(last_sunlight[0]))     },
    { "Skybox",          last_skybox,       (int)(sizeof(last_skybox)       / sizeof(last_skybox[0]))       },
    { "Water",           last_water,        (int)(sizeof(last_water)        / sizeof(last_water[0]))        },
    { "FOG",             last_fog,          (int)(sizeof(last_fog)          / sizeof(last_fog[0]))          },
};

#define GCL_NATIVE_LAST_MAP_COUNT \
    ((int)(sizeof(g_native_last_maps) / sizeof(g_native_last_maps[0])))

static const NativeLastMap *native_last_map(const char *type) {
    if (!type || !type[0]) return NULL;
    for (int i = 0; i < GCL_NATIVE_LAST_MAP_COUNT; i++)
        if (strcmp(g_native_last_maps[i].type, type) == 0) return &g_native_last_maps[i];
    return NULL;
}

/* Struct uye listesindeki skaler yapraklari sirayla topla (ic ice rekursif). */
static void collect_scalar_leaves(GclStructValue *m, GclStructValue **out, int *n, int cap) {
    for (; m && *n < cap; m = m->next) {
        if (m->members) collect_scalar_leaves(m->members, out, n, cap);
        else out[(*n)++] = m;
    }
}

/* Bir modul uyesini sabit cagri olarak cagir (Last* erisimcileri gibi). */
static double native_call_named(GclEnv *env, const char *module, const char *member, double dflt) {
    NativeModule *mod = native_find(env, module);
    if (!mod) mod = native_load(env, module);
    if (!mod || !member) return dflt;
    for (int i = 0; i < mod->entry_count; i++)
        if (strcmp(mod->entries[i].name, member) == 0)
            return native_invoke(span_none(), mod->name, mod->entries[i].name,
                                 mod->entries[i].fn, 0, NULL);
    return dflt;
}

/* Slot dolduran bir native cagridan sonra degiskenin alanlarini doldur.
   Tip icin tablo yoksa hicbir sey yapmaz (0 doner). */
static int fill_native_from_last_slot(Runner *r, const char *var_name,
                                      const char *module, const GclNativeStruct *ns) {
    if (!r || !var_name || !module || !ns || !ns->type) return 0;
    const NativeLastMap *map = native_last_map(ns->type);
    if (!map) return 0;
    Var *v = env_find(r->env, var_name);
    if (!v || !v->members) return 0;
    GclStructValue *leaves[256];
    int n = 0;
    collect_scalar_leaves(v->members, leaves, &n, 256);
    if (n != map->count) return 0;
    for (int i = 0; i < n; i++) {
        double val = native_call_named(r->env, module, map->accessors[i], leaves[i]->num);
        leaves[i]->num = truncate_to_declared_type(val, leaves[i]->decl_type);
        leaves[i]->is_string = 0;
    }
    return 1;
}

/* ---------- Modul sahipli struct tipleri ----------

   RaylibFPS.FPS ve RaylibSimpleMesh.Terrain tiplerinin alanlari raylib'in
   g_last_* yuvalarinda DEGIL, modulun kendi LastSlot kanalindadir: alan
   sirasi i icin `LastSlot(i)` cagrilir. Eslesme (tip, modul) ciftiyle
   yapilir, cunku ayni PLAYER degiskenini iki ayri modul guncelleyebilir
   (RaylibFPS.Move/Look ve RaylibSimpleCollision.TerrainCollision). */
static const GclNativeSlotMap g_native_slot_maps[] = {
    /* SAYI, tipin skaler yaprak sayisidir ve IKI MODUL DE onu yayinlamak
       zorundadir. `store_slots_into_var` bunu `n != count` ile karsilastirir ve
       TUTMAZSA GERI YAZMAYI TAMAMEN IPTAL EDER — oyuncu hic guncellenmez.
       Bu yuzden burasi, SharedPipeline/gcl_native_types.c'deki `f_fps` yaprak
       sayisi ve iki modulun kendi slot sayaclariyla BIREBIR ayni olmalidir:

         30 = FPS yapraklari (Position..Right=16, Camera=11,
                              CameraMoveSpeed=1, CameraFOV=1, CameraSpeed=1)

       CameraMoveSpeed, CameraFOV ve CameraSpeed iki modulde de TASINIR,
       islenmez: karari RaylibFPS verir (bkz. gcl_raylib_fps.c),
       RaylibSimpleCollision yalnizca aynen yayinlar. TerrainCollision
       `Move()`ten SONRA cagrildigi icin collision'in bu yapraklari DUSURMESI,
       script'in yazdigi ayarlari sifira cevirirdi. */
    { "FPS",     "RaylibFPS",             30 },
    { "FPS",     "RaylibSimpleCollision", 30 },
    { "Terrain", "RaylibSimpleMesh",       3 },
    /* RaylibSimpleMesh.Mesh, registered under its QUALIFIED name in
       SharedPipeline/gcl_native_types.c because the bare "Mesh" there already
       means raylib's raw mesh struct. The key must be spelled EXACTLY as
       gcl_native_structs[] spells it, because lookup_native_struct() returns
       that struct and native_slot_map_for_type() is asked with its `type`:
       while this entry was missing, `CUBE.Draw()` found no slot map, fell
       through to module dispatch and reported the misleading
       "unknown module 'CUBE'". The count is 12 and NOT Terrain's 3: a Mesh
       also carries Position/Rotate/Scale (slots 3..11) so it can be placed in
       the world, and the number must equal the scalar leaves the type declares
       in SharedPipeline/gcl_native_types.c -- call_native_struct_method()
       refuses the call outright when the two disagree, which is the other half
       of this same failure mode. Both types are LoadObj() registry handles
       drawn by the same fn_draw() in Modules/gcl_SimpleMesh.c. */
    { "RaylibSimpleMesh.Mesh", "RaylibSimpleMesh", 12 },
    /* RaylibSimpleLight.SunLight: 8 skaler yaprak (Handle, PosX/Y/Z,
       RotX/Y/Z, Sun) — bkz. gcl_native_types.c: f_sunlight[] ve
       last_sunlight[]. Sayi 4 KALIRSA `SUN.Update()` cagrisi yapilamaz:
       call_native_struct_method() sayaclari karsilastirir ve uyusmazlikta
       cagriyi tumden reddeder; cagri modul yoluna dusup
       "'SUN.Update' is not a module call" diye raporlanir. */
    { "SunLight",    "RaylibSimpleLight",  8 },
    /* PointLight — ayni 8 skaler yaprak; sayi f_sunlight[] ve last_sunlight[]
       ile AYNI olmak zorundadir, yoksa call_native_struct_method() cagriyi
       tumden reddeder ve `_0_point_light.Update()` "not a module call" der. */
    { "PointLight",  "RaylibSimpleLight",  8 },
    { "SimpleShader", "RaylibShader",      1 },
    /* RaylibSKYBOX.Skybox: 9 skaler yaprak (Handle, DailyCycle, Time, DayLength,
       CloudAmount, CloudSpeed, StarAmount, SunSize, SunBrightness) — sayi
       gcl_native_types.c'deki f_skybox[] ile AYNI olmak zorundadir, yoksa
       call_native_struct_method() cagriyi tumden reddeder ve `sky.Draw()`
       "unknown module 'sky'" diye raporlanir. */
    { "Skybox",      "RaylibSKYBOX",       10 },
    /* RaylibFOG.FOG: mesafe sisi, 12 skaler yaprak (yukaridaki last_fog ile
       ve gcl_native_types.c'deki f_fog ile AYNI sirada). */
    { "FOG",         "RaylibFOG",          12 },
    /* RaylibSimpleWater.Water: 19 skaler yaprak. Sayi gcl_native_types.c'deki
       f_water[] ve yukaridaki last_water[] ile AYNI olmak zorundadir; yoksa
       call_native_struct_method() cagriyi tumden reddeder ve `water.Draw()`
       "unknown module 'water'" diye raporlanir. Su cizimi ONCE bu modul
       uzerinden yapilir, ardindan KENDI shader'i materyale konur. */
    { "Water",       "RaylibSimpleWater",  19 },
};

#define GCL_NATIVE_SLOT_MAP_COUNT \
    ((int)(sizeof(g_native_slot_maps) / sizeof(g_native_slot_maps[0])))

static const GclNativeSlotMap *native_slot_map_exact(const char *type, const char *module) {
    if (!type || !module) return NULL;
    for (int i = 0; i < GCL_NATIVE_SLOT_MAP_COUNT; i++)
        if (strcmp(g_native_slot_maps[i].type, type) == 0 &&
            strcmp(g_native_slot_maps[i].module, module) == 0)
            return &g_native_slot_maps[i];
    return NULL;
}

/* Tipin sahibi olan modul: PLAYER.Move() hangi modulu cagiracak?

   Arama, lookup_native_struct() ile AYNI kurali izler: once tam ad, sonra
   noktadan sonraki yaprak. Iki arama ayni tip adi icin farkli cevap verdiginde
   tam olarak bu hata doguyordu: gcl_native_types.c tipi NITELIKLI adiyla
   ("RaylibSimpleMesh.Mesh") kaydeder, tablo ise yalnizca "Terrain" tasiyordu;
   `CUBE.Draw()` slot haritasini bulamayinca modul yoluna dusup
   "unknown module 'CUBE'" diyordu. Simdi iki arama ayrismaaz. */
static const GclNativeSlotMap *native_slot_map_for_type(const char *type) {
    const char *leaf;
    if (!type) return NULL;
    for (int i = 0; i < GCL_NATIVE_SLOT_MAP_COUNT; i++)
        if (strcmp(g_native_slot_maps[i].type, type) == 0) return &g_native_slot_maps[i];
    leaf = strrchr(type, '.');
    if (!leaf) return NULL;
    leaf++;
    for (int i = 0; i < GCL_NATIVE_SLOT_MAP_COUNT; i++)
        if (strcmp(g_native_slot_maps[i].type, leaf) == 0) return &g_native_slot_maps[i];
    return NULL;
}

/* Modul uyesini tek bir metin argümaniyla cagir (LastSlot(i) gibi). */
static double native_call_one(GclEnv *env, const char *module, const char *member,
                              const char *arg) {
    NativeModule *mod = native_find(env, module);
    const char *argv[1];
    if (!mod) mod = native_load(env, module);
    if (!mod || !member) return 0.0;
    argv[0] = arg ? arg : "";
    for (int i = 0; i < mod->entry_count; i++)
        if (strcmp(mod->entries[i].name, member) == 0)
            return native_invoke(span_none(), mod->name, mod->entries[i].name,
                                 mod->entries[i].fn, arg ? 1 : 0, argv);
    return 0.0;
}

/* Bir native struct degiskeninin skaler yapraklarina (bildirim sirasinda)
   toplanmis degerleri dondurur. Bos ise 0. */
static int collect_var_leaves(GclEnv *env, const char *var_name,
                              GclStructValue **leaves, int cap) {
    Var *v = env_find(env, var_name);
    int n = 0;
    if (!v || !v->members) return 0;
    collect_scalar_leaves(v->members, leaves, &n, cap);
    return n;
}

/* Modulun LastSlot kanalini degiskene geri yaz. */
static int store_slots_into_var(GclEnv *env, const char *var_name,
                                const char *module, int count) {
    GclStructValue *leaves[128];
    int n = collect_var_leaves(env, var_name, leaves, 128);
    if (n <= 0 || n != count) return 0;
    for (int i = 0; i < n; i++) {
        char index[16];
        snprintf(index, sizeof(index), "%d", i);
        leaves[i]->num = truncate_to_declared_type(
            native_call_one(env, module, "LastSlot", index), leaves[i]->decl_type);
        leaves[i]->is_string = 0;
    }
    return 1;
}

/* Native struct degiskeni uzerinde metot cagrisi (PLAYER.Move()).

   Degiskenin skaler yapraklari bildirim sirasinda argüman olarak verilir;
   cagri dondugunde ayni sira modulun LastSlot kanalindan geri yazilir.
   Tasiyici bir modul/tip degilse `handled` 0 kalir ve cagiran normal modul
   yolunu dener. */
static double call_native_struct_method(GclSpan span, const char *var_name,
                                        const char *member, Runner *r, int *handled) {
    GclExpr        nodes[128];
    GclExpr       *ptrs[128];
    GclStructValue *leaves[128];
    const GclNativeStruct *ns;
    const GclNativeSlotMap *map;
    Var *v = env_find(r->env, var_name);
    int n;

    if (handled) *handled = 0;
    if (!v || !v->decl_type) return 0.0;
    ns = lookup_native_struct(v->decl_type);
    if (!ns) return 0.0;
    map = native_slot_map_for_type(ns->type);
    if (!map) return 0.0;

    n = collect_var_leaves(r->env, var_name, leaves, 128);
    if (n <= 0 || n != map->count) return 0.0;

    for (int i = 0; i < n; i++) {
        memset(&nodes[i], 0, sizeof(nodes[i]));
        if (leaves[i]->is_string && leaves[i]->str) {
            nodes[i].kind = AST_EXPR_STRING;
            nodes[i].str  = leaves[i]->str;
        } else {
            nodes[i].kind = AST_EXPR_FLOAT;
            nodes[i].num  = leaves[i]->num;
        }
        ptrs[i] = &nodes[i];
    }

    double result = call_native_member(span, map->module, member, ptrs, n, r);
    store_slots_into_var(r->env, var_name, map->module, map->count);
    if (handled) *handled = 1;
    return result;
}

/* Bir modul cagrisinin struct-var argümanlarini geri yaz:
   RaylibSimpleCollision.TerrainCollision(PLAYER, Terrain) PLAYER'i gunceller. */
static void write_back_struct_args(Runner *r, const char *module,
                                   GclExpr **args, int arg_count) {
    if (!r || !module || !args) return;
    for (int i = 0; i < arg_count; i++) {
        GclExpr *a = args[i];
        Var *v;
        const GclNativeStruct *ns;
        const GclNativeSlotMap *map;
        if (!a || a->kind != AST_EXPR_VAR) continue;
        v = env_find(r->env, a->name);
        if (!v || !v->decl_type) continue;
        ns = lookup_native_struct(v->decl_type);
        if (!ns) continue;
        map = native_slot_map_exact(ns->type, module);
        if (!map) continue;
        store_slots_into_var(r->env, a->name, module, map->count);
    }
}

/* ---------- Canli kopyalar (PLAYER.Camera gibi) ----------

   `Raylib.Camera3D CurrentCamera = PLAYER.Camera;` bir KOPYADIR, ama oyun
   dongusunde kameranin her karede tazelenmesi gerekir: PLAYER.Move() konumu
   degistirir, cizim ise CurrentCamera'yi okur. Bu yuzden kaynak+yol kaydedilir
   ve her native cagridan once kopya kaynagindan yeniden doldurulur. */
#define GCL_ALIAS_MAX 16
typedef struct {
    char target[96];
    char source[96];
    char member[64];
} GclNativeAlias;

static GclNativeAlias g_alias[GCL_ALIAS_MAX];
static int g_alias_count = 0;

static void register_native_alias(const char *target, const char *source, const char *member) {
    if (!target || !source || !member) return;
    for (int i = 0; i < g_alias_count; i++) {
        if (strcmp(g_alias[i].target, target) == 0) {
            snprintf(g_alias[i].source, sizeof(g_alias[i].source), "%s", source);
            snprintf(g_alias[i].member, sizeof(g_alias[i].member), "%s", member);
            return;
        }
    }
    if (g_alias_count >= GCL_ALIAS_MAX) return;
    snprintf(g_alias[g_alias_count].target, sizeof(g_alias[0].target), "%s", target);
    snprintf(g_alias[g_alias_count].source, sizeof(g_alias[0].source), "%s", source);
    snprintf(g_alias[g_alias_count].member, sizeof(g_alias[0].member), "%s", member);
    g_alias_count++;
}

static void refresh_native_aliases(GclEnv *env) {
    if (!env) return;
    for (int i = 0; i < g_alias_count; i++) {
        Var *target = env_find(env, g_alias[i].target);
        Var *source = env_find(env, g_alias[i].source);
        GclStructValue *member = NULL;
        if (!target || !source || !source->members) continue;
        for (GclStructValue *m = source->members; m; m = m->next) {
            if (m->name && strcmp(m->name, g_alias[i].member) == 0) { member = m; break; }
        }
        if (!member || !member->members) continue;
        if (target->members) free_struct_members(target->members);
        target->members = clone_struct_members(member->members);
    }
}

/* ---------- defer ---------- */

/* `defer <stmt>;` registers a cleanup action for the INNERMOST block (or one
   loop iteration). Actions run in REVERSE order (LIFO) when that frame closes:
   on the normal path, on `break`/`continue`, on `return`, and while an error
   unwinds towards its `try`.

   The stack is FILE SCOPE on purpose: call_user_func() copies the Runner with
   memcpy (see the B31 note in `struct Runner`), so a per-Runner array would be
   duplicated on every call and the copy would then run — or drop — the
   caller's actions. One stack plus a per-frame MARK is correct for any number
   of copied Runners, because a frame only ever truncates back to its own mark. */
typedef struct { GclStmt *stmt; } DeferEntry;
static DeferEntry *g_defers;
static int g_defer_count;
static int g_defer_cap;

static int defer_push(GclStmt *s) {
    if (!s) return 0;
    if (g_defer_count >= g_defer_cap) {
        int cap = g_defer_cap ? g_defer_cap * 2 : 32;
        DeferEntry *grown = (DeferEntry *)realloc(g_defers, (size_t)cap * sizeof(DeferEntry));
        if (!grown) return 0;
        g_defers = grown;
        g_defer_cap = cap;
    }
    g_defers[g_defer_count++].stmt = s;
    return 1;
}

/* Run everything registered since `mark`, newest first, then drop the frame.
   `exec_stmt` is declared just below; the definition comes later in the file
   but the call is fine because the frame only runs at runtime. */
static void defers_run_frame(Runner *r, int mark) {
    while (g_defer_count > mark) {
        GclStmt *s = g_defers[--g_defer_count].stmt;
        int was_unwinding = g_unwinding;
        if (!s) continue;
        /* Run the cleanup in a CLEAN error state. While `g_unwinding` is set,
           call_native_member() refuses to run native functions (the B33 guard
           that stops `printf("{}", undefined)` from emitting a partial "0"),
           and that guard would also silence every cleanup that closes a real
           resource - `defer Stdio.closeFile(f)` must still close `f` while an
           error unwinds. The action is a new, deliberate call, not the tail of
           the expression that failed, so the guard must not apply to it. */
        PendingError saved = pending_error_save();
        g_unwinding = 0;
        run_cleanup_body(s, r);
        if (g_unwinding) {
            pending_error_dispose(&saved);
            /* The cleanup itself failed: its error REPLACES the one in flight
               and the remaining actions are skipped (Python's `finally` rule).
               The new error keeps unwinding to the nearest `try`. */
            break;
        }
        /* No new error: restore the state so the original error keeps
           unwinding outwards. */
        if (was_unwinding) pending_error_restore(&saved);
        pending_error_dispose(&saved);
        g_unwinding = was_unwinding;
    }
    /* Drop anything the cleanup itself registered (e.g. a `defer` inside a
       deferred block): its frame is the one that is ending right now. */
    if (g_defer_count > mark) g_defer_count = mark;
}

/* ---------- Statements ---------- */

static int exec_stmt(GclStmt *s, Runner *r);

static int exec_block(GclStmt *blk, Runner *r) {
    if (!blk || blk->kind != STMT_BLOCK) return 0;
    /* C block scope (B4): remember the variable-list head on entry and drop
       everything created inside on exit. Without this a bare `{ int fresh; }`
       leaked `fresh` past the closing brace, and a block nested in a loop body
       leaked its locals too. `global` variables are preserved by env_scope_exit(). */
    Var *scope_mark = r->env->vars;
    /* `defer` frame of this block: everything registered from here on runs when
       the block closes. */
    int defer_mark = g_defer_count;
    int rc = 0;
    for (int i = 0; i < blk->u.block.count && !r->return_flag && !r->break_flag && !r->continue_flag; i++) {
        if (exec_stmt(blk->u.block.stmts[i], r) != 0) { rc = -1; break; }
        /* try icinde bir hata olustuysa ifade 0 donse bile blok DEVAM ETMEZ:
           denetim try sinirina kadar hizli cikis yapar. */
        if (g_unwinding) { rc = -1; break; }
    }
    /* Deferred actions run BEFORE the block's variables disappear, so a
       deferred call can still use the resource it is closing. This is the only
       exit path check that matters: it runs for the normal end, for
       break/continue, for return (return_flag) and for error unwinding. */
    defers_run_frame(r, defer_mark);
    env_scope_exit(r->env, scope_mark);
    return rc;
}

/* ---------- try/catch yardimcilari ---------- */

/* Bir govdeyi (blok ya da tek durum) calistirir; try/catch/finally ayni
   yoldan gecer. */
static int run_nested(GclStmt *body, Runner *r) {
    if (!body) return 0;
    if (body->kind == STMT_BLOCK) return exec_block(body, r);
    return exec_stmt(body, r);
}

/* Run a body that MUST execute even while `return` / `break` / `continue` is
   unwinding outwards: a `finally` block, a `catch` block, or a deferred
   action.

   exec_block() refuses to run any statement while one of those flags is set -
   that is how a block stops early once control has been transferred out of it.
   A `finally` body is just another block, so it was silently SKIPPED on
   `return` (`try { return 1; } finally { printf("x"); }` printed nothing) and
   the same held for `break` and `continue`. A braced `defer { ... }` action had
   the identical hole, because defers_run_frame() runs the action through
   exec_stmt() -> exec_block().

   The flags are saved, cleared for the duration, and put back afterwards. A
   `return` / `break` / `continue` issued BY the cleanup WINS over the one that
   was in flight (Python's rule for `finally`); that is why the saved flags are
   restored only when the body did not transfer control itself.

   `g_unwinding` is deliberately NOT touched here: both callers (STMT_TRY and
   defers_run_frame) clear it themselves so a cleanup that closes a real
   resource can still run. */
static int run_cleanup_body(GclStmt *body, Runner *r) {
    if (!body) return 0;
    int save_return = r->return_flag;
    int save_break = r->break_flag;
    int save_continue = r->continue_flag;
    r->return_flag = 0;
    r->break_flag = 0;
    r->continue_flag = 0;
    int rc = run_nested(body, r);
    if (!r->return_flag && !r->break_flag && !r->continue_flag) {
        r->return_flag = save_return;
        r->break_flag = save_break;
        r->continue_flag = save_continue;
    }
    return rc;
}

/* Hata nesnesinin bir alanini uretir (GclStructValue zinciri). */
static GclStructValue *mk_member_node(const char *name, double num, const char *str) {
    GclStructValue *m = (GclStructValue *)calloc(1, sizeof(GclStructValue));
    if (!m) return NULL;
    m->name = strdup(name ? name : "");
    m->num = num;
    if (str) { m->str = strdup(str); m->is_string = 1; }
    return m;
}

/* `catch (err)` — hata nesnesini env'e baglar. Alanlar `.uye` erisimiyle
   okunur (resolve_member_chain struct yolunu kullanir):
       err.message / err.file (text), err.code / err.line / err.col / err.len (numbers). */
static void bind_error_object(Runner *r, const char *name, const char *msg,
                              int code, int line, int col, int len) {
    if (!r || !name) return;
    env_set_num(r->env, name, 0.0);
    Var *v = env_find(r->env, name);
    if (!v) return;
    if (v->members) { free_struct_members(v->members); v->members = NULL; }
    GclStructValue *head = mk_member_node("message", 0.0, msg ? msg : "");
    GclStructValue *cur = head;
    const char *file = rt_diags()->file;
    int original_line = 0;
    if (g_rt_map && line > 0 &&
        gcl_smap_lookup(g_rt_map, line, &file, NULL, NULL, &original_line))
        line = original_line;
    GclStructValue *file_node = mk_member_node("file", 0.0, file ? file : "");
    if (file_node) {
        if (cur) cur->next = file_node;
        else head = file_node;
        cur = file_node;
    }
    static const char *field_names[4] = { "code", "line", "col", "len" };
    double field_vals[4] = { (double)code, (double)line, (double)col, (double)len };
    for (int i = 0; i < 4; i++) {
        GclStructValue *m = mk_member_node(field_names[i], field_vals[i], NULL);
        if (!m) continue;
        if (!cur) { head = m; cur = m; continue; }
        cur->next = m;
        cur = m;
    }
    v->members = head;
}

/* Yakalanmayan hata en distaki try'dan tasiyor: RAPORLA.
   * `throw` ile uretilen hata programi DURDURUR (Python gibi) — g_unwinding
     korunur, bloklar -1 dondurur ve surec 1 ile cikar.
   * siradan runtime hatasi TOLERANSLI moda doner: mesaj basildiktan sonra akis
     try'dan SONRAKI durumdan devam eder (legacy sozlesme; 17 altin test).
   Dis bir try varsa hicbir sey yapilmaz: hata ona kadar tasinir. */
static void error_escalate(void) {
    if (!g_err_valid) return;
    if (g_try_depth > 0) return;
    /* Same single reporting point as the tolerant path: record for the IDE,
       count for the exit code, print for the user. Keeping ONE place that
       formats the line is what stops the two paths from drifting apart. */
    runtime_report_pending();
    g_err_valid = 0;
    if (!g_err_is_throw) g_unwinding = 0;
}

static int exec_stmt(GclStmt *s, Runner *r) {
    if (!s) return 0;
    g_current_stmt_span = span_of_stmt(s);
    switch (s->kind) {
        case STMT_EXPR:
            eval_expr(s->u.expr, r);
            return 0;
        case STMT_VAR_DECL: {
#if !defined(__SIZEOF_INT128__)
            if (s->u.var_decl.type_name && (!strcmp(s->u.var_decl.type_name, "int128") ||
                !strcmp(s->u.var_decl.type_name, "uint128"))) {
                runtime_errorf(span_of_stmt(s), "128-bit integers are unsupported by this compiler");
                return -1;
            }
#endif
#if !defined(__SIZEOF_FLOAT128__)
            if (s->u.var_decl.type_name && !strcmp(s->u.var_decl.type_name, "float128")) {
                runtime_errorf(span_of_stmt(s), "float128 is unsupported by this compiler");
                return -1;
            }
#endif
            const char *type = s->u.var_decl.type_name;
            const char *name = s->u.var_decl.name;
            /* Typeless bildirim: "global g2, g_count;" veya "local local_x;".
               global → mevcut değişkene bağlan (yoksa 0 ile oluştur + global işaretle);
               local  → yerel değişken oluştur (çağrı sonrası silinir). */
            if (!type && name) {
                Var *v = env_find(r->env, name);
                if (s->u.var_decl.is_global) {
                    if (v) {
                        v->is_global = 1;
                        v->is_const |= s->u.var_decl.is_const;
                    } else {
                        env_set_num(r->env, name, 0.0);
                        v = env_find(r->env, name);
                        if (v) { v->is_global = 1; v->is_const = s->u.var_decl.is_const; }
                    }
                } else {
                    env_set_num(r->env, name, 0.0);
                }
                return 0;
            }
            /* Global değişken zaten tanımlıysa → yeniden oluşturma, mevcut değeri koru.
               Global tanımları dışarıda yapılır; fonksiyon içindeki `global` kullanımı
               mevcut global'e bağlanır, değeri sıfırlamaz. */
            if (s->u.var_decl.is_global && name) {
                Var *gv = env_find(r->env, name);
                if (gv) {
                    gv->is_global = 1;
                    gv->is_const |= s->u.var_decl.is_const;
                    return 0;
                }
            }
            /* B4 blok scope: her bildirim YENI bir Var yaratir (listenin basina
               eklenir). Boylece ic bloktaki `int x = 10;` distaki `x`'i GOLGELER
               (paylasmaz) ve exec_block cikisinda env_scope_exit onu siler.
               Aksi halde bildirim env_find ile distaki Var'i bulup degerini
               EZIYORDU: `int x = 5; { int x = 10; }` sonrasi x = 10 kaliyordu.
               `global` birlesme yolu (yukarida) bundan muaftir. */
            if (s->u.var_decl.array_size > 0 && s->u.var_decl.init &&
                s->u.var_decl.init->kind == AST_EXPR_INIT_LIST &&
                s->u.var_decl.init->arg_count > s->u.var_decl.array_size) {
                runtime_errorcf(GCL_E_SEM_INITIALIZER_SIZE, span_of_stmt(s),
                                "array '%s' has capacity %d but initializer contains %d elements",
                                name ? name : "?", s->u.var_decl.array_size,
                                s->u.var_decl.init->arg_count);
                return -1;
            }
            if (name) {
                Var *decl = (Var *)calloc(1, sizeof(Var));
                if (!decl || !(decl->name = strdup(name))) {
                    free(decl);
                    runtime_errorf(span_of_stmt(s), "out of memory declaring '%s'", name);
                    return -1;
                }
                decl->is_const = s->u.var_decl.is_const;
                decl->is_global = s->u.var_decl.is_global;
                if (type && type[0]) decl->decl_type = strdup(type);
                env_link_var(r->env, decl);
            }
            /* struct tipi mi? */
            if (type && strncmp(type, "struct ", 7) == 0) {
                StructDef *sd = find_struct(r->env, type + 7);
                if (sd) {
                    /* single struct variable */
                    if (!(s->u.var_decl.array_size >= 1)) {
                        env_set_struct(r->env, name, sd);
                        if (s->u.var_decl.init) fill_struct_init(r, name, s->u.var_decl.init);
                        return 0;
                    }
                    /* array of struct */
                    int cnt = s->u.var_decl.array_size;
                    env_set_num(r->env, name, 0.0);
                    Var *vv = env_find(r->env, name);
                    if (vv) {
                        /* Dongu icinde tekrar bildirilen struct dizisi: onceki
                           iterasyonun elemanlarini serbest birak, yoksa her
                           karede belleK sizar. */
                        if (vv->arr_members) {
                            for (int ai = 0; ai < vv->arr_count; ai++)
                                if (vv->arr_members[ai]) free_struct_members(vv->arr_members[ai]);
                            free(vv->arr_members);
                            vv->arr_members = NULL;
                        }
                        vv->arr_count = cnt;
                        vv->array_size = cnt;
                        vv->arr_members = (GclStructValue **)calloc((size_t)cnt, sizeof(GclStructValue *));
                        if (!vv->arr_members) {
                            runtime_errorf(span_of_stmt(s), "out of memory allocating struct array '%s'", name);
                            return -1;
                        }
                        for (int ai = 0; ai < cnt; ai++) {
                            build_members_recursive(r->env, &vv->arr_members[ai], sd);
                        }
                        if (s->u.var_decl.init && s->u.var_decl.init->kind == AST_EXPR_INIT_LIST) {
                            GclExpr *init = s->u.var_decl.init;
                            for (int ai = 0; ai < init->arg_count && ai < cnt; ai++) {
                                GclExpr *item = init->args[ai];
                                if (!item) continue;
                                if (item->kind == AST_EXPR_INIT_LIST) {
                                    fill_members_from_init_list(r, vv->arr_members[ai], item);
                                } else if (item->kind == AST_EXPR_VAR) {
                                    Var *sv = env_find(r->env, item->name);
                                    if (sv && sv->members) {
                                        if (vv->arr_members[ai]) free_struct_members(vv->arr_members[ai]);
                                        vv->arr_members[ai] = clone_struct_members(sv->members);
                                    }
                                } else if (item->kind == AST_EXPR_CALL) {
                                    /* evaluate call that returns struct or init_list */
                                    double dummy = eval_expr(item, r);
                                    (void)dummy;
                                    if (r->return_struct) {
                                        if (vv->arr_members[ai]) free_struct_members(vv->arr_members[ai]);
                                        vv->arr_members[ai] = clone_struct_members(r->return_struct);
                                        free_struct_members(r->return_struct);
                                        r->return_struct = NULL;
                                    } else if (r->return_init_list) {
                                        fill_members_from_init_list(r, vv->arr_members[ai], r->return_init_list);
                                        r->return_init_list = NULL;
                                    }
                                }
                            }
                        }
                    }
                    return 0;
                }
            }
            /* bare struct tipi: Test t; */
            if (type) {
                StructDef *sd2 = find_struct(r->env, type);
                if (sd2) {
                    /* single struct var */
                    if (!(s->u.var_decl.array_size >= 1)) {
                        env_set_struct(r->env, name, sd2);
                        if (s->u.var_decl.init) fill_struct_init(r, name, s->u.var_decl.init);
                        return 0;
                    }
                    /* array of struct */
                    int cnt = s->u.var_decl.array_size;
                    env_set_num(r->env, name, 0.0);
                    Var *vv = env_find(r->env, name);
                    if (vv) {
                        vv->arr_count = cnt;
                        vv->array_size = cnt;
                        vv->arr_members = (GclStructValue **)calloc((size_t)cnt, sizeof(GclStructValue *));
                        if (!vv->arr_members) {
                            runtime_errorf(span_of_stmt(s), "out of memory allocating struct array '%s'", name);
                            return -1;
                        }
                        for (int ai = 0; ai < cnt; ai++) build_members_recursive(r->env, &vv->arr_members[ai], sd2);
                        if (s->u.var_decl.init && s->u.var_decl.init->kind == AST_EXPR_INIT_LIST) {
                            GclExpr *init = s->u.var_decl.init;
                            for (int ai = 0; ai < init->arg_count && ai < cnt; ai++) {
                                GclExpr *item = init->args[ai];
                                if (!item) continue;
                                if (item->kind == AST_EXPR_INIT_LIST) fill_members_from_init_list(r, vv->arr_members[ai], item);
                                else if (item->kind == AST_EXPR_VAR) {
                                    Var *sv = env_find(r->env, item->name);
                                    if (sv && sv->members) {
                                        if (vv->arr_members[ai]) free_struct_members(vv->arr_members[ai]);
                                        vv->arr_members[ai] = clone_struct_members(sv->members);
                                    }
                                } else if (item->kind == AST_EXPR_CALL) {
                                    double dummy = eval_expr(item, r);
                                    (void)dummy;
                                    if (r->return_struct) {
                                        if (vv->arr_members[ai]) free_struct_members(vv->arr_members[ai]);
                                        vv->arr_members[ai] = clone_struct_members(r->return_struct);
                                        free_struct_members(r->return_struct);
                                        r->return_struct = NULL;
                                    } else if (r->return_init_list) {
                                        fill_members_from_init_list(r, vv->arr_members[ai], r->return_init_list);
                                        r->return_init_list = NULL;
                                    }
                                }
                            }
                        }
                    }
                    return 0;
                }
            }
            /* typedef alias mı? */
            const char *base = type ? find_typedef_base(r->env, type) : NULL;
            if (base && strncmp(base, "struct ", 7) == 0) {
                StructDef *sd = find_struct(r->env, base + 7);
                if (sd) {
                    env_set_struct(r->env, name, sd);
                    if (s->u.var_decl.init) fill_struct_init(r, name, s->u.var_decl.init);
                    return 0;
                }
            }
            /* Native modül struct tipi: `Raylib.Rectangle r;` ya da düz `Rectangle r;`.
               Kullanıcı tanımlı struct/typedef YUKARIDA ele alınır ve kazanır
               (complete_type.c'deki gölgeleme kuralı); bu yüzden buraya yalnızca
               hiçbir kullanıcı tipi uymadığında gelinir. Alan listesi olmadan
               `r.x` sessizce 0 dönerdi (hata yok, yanlış değer var). */
            if (type && !base) {
                const GclNativeStruct *ns = lookup_native_struct(type);
                if (ns) {
                    /* tek native struct değişkeni */
                    if (!(s->u.var_decl.array_size >= 1)) {
                        env_set_native_struct(r->env, name, ns);
                        if (s->u.var_decl.init) {
                            GclExpr *init = s->u.var_decl.init;
                            if (!fill_native_from_constructor(r, name, ns, init)) {
                                /* Baslatici bir MODUL cagrisi mi (Raylib.GetMousePosition()
                                   gibi)? Oyleyse cagri modulun g_last_* slotunu doldurur;
                                   degeri oradan degiskene kopyala. Boyle bir kopya olmadan
                                   `Raylib.Vector2 m = Raylib.GetMousePosition();` sessizce
                                   (0,0) veriyordu. Cagri bir modul uyesi degilse (kullanici
                                   fonksiyonu) eski fill_struct_init yolu calisir. */
                                const char *init_mod = NULL;
                                if (init->kind == AST_EXPR_CALL && init->left &&
                                    init->left->kind == AST_EXPR_MEMBER && init->left->left &&
                                    init->left->left->kind == AST_EXPR_VAR)
                                    init_mod = init->left->left->name;
                                if (init_mod) {
                                    eval_expr(init, r);   /* modul cagrisi -> slot dolar */

                                    /* IKI ayri read-back kanali vardir:

                                       1. raylib'in KENDI struct'lari (Vector2,
                                          Camera3D, Shader...) icin raylib'in
                                          Last* erisimcileri -- bunlari
                                          fill_native_from_last_slot surer.
                                       2. MODUL SAHIPLI tipler (RaylibSimpleMesh.Mesh,
                                          Terrain, RaylibFPS.FPS) icin modulun kendi
                                          LastSlot kanali -- bu tiplerin Last*
                                          haritasi YOKTUR ve fill_native_... sessizce
                                          0 doner.

                                       Ikinci kanal yok sayilinca `RaylibSimpleMesh.Mesh
                                       CUBE = RaylibSimpleMesh.LoadObj("cube.obj");`
                                       bildiriminde CUBE.Handle 0'da (varsayilan)
                                       kaliyordu. 0, kayit tablosunun ILK yuvasidir --
                                       yani ARAZI. Sonuc: CUBE.Draw() araziyi
                                       ciziyor, kure hic gorunmuyordu. Ikinci
                                       yukleme (arazi zaten yuva 0) yalnizca bu
                                       yuzden "calisiyor" gibi gorunuyordu: kendi
                                       yuvasi ile varsayilan 0 ayni cikti.

                                       Bu yuzden once raylib kanali denenir; o
                                       tipi tanimiyorsa (0 donerse) slot kanalina
                                       dusulur. */
                                    if (!fill_native_from_last_slot(r, name, init_mod, ns)) {
                                        const GclNativeSlotMap *decl_slot_map =
                                            native_slot_map_exact(ns->type, init_mod);
                                        if (decl_slot_map)
                                            store_slots_into_var(r->env, name, init_mod,
                                                                 decl_slot_map->count);
                                    }
                                } else if (init->kind == AST_EXPR_MEMBER && init->left &&
                                           init->left->kind == AST_EXPR_VAR &&
                                           env_find(r->env, init->left->name)) {
                                    /* Baska bir native struct'in uyesinden kopya:
                                       canli bag kurulur, her native cagridan once
                                       kaynagindan tazelenir
                                       (Raylib.Camera3D cam = PLAYER.Camera;). */
                                    register_native_alias(name, init->left->name,
                                                          init->member_name);
                                    refresh_native_aliases(r->env);
                                } else {
                                    fill_struct_init(r, name, init);
                                }
                            }
                        }
                        return 0;
                    }
                    /* native struct dizisi: alanları her eleman için kur */
                    int cnt = s->u.var_decl.array_size;
                    env_set_num(r->env, name, 0.0);
                    Var *vv = env_find(r->env, name);
                    if (vv) {
                        /* Dongu icinde tekrar bildirilen native struct dizisi:
                           onceki elemanlari serbest birak (bellek sizmasin). */
                        if (vv->arr_members) {
                            for (int ai = 0; ai < vv->arr_count; ai++)
                                if (vv->arr_members[ai]) free_struct_members(vv->arr_members[ai]);
                            free(vv->arr_members);
                            vv->arr_members = NULL;
                        }
                        vv->arr_count = cnt;
                        vv->array_size = cnt;
                        vv->arr_members = (GclStructValue **)calloc((size_t)cnt, sizeof(GclStructValue *));
                        if (!vv->arr_members) {
                            runtime_errorf(span_of_stmt(s), "out of memory allocating struct array '%s'", name);
                            return -1;
                        }
                        for (int ai = 0; ai < cnt; ai++)
                            build_native_members(&vv->arr_members[ai], ns);
                        if (s->u.var_decl.init && s->u.var_decl.init->kind == AST_EXPR_INIT_LIST) {
                            GclExpr *init = s->u.var_decl.init;
                            for (int ai = 0; ai < init->arg_count && ai < cnt; ai++) {
                                if (init->args[ai] && init->args[ai]->kind == AST_EXPR_INIT_LIST)
                                    fill_members_from_init_list(r, vv->arr_members[ai], init->args[ai]);
                            }
                        }
                    }
                    return 0;
                }
            }
            /* char[] boş bildirim — yalnızca initializer yoksa hata ver
               (ör. `char name[] = "Hello";` veya `char a[] = {'A','B'};` desteklenir) */
            if (type && strcmp(type, "char") == 0 && s->u.var_decl.array_size == -1 &&
                !(s->u.var_decl.init && (s->u.var_decl.init->kind == AST_EXPR_STRING || s->u.var_decl.init->kind == AST_EXPR_INIT_LIST))) {
                runtime_errorcf(GCL_E_SEM_BAD_ARRAY_SIZE, span_of_stmt(s),
                                "char %s[] needs an initializer or an explicit size", name);
                return -1;
            }
            /* normal sayı/string */
            double v = s->u.var_decl.init ? eval_expr(s->u.var_decl.init, r) : 0.0;
            /* tip bilgisi */
            int is_char_arr = (s->u.var_decl.array_size >= 1 || s->u.var_decl.is_pointer || s->u.var_decl.array_size == -1);
            if (type && strcmp(type, "gcChar") == 0) {
                /* gcChar → UTF-8 string */
                if (s->u.var_decl.init && s->u.var_decl.init->kind == AST_EXPR_STRING) {
                    env_set_str(r->env, name, s->u.var_decl.init->str);
                } else if (s->u.var_decl.init && s->u.var_decl.init->kind == AST_EXPR_VAR) {
                    /* B5: `gcChar h2 = h;` — kaynak bir STRING DEĞİŞKENİ ise
                       değeri kopyala. Eskiden "" yazılıyordu (sessiz kayıp);
                       yalnızca `h2 = h;` (atama) yolu bunu doğru yapıyordu. */
                    Var *src = env_find(r->env, s->u.var_decl.init->name);
                    env_set_str(r->env, name, (src && src->is_string && src->str) ? src->str : "");
                } else if (s->u.var_decl.init && s->u.var_decl.init->kind == AST_EXPR_CALL) {
                    /* B5 (call half): the text a function returns lives in
                       return_str, not in the double `v` - `gcChar g = greet();`
                       stored "". The call was already evaluated by the
                       `double v = eval_expr(...)` above, so the channel holds
                       THIS call's text; a numeric return falls back to the
                       number, the choice the char-array path already makes. */
                    if (r->return_str) env_set_str(r->env, name, r->return_str);
                    else env_set_num(r->env, name, v);
                } else {
                    env_set_str(r->env, name, "");
                }
                Var *vv = env_find(r->env, name);
                if (vv) {
                    if (vv->decl_type) free(vv->decl_type);
                    vv->decl_type = strdup(type);
                    vv->array_size = s->u.var_decl.array_size;
                    vv->array_inner = s->u.var_decl.array_inner;
                    vv->is_pointer = s->u.var_decl.is_pointer;
                    vv->is_const = s->u.var_decl.is_const;
                    vv->is_global = s->u.var_decl.is_global;
                }
            } else if (type && strcmp(type, "char") == 0) {
                if (is_char_arr) {
                    /* char* / char[N] → string OR initializer list of chars
                       Also support char a[N][M] with initializer list of strings. */
                    if (s->u.var_decl.array_inner > 0) {
                        /* multidimensional char array (array of fixed-size strings) */
                        if (s->u.var_decl.init && s->u.var_decl.init->kind == AST_EXPR_INIT_LIST) {
                            GclExpr *init = s->u.var_decl.init;
                            int cnt = init->arg_count;
                            env_set_num(r->env, name, 0.0);
                            Var *vv = env_find(r->env, name);
                            if (vv) {
                                vv->arr_count = cnt;
                                if (vv->arr_strs) {
                                    for (int ii = 0; ii < cnt && vv->arr_strs[ii]; ii++) free(vv->arr_strs[ii]);
                                    free(vv->arr_strs);
                                    vv->arr_strs = NULL;
                                }
                                if (vv->arr_vals) { free(vv->arr_vals); vv->arr_vals = NULL; }
                                /* B5 - an entry is TEXT when it is a literal, a string
                                   VARIABLE or a CALL (see collect_text_row). The old gate
                                   accepted only a literal, so `{ a, "two" }` fell through to
                                   the numeric branch and printed "" / "t". */
                                double *vals = (double *)calloc((size_t)cnt + 1, sizeof(double));
                                char  **texts = (char **)calloc((size_t)cnt + 1, sizeof(char *));
                                if (!vals || !texts) {
                                    free(vals);
                                    free(texts);
                                } else if (collect_text_row(r, init, cnt, vals, texts)) {
                                    free(vals);
                                    vv->arr_strs = texts;      /* texts[] is the row table */
                                } else {
                                    for (int ai = 0; ai < cnt; ai++) if (texts[ai]) free(texts[ai]);
                                    free(texts);
                                    vv->arr_vals = vals;       /* chars by code */
                                }
                            }
                        } else {
                            env_set_str(r->env, name, "");
                        }
                    } else {
                        /* single-dimension char array. B5 - the initializer may be
                           a string VARIABLE or a CALL too (`char buf[16] = s;`),
                           not only a literal; init_text_value() decides. */
                        const char *csrc = init_text_value(r, s->u.var_decl.init);
                        if (csrc) {
                            /* B24 — `char buf[4] = "abcdefghij";` bildirilen boyutu
                               UYGULAMIYORDU: 10 karakter saklaniyor, ne kirpma ne
                               hata oluyordu (C'de derleme hatasi). Tasi mayi
                               onlemek icin N karaktere KIRP — sessizce buyutmek
                               B22'deki kapasite modelini tutarsiz yapiyordu. */
                            const char *src = csrc;
                            int cap = s->u.var_decl.array_size;
                            if (cap >= 1 && src && (int)strlen(src) > cap) {
                                char *clipped = (char *)calloc((size_t)cap + 1, 1);
                                if (clipped) {
                                    memcpy(clipped, src, (size_t)cap);
                                    env_set_str(r->env, name, clipped);
                                    free(clipped);
                                } else {
                                    env_set_str(r->env, name, src);
                                }
                            } else {
                                env_set_str(r->env, name, src);
                            }
                        } else if (s->u.var_decl.init && s->u.var_decl.init->kind == AST_EXPR_INIT_LIST) {
                            /* Populate numeric arr_vals with char codes from initializer list */
                            GclExpr *init = s->u.var_decl.init;
                            int cnt = init->arg_count;
                            env_set_num(r->env, name, 0.0);
                            Var *vv = env_find(r->env, name);
                            if (vv) {
                                vv->arr_count = cnt;
                                if (vv->arr_vals) free(vv->arr_vals);
                                if (cnt > 0) {
                                    vv->arr_vals = (double *)calloc((size_t)cnt, sizeof(double));
                                    if (!vv->arr_vals) {
                                        runtime_errorf(span_of_stmt(s), "out of memory allocating array '%s'", name);
                                        return -1;
                                    }
                                    for (int ai = 0; ai < cnt; ai++) {
                                        GclExpr *it = init->args[ai];
                                        double val = 0.0;
                                        if (it) {
                                            if (it->kind == AST_EXPR_STRING && it->str && it->str[0]) val = (double)(unsigned char)it->str[0];
                                            else val = eval_expr(it, r);
                                        }
                                        vv->arr_vals[ai] = val;
                                    }
                                }
                            }
                        } else {
                            env_set_str(r->env, name, "");
                        }
                    }
                } else {
                    /* vanilla char → tek karakter (C gibi) */
                    if (s->u.var_decl.init && s->u.var_decl.init->kind == AST_EXPR_STRING &&
                        s->u.var_decl.init->str && s->u.var_decl.init->str[0]) {
                        env_set_num(r->env, name, (double)s->u.var_decl.init->str[0]);
                    } else {
                        env_set_num(r->env, name, v);
                    }
                }
                Var *vv = env_find(r->env, name);
                if (vv) {
                    if (vv->decl_type) free(vv->decl_type);
                    vv->decl_type = strdup(type);
                    vv->array_size = s->u.var_decl.array_size;
                    vv->array_inner = s->u.var_decl.array_inner;
                    vv->is_pointer = s->u.var_decl.is_pointer;
                    vv->is_const = s->u.var_decl.is_const;
                    vv->is_global = s->u.var_decl.is_global;
                    if (!vv->is_string && vv->decl_type)
                        vv->num = truncate_to_declared_type(vv->num, vv->decl_type);
                }
                /* B22 — char[N] GERÇEK kapasite. Başlatıcısız `char small[3];`
                   yalnızca strdup("") = 1 bayt ayırıyordu, ama eleman yazımı
                   array_size (3) ile sınırlandığı için `small[1]='B'` tahsisin
                   1 bayt ÖTESİNE yazıyordu (heap taşması). Tamponu en az N+1
                   bayta çıkar; mevcut içerik korunur. */
                {
                    Var *cv = env_find(r->env, name);
                    if (cv && s->u.var_decl.array_size >= 1 && !s->u.var_decl.is_pointer) {
                        size_t need = (size_t)s->u.var_decl.array_size + 1;
                        size_t have = cv->str ? strlen(cv->str) + 1 : 0;
                        if (have < need) {
                            char *nb = (char *)calloc(need, 1);
                            if (!nb) {
                                runtime_errorf(span_of_stmt(s), "out of memory allocating char array '%s'", name);
                                return -1;
                            }
                            if (nb) {
                                if (cv->str) {
                                    memcpy(nb, cv->str, have > 0 ? have - 1 : 0);
                                    free(cv->str);
                                }
                                cv->str = nb;
                                cv->is_string = 1;
                            }
                        }
                    }
                }
            } else {
                if (s->u.var_decl.init && s->u.var_decl.init->kind == AST_EXPR_STRING) {
                    env_set_str(r->env, name, s->u.var_decl.init->str);
                } else if (s->u.var_decl.init && s->u.var_decl.init->kind == AST_EXPR_CALL) {
                    /* Fonksiyonun dondurdugu METIN yalnizca return_str'den gelir
                       (`v` bir double'dir, metni tasimaz). Eskiden kosulsuz
                       env_set_num cagriliyordu: `gcChar g = greet();` BOS
                       string veriyordu. */
                    if (r->return_str) env_set_str(r->env, name, r->return_str);
                    else env_set_num(r->env, name, v);
                } else if (s->u.var_decl.init && s->u.var_decl.init->kind == AST_EXPR_INIT_LIST) {
                    /* Array initializer: allocate arr_vals or arr_strs depending on contents */
                    GclExpr *init = s->u.var_decl.init;
                    int cnt = init->arg_count;
                    env_set_num(r->env, name, 0.0);
                    Var *vv = env_find(r->env, name);
                    if (vv) {
                        vv->arr_count = cnt;
                        if (vv->arr_vals) free(vv->arr_vals);
                        if (vv->arr_strs) { for (int ii = 0; vv->arr_strs[ii]; ii++) free(vv->arr_strs[ii]); free(vv->arr_strs); vv->arr_strs = NULL; }
                                if (cnt > 0) {
                                    /* If all items are string literals, keep as arr_strs. If declared type
                                       is uint64/uint128 and items are numeric floats with lexeme, preserve
                                       the lexeme strings to avoid double->scientific formatting. */
                                    int all_strings = 1;
                                    int all_num_with_lex = 1;
                                    for (int ai = 0; ai < cnt; ai++) {
                                        if (!init->args[ai] || init->args[ai]->kind != AST_EXPR_STRING) all_strings = 0;
                                        if (!init->args[ai] || init->args[ai]->kind != AST_EXPR_FLOAT || !init->args[ai]->str) all_num_with_lex = 0;
                                    }
                                    /* effective declared type: resolve typedef alias if any */
                                    const char *eff_type = type;
                                    const char *tdbase = type ? find_typedef_base(r->env, type) : NULL;
                                    if (!eff_type && tdbase) eff_type = tdbase;
                                    if (!eff_type && tdbase) eff_type = tdbase;
                                    /* TURN 32: the same rule as the scalar path - an element whose
                                       written value is not representable in the declared type must
                                       fall through to the NUMERIC branch, otherwise the array would
                                       print digits the element cannot hold. */
                                    if (all_num_with_lex) {
                                        for (int ai = 0; ai < cnt; ai++) {
                                            if (!init->args[ai] ||
                                                !unsigned_mirror_digits_fit(init->args[ai]->str, eff_type)) {
                                                all_num_with_lex = 0;
                                                break;
                                            }
                                        }
                                    }
                                    if (all_strings) {
                                        vv->arr_strs = (char **)calloc((size_t)cnt + 1, sizeof(char *));
                                        if (!vv->arr_strs) {
                                            runtime_errorf(span_of_stmt(s), "out of memory allocating array '%s'", name);
                                            return -1;
                                        }
                                        for (int ai = 0; ai < cnt; ai++) vv->arr_strs[ai] = strdup(init->args[ai]->str ? init->args[ai]->str : "");
                                        vv->arr_strs[cnt] = NULL;
                                        } else if ((eff_type && strcmp(eff_type, "uint64") == 0) && all_num_with_lex) {
                                            /* preserve original numeric lexemes for unsigned 64/128 arrays */
                                            vv->arr_strs = (char **)calloc((size_t)cnt + 1, sizeof(char *));
                                            if (!vv->arr_strs) {
                                                runtime_errorf(span_of_stmt(s), "out of memory allocating array '%s'", name);
                                                return -1;
                                            }
                                            for (int ai = 0; ai < cnt; ai++) vv->arr_strs[ai] = strdup(init->args[ai]->str ? init->args[ai]->str : "0");
                                            vv->arr_strs[cnt] = NULL;
                                        } else {
                                            vv->arr_vals = (double *)calloc((size_t)cnt, sizeof(double));
                                            if (!vv->arr_vals) {
                                                runtime_errorf(span_of_stmt(s), "out of memory allocating array '%s'", name);
                                                return -1;
                                            }
                                            for (int ai = 0; ai < cnt; ai++) {
                                                GclExpr *it = init->args[ai];
                                                double val = 0.0;
                                                if (it) {
                                                    if (it->kind == AST_EXPR_STRING) val = atof(it->str ? it->str : "0");
                                                    else val = eval_expr(it, r);
                                                }
                                                /* Dizi elemanını da bildirilen tipin sınırına kırp —
                                                   scalar atama (env_set_num) ile tutarlılık. */
                                                vv->arr_vals[ai] = truncate_to_declared_type(val, eff_type);
                                            }
                                        }
                                }
                    }
                } else {
                    env_set_num(r->env, name, v);
                }
                Var *vv = env_find(r->env, name);
                /* Preserve exact literal string for large unsigned types so printing
                   shows the original value instead of a rounded double. */
                if (vv && type && (strcmp(type, "uint64") == 0 || strcmp(type, "uint128") == 0) &&
                    s->u.var_decl.init && s->u.var_decl.init->kind == AST_EXPR_FLOAT &&
                    s->u.var_decl.init->str &&
                    unsigned_mirror_digits_fit(s->u.var_decl.init->str, type)) {
                    if (vv->str) free(vv->str);
                    vv->str = strdup(s->u.var_decl.init->str);
                }
                if (vv && type) {
                    if (vv->decl_type) free(vv->decl_type);
                    vv->decl_type = strdup(type);
                    vv->array_size = s->u.var_decl.array_size;
                    vv->is_const = s->u.var_decl.is_const;
                    vv->is_global = s->u.var_decl.is_global;
                    if (!vv->is_string && vv->decl_type)
                        vv->num = truncate_to_declared_type(vv->num, vv->decl_type);
                }
                /* A fixed-size numeric array has storage even without an
                   initializer, and initializer lists may leave trailing
                   elements that C semantics zero-initialize. Previously
                   `float values[N]; values[0] = x;` silently did nothing:
                   arr_vals was NULL and arr_count stayed zero. */
                if (vv && s->u.var_decl.array_size > 0 &&
                    !s->u.var_decl.is_pointer && !vv->is_string && !vv->arr_strs) {
                    int declared_count = s->u.var_decl.array_size;
                    if (!vv->arr_vals || vv->arr_count < declared_count) {
                        double *grown = (double *)calloc((size_t)declared_count,
                                                         sizeof(*grown));
                        if (!grown) {
                            runtime_errorf(span_of_stmt(s),
                                "out of memory allocating %d array elements",
                                declared_count);
                        } else {
                            if (vv->arr_vals) {
                                int copy_count = vv->arr_count < declared_count ?
                                                 vv->arr_count : declared_count;
                                memcpy(grown, vv->arr_vals,
                                       (size_t)copy_count * sizeof(*grown));
                                free(vv->arr_vals);
                            }
                            vv->arr_vals = grown;
                            vv->arr_count = declared_count;
                        }
                    }
                }
#if defined(__SIZEOF_FLOAT128__)
                if (vv && is_quad_type(type)) {
                    r->env->has_quad = 1;
                    if (!quad_init()) {
                        runtime_errorf(span_of_stmt(s), "float128 requires libquadmath");
                    } else {
                        GclExpr *init = s->u.var_decl.init;
                        if (s->u.var_decl.array_size > 0 && vv->arr_count > 0) {
                            char **texts = (char **)calloc((size_t)vv->arr_count + 1, sizeof(*texts));
                            if (texts) {
                                for (int i = 0; i < vv->arr_count; i++) {
                                    GclQuadValue q = {0, 1};
                                    if (init && init->kind == AST_EXPR_INIT_LIST && i < init->arg_count)
                                        quad_eval(init->args[i], r, &q);
                                    char text[64];
                                    if (quad_format(q.value, text)) texts[i] = strdup(text);
                                }
                                if (vv->arr_strs) {
                                    for (int i = 0; i < vv->arr_count; i++) free(vv->arr_strs[i]);
                                    free(vv->arr_strs);
                                }
                                vv->arr_strs = texts;
                            }
                        } else if (s->u.var_decl.array_size == 0) {
                            GclQuadValue q = {0, 1};
                            if (init && init->kind == AST_EXPR_CALL && r->return_exact_kind == 3) {
                                if (quad_parse(r->return_exact, &q.value)) quad_store(vv, q.value);
                            } else if (!init || quad_eval(init, r, &q)) quad_store(vv, q.value);
                        }
                    }
                }
#endif
#if defined(__SIZEOF_INT128__)
                if (vv && is_wide_type(type)) {
                    r->env->has_wide = 1;
                    GclExpr *init = s->u.var_decl.init;
                    if (s->u.var_decl.array_size > 0 && vv->arr_count > 0) {
                        char **texts = (char **)calloc((size_t)vv->arr_count + 1, sizeof(*texts));
                        if (texts) {
                            for (int i = 0; i < vv->arr_count; i++) {
                                GclWide w = {0, !strcmp(type, "uint128"), 1};
                                if (init && init->kind == AST_EXPR_INIT_LIST && i < init->arg_count)
                                    wide_eval(init->args[i], r, &w);
                                w.uns = !strcmp(type, "uint128");
                                char text[64]; wide_format(w, text);
                                texts[i] = strdup(text);
                            }
                            if (vv->arr_strs) {
                                for (int i = 0; i < vv->arr_count; i++) free(vv->arr_strs[i]);
                                free(vv->arr_strs);
                            }
                            vv->arr_strs = texts;
                        }
                    } else if (s->u.var_decl.array_size == 0) {
                        GclWide w = {0, 0, 1};
                        if (init && init->kind == AST_EXPR_CALL && (r->return_exact_kind == 1 || r->return_exact_kind == 2)) {
                            if (wide_parse(r->return_exact, &w)) wide_store(vv, w, type);
                        } else if (!init || wide_eval(init, r, &w)) wide_store(vv, w, type);
                    }
                }
#endif
            }
            return 0;
        }
        case STMT_IF: {
            double cond = s->u.if_.cond ? eval_expr(s->u.if_.cond, r) : 0.0;
            if (cond) {
                if (s->u.if_.then && s->u.if_.then->kind == STMT_BLOCK) return exec_block(s->u.if_.then, r);
                if (s->u.if_.then) return exec_stmt(s->u.if_.then, r);
            } else if (s->u.if_.else_) {
                if (s->u.if_.else_->kind == STMT_BLOCK) return exec_block(s->u.if_.else_, r);
                return exec_stmt(s->u.if_.else_, r);
            }
            return 0;
        }
        case STMT_WHILE: {
            /* Dongu govdesi blok kapsamlidir: govdede tanimlanan degiskenler
               dongu bitince env'den silinir (C blok-scope). Disaridaki ve
               `global` degiskenler korunur. */
            Var *scope_mark = r->env->vars;
            int guard = 0;
            r->loop_depth++;
            r->breakable_depth++;
            while (!r->break_flag && !r->return_flag && !g_unwinding) {
                double cond = s->u.while_.cond ? eval_expr(s->u.while_.cond, r) : 0.0;
                if (!cond) break;
                if (++guard > max_loop_iterations()) {
                    runtime_errorcf(GCL_E_SEM_INFINITE_LOOP, span_of_stmt(s),
                                    "possible infinite loop");
                    /* B34 - inside a `try` the guard is a CATCHABLE error: stop
                       this loop and let the nearest `try` pick the error up off
                       the normal channel. Outside a `try` a runaway loop cannot
                       be recovered from, so the process stops (exit != 0) - the
                       legacy behaviour, unchanged. */
                    if (g_unwinding) break;
                    return -1;
                }
                /* continue: sonraki iterasyona geç (continue_flag'i temizle) */
                r->continue_flag = 0;
                /* One frame per ITERATION: a `defer` in a loop body (braced or
                   not) runs when that iteration ends, not when the loop does. */
                int iter_defer_mark = g_defer_count;
                if (s->u.while_.body->kind == STMT_BLOCK) exec_block(s->u.while_.body, r);
                else exec_stmt(s->u.while_.body, r);
                defers_run_frame(r, iter_defer_mark);
                if (r->continue_flag) r->continue_flag = 0;
                /* try icinde hata olustu: donguden CIK, denetim try sinirina
                   gitsin (aksi halde ayni hata her iterasyonda tekrarlanirdi). */
                if (g_unwinding) break;
            }
            r->break_flag = 0; r->continue_flag = 0;
            r->loop_depth--;
            r->breakable_depth--;
            env_scope_exit(r->env, scope_mark);
            if (g_unwinding) return -1;
            return 0;
        }
        case STMT_FOR: {
            /* for-init değişkeni ("int i = 0" gibi) C'de blok-scope'tur:
               döngü bittiğinde env'den kaldırılır. */
            const char *for_var_name = NULL;
            if (s->u.for_.var) {
                if (s->u.for_.var->kind == AST_EXPR_ASSIGN && s->u.for_.var->left &&
                    s->u.for_.var->left->kind == AST_EXPR_VAR) {
                    for_var_name = s->u.for_.var->left->name;
                } else if (s->u.for_.var->kind == AST_EXPR_VAR) {
                    for_var_name = s->u.for_.var->name;
                }
            }
            /* Aynı isimli değişken döngüden ÖNCE var mı? (for (i = 0; ...) dış değişken) */
            Var *for_existing = for_var_name ? env_find(r->env, for_var_name) : NULL;
            if (s->u.for_.var) eval_expr(s->u.for_.var, r);
            /* Govde blok kapsami: for-init'ten SONRA isaretle; boylece init
               degiskeni korunur, govdede tanimlananlar dongu sonunda silinir. */
            Var *scope_mark = r->env->vars;
            int guard = 0;
            r->loop_depth++;
            r->breakable_depth++;
            while (!r->break_flag && !r->return_flag && !g_unwinding) {
                if (s->u.for_.cond) {
                    double cond = eval_expr(s->u.for_.cond, r);
                    if (!cond) break;
                }
                if (++guard > max_loop_iterations()) {
                    runtime_errorcf(GCL_E_SEM_INFINITE_LOOP, span_of_stmt(s),
                                    "possible infinite loop");
                    /* B34 - see the STMT_WHILE guard above. */
                    if (g_unwinding) break;
                    return -1;
                }
                /* continue: inc'e atla (continue_flag'i temizle) */
                r->continue_flag = 0;
                /* Same per-iteration frame as STMT_WHILE. It is closed BEFORE
                   the increment, so a deferred action observes the state the
                   body left behind (C++ body-scope ordering). */
                int iter_defer_mark = g_defer_count;
                if (s->u.for_.body->kind == STMT_BLOCK) exec_block(s->u.for_.body, r);
                else exec_stmt(s->u.for_.body, r);
                defers_run_frame(r, iter_defer_mark);
                if (r->continue_flag) r->continue_flag = 0;
                if (s->u.for_.inc) eval_expr(s->u.for_.inc, r);
                /* try icinde hata: donguden cik (bkz. STMT_WHILE). */
                if (g_unwinding) break;
            }
            r->break_flag = 0; r->continue_flag = 0;
            r->loop_depth--;
            r->breakable_depth--;
            /* Once GOVDE degiskenlerini sil (env_scope_exit `scope_mark`i
               for-init dugumunde durur). Sonra for-init degiskenini kaldir.
               Sira TERS olursa env_remove_var, scope_mark'in isaret ettigi
               dugumu serbest birakir; env_scope_exit askida kalan isaretciyle
               karsilastirir ve TUM listeyi siler (use-after-free). */
            env_scope_exit(r->env, scope_mark);
            if (for_var_name && !for_existing) env_remove_var(r->env, for_var_name);
            if (g_unwinding) return -1;
            return 0;
        }
        case STMT_RETURN:
            r->return_flag = 1;
            if (s->u.ret.expr && s->u.ret.expr->kind == AST_EXPR_VAR) {
                Var *rv = env_find(r->env, s->u.ret.expr->name);
                if (rv && rv->members) {
                    if (r->return_struct) free_struct_members(r->return_struct);
                    r->return_struct = clone_struct_members(rv->members);
                    r->return_value = 0.0;
                    return 0;
                }
            }
            if (s->u.ret.expr && s->u.ret.expr->kind == AST_EXPR_INIT_LIST) {
                /* return { ... } struct literal — return_init_list'e sakla */
                r->return_init_list = s->u.ret.expr;
                r->return_value = 0.0;
                return 0;
            }
            /* Metin donduren `return` (gcChar / char*). Runner'da metin kanali
               YOKTU: `eval_expr` bir double dondurur ve metin kayboluyordu —
               `gcChar greet() { return "hi"; }` cagrisi 0 veriyordu. */
            if (s->u.ret.expr) {
                const char *ret_text = NULL;
                if (s->u.ret.expr->kind == AST_EXPR_STRING) {
                    ret_text = s->u.ret.expr->str;
                } else if (s->u.ret.expr->kind == AST_EXPR_VAR) {
                    Var *rv = env_find(r->env, s->u.ret.expr->name);
                    if (rv && rv->is_string) ret_text = rv->str;
                }
                if (ret_text) {
                    if (r->return_str) free(r->return_str);
                    r->return_str = strdup(ret_text);
                    r->return_value = 0.0;
                    return 0;
                }
            }
            r->return_exact_kind = 0;
            r->return_value = s->u.ret.expr ? eval_expr(s->u.ret.expr, r) : 0.0;
#if defined(__SIZEOF_FLOAT128__)
            {
                GclQuadValue q;
                if ((r->env->has_quad || is_quad_type(r->return_type)) &&
                    quad_eval(s->u.ret.expr, r, &q) && (q.quad || is_quad_type(r->return_type)) &&
                    quad_format(q.value, r->return_exact))
                    r->return_exact_kind = 3;
            }
#endif
#if defined(__SIZEOF_INT128__)
            if (!r->return_exact_kind) {
                GclWide w;
                if (wide_eval(s->u.ret.expr, r, &w) && (w.wide || is_wide_type(r->return_type))) {
                    if (is_wide_type(r->return_type)) w.uns = !strcmp(r->return_type, "uint128");
                    wide_format(w, r->return_exact);
                    r->return_exact_kind = w.uns ? 2 : 1;
                }
            }
#endif
            return 0;
        case STMT_BREAK:
            /* B31 — dongu/switch DISINDA `break`: blogu sessizce bitirmek
               yerine hata ver (eskiden hata yok, exit 0 idi). */
            if (r->breakable_depth <= 0) {
                runtime_errorf(span_of_stmt(s), "'break' outside a loop or switch");
                return -1;
            }
            r->break_flag = 1;
            return 0;
        case STMT_CONTINUE:
            /* B31 — dongu DISINDA `continue` ayni sekilde sessizdi. */
            if (r->loop_depth <= 0) {
                runtime_errorf(span_of_stmt(s), "'continue' outside a loop");
                return -1;
            }
            r->continue_flag = 1;
            return 0;
        case STMT_SWITCH: {
            /* B31: switch de `break` icin gecerli bir baglamdir (ama `continue`
               degildir — loop_depth artmaz). */
            r->breakable_depth++;
            /* Prefer the parsed condition expression (supports `switch (v + 1)`,
               `switch (f(x))`); fall back to the legacy plain-variable name. */
            double val = s->u.switch_.cond
                             ? eval_expr(s->u.switch_.cond, r)
                             : (s->u.switch_.name ? env_get_num(r->env, s->u.switch_.name) : 0.0);
            int matched = 0;
            for (int i = 0; i < s->u.switch_.case_count; i++) {
                if (!matched && s->u.switch_.case_vals[i]) {
                    double cv = eval_expr(s->u.switch_.case_vals[i], r);
                    if (val == cv) matched = 1;
                }
                if (matched) {
                    if (s->u.switch_.cases[i]) exec_stmt(s->u.switch_.cases[i], r);
                    if (r->break_flag) { r->break_flag = 0; break; }
                    if (r->return_flag) { r->breakable_depth--; return 0; }
                    /* try icinde hata: switch'ten cik (case govdesi yarida kalir). */
                    if (g_unwinding) { r->breakable_depth--; return -1; }
                }
            }
            if (!matched && s->u.switch_.default_case) {
                exec_stmt(s->u.switch_.default_case, r);
                if (r->break_flag) r->break_flag = 0;
            }
            r->breakable_depth--;
            if (g_unwinding) return -1;
            return 0;
        }
        case STMT_TRY: {
            /* try { body } [catch (err) { ... }] [finally { ... }]
               Hata yakalama akisi:
                 1) try govdesi kosar; ic hata olusursa `g_unwinding` ile erken
                    cikilir ve hata global slotta durur.
                 2) catch dali varsa hata YAKALANIR: hata nesnesi `err` adina
                    baglanir (message/code/line/col) ve catch govdesi kosar.
                 3) finally govdesi HER durumda kosar (hata olsa da, catch olsa
                    da). finally icinde olusan YENI hata oncekini EZER.
                 4) Hala cozulmemis bir hata varsa: `error_escalate()` en distaki
                    try'da raporlar — `throw` programi durdurur, siradan runtime
                    hatasi toleransli moda doner. */
            int pending = 0;
            g_try_depth++;
            run_nested(s->u.try_.body, r);
            g_try_depth--;
            /* Native memory faults are fatal to this run. Native state may
               already be damaged, so never execute catch/finally afterward. */
            if (g_native_faulted) { g_unwinding = 1; return -1; }
            int had_error = g_unwinding ? 1 : 0;

            if (had_error) {
                if (s->u.try_.catch_body) {
                    char msg[GCL_ERR_MSG_MAX];
                    snprintf(msg, sizeof(msg), "%s", g_err_msg);
                    int code = g_err_code, eline = g_err_line, ecol = g_err_col;
                    g_unwinding = 0;
                    g_err_valid = 0;
                    /* catch degiskeni KENDI blok kapsaminda yasar: disari sizmaz
                       ve ayni adli bir dis degiskeni kalici olarak bozmaz. */
                    Var *mark = r->env->vars;
                    if (s->u.try_.err_name)
                        bind_error_object(r, s->u.try_.err_name, msg, code, eline, ecol, g_err_len);
                    g_try_depth++;
                    run_cleanup_body(s->u.try_.catch_body, r);
                    g_try_depth--;
                    env_scope_exit(r->env, mark);
                    pending = g_unwinding;   /* catch icinde YENI hata olustu mu? */
                } else {
                    pending = 1;             /* catch yok: hata disari tasinir */
                }
            }

            if (s->u.try_.finally_body) {
                PendingError saved = pending_error_save();
                g_unwinding = 0;
                g_try_depth++;
                run_cleanup_body(s->u.try_.finally_body, r);
                g_try_depth--;
                if (g_unwinding) pending = 1;
                else if (pending) pending_error_restore(&saved);
                pending_error_dispose(&saved);
            }

            g_unwinding = pending;
            if (pending) error_escalate();
            if (g_unwinding) return -1;
            return 0;
        }
        case STMT_THROW: {
            /* throw <expr>; / raise <expr>;
               Metin ifadesi mesaj olur; sayi ifadesi de mesaja yazilir. */
            char msg[GCL_ERR_MSG_MAX];
            GclExpr *v = s->u.throw_.expr;
            if (v) {
                if (v->kind == AST_EXPR_STRING) {
                    snprintf(msg, sizeof(msg), "%s", v->str ? v->str : "");
                } else if (v->kind == AST_EXPR_VAR) {
                    Var *src = env_find(r->env, v->name);
                    if (src && src->is_string && src->str) snprintf(msg, sizeof(msg), "%s", src->str);
                    else snprintf(msg, sizeof(msg), "%.17g", src ? src->num : 0.0);
                } else {
                    snprintf(msg, sizeof(msg), "%.17g", eval_expr(v, r));
                }
            } else {
                snprintf(msg, sizeof(msg), "throw");
            }
            error_capture(msg, GCL_E_SEM_THROW, span_of_stmt(s), 1);
            return -1;   /* yakalanana kadar ya da program durana dek tasinir */
        }
        case STMT_DEFER:
            /* Registration only: the action itself runs when its frame closes
               (block exit or end of the loop iteration). */
            if (!defer_push(s->u.defer_.stmt)) {
                runtime_errorf(span_of_stmt(s), "out of memory while registering 'defer'");
                return -1;
            }
            return 0;
        case STMT_BLOCK:
            return exec_block(s, r);
        case STMT_TYPEDEF: {
            if (s->u.typedef_info.alias_name && s->u.typedef_info.base_type) {
                TypedefDef *td = (TypedefDef *)calloc(1, sizeof(TypedefDef));
                if (td) {
                    td->alias = strdup(s->u.typedef_info.alias_name);
                    td->base = strdup(s->u.typedef_info.base_type);
                    td->next = r->env->typedefs;
                    r->env->typedefs = td;
                }
            }
            return 0;
        }
        case STMT_ENUM: {
            for (int i = 0; i < s->u.enum_info.const_count; i++) {
                env_set_num(r->env, s->u.enum_info.const_names[i], (double)i);
            }
            return 0;
        }
        case STMT_STRUCT_DECL: {
            if (s->u.struct_info.struct_name) {
                StructDef *sd = (StructDef *)calloc(1, sizeof(StructDef));
                if (sd) {
                    sd->name = strdup(s->u.struct_info.struct_name);
                    /* Runnable kendi kopyasÄ±nÄ± alÄ±r — AST deep-free'si bu alanlarÄ± da
                       free ettiÄŸinden, aynÄ± pointer'Ä± paylaÅŸmak dangling'e yol aÃ§ar. */
                    sd->member_count = s->u.struct_info.member_count;
                    if (sd->member_count > 0) {
                        sd->member_names = (char **)calloc((size_t)sd->member_count, sizeof(char *));
                        sd->member_types = (char **)calloc((size_t)sd->member_count, sizeof(char *));
                        for (int mi = 0; mi < sd->member_count; mi++) {
                            sd->member_names[mi] = strdup(s->u.struct_info.member_names[mi]);
                            sd->member_types[mi] = strdup(s->u.struct_info.member_types[mi]);
                        }
                    }
                    sd->next = r->env->structs;
                    r->env->structs = sd;
                }
            }
            return 0;
        }
        case STMT_FUNC_DECL: {
            if (s->u.func_decl.name) {
                FuncDef *fd = (FuncDef *)calloc(1, sizeof(FuncDef));
                if (fd) {
                    fd->name = strdup(s->u.func_decl.name);
                    fd->param_count = s->u.func_decl.param_count;
                    fd->return_type = s->u.func_decl.return_type ? strdup(s->u.func_decl.return_type) : NULL;
                    if (fd->param_count > 0) {
                        /* TURN 26 — one entry per parameter: name + optional
                           type, copied in the SAME loop. The runner can no
                           longer hold a name without its own type slot. */
                        fd->params = (GclParam *)calloc((size_t)fd->param_count, sizeof(GclParam));
                        for (int pi = 0; pi < fd->param_count; pi++) {
                            const GclParam *src = &s->u.func_decl.params[pi];
                            fd->params[pi].name = src->name ? strdup(src->name) : NULL;
                            fd->params[pi].type = src->type ? strdup(src->type) : NULL;
                        }
                    }
                    fd->definition = span_of_stmt(s);
                    fd->body = s->u.func_decl.body; /* body AST'ye ait — deep-free AST'de */
                    fd->next = r->env->funcs;
                    r->env->funcs = fd;
                }
            }
            return 0;
        }
        default:
            return 0;
    }
}

/* ---------- env temizliÄŸi (memory leak) ---------- */
static void env_cleanup(GclEnv *env) {
    if (!env) return;
    for (Var *v = env->vars; v;) {
        Var *nx = v->next;
        if (gcl_debug) fprintf(stderr, "DEBUG cleanup var='%s' members=%p arr_members=%p arr_vals=%p arr_strs=%p arr_count=%d\n",
                v->name?v->name:"?", (void*)v->members, (void*)v->arr_members,
                (void*)v->arr_vals, (void*)v->arr_strs, v->arr_count);
        if (v->name) free(v->name);
        if (v->str) free(v->str);
        if (v->decl_type) free(v->decl_type);
        if (v->members) { if (gcl_debug) fprintf(stderr, "DEBUG free members var='%s' ptr=%p\n", v->name?v->name:"?", (void*)v->members); free_struct_members(v->members); }
        if (v->arr_vals) free(v->arr_vals);
    if (v->arr_strs) {
            for (int i = 0; i < v->arr_count; i++) if (v->arr_strs[i]) free(v->arr_strs[i]);
            free(v->arr_strs);
        }
        if (v->arr_members) {
            for (int i = 0; i < v->arr_count; i++) {
                if (gcl_debug) fprintf(stderr, "DEBUG free arr_members[%d] var='%s' ptr=%p\n", i, v->name?v->name:"?", v->arr_members[i]?(void*)v->arr_members[i]:NULL);
                if (v->arr_members[i]) free_struct_members(v->arr_members[i]);
            }
            free(v->arr_members);
        }
        free(v);
        v = nx;
    }
    for (TypedefDef *td = env->typedefs; td;) { TypedefDef *nx = td->next; free(td->alias); free(td->base); free(td); td = nx; }
    for (StructDef *sd = env->structs; sd;) {
        StructDef *nx = sd->next;
        free(sd->name);
        if (sd->member_names) { for (int mi = 0; mi < sd->member_count; mi++) free(sd->member_names[mi]); free(sd->member_names); }
        if (sd->member_types) { for (int mi = 0; mi < sd->member_count; mi++) free(sd->member_types[mi]); free(sd->member_types); }
        free(sd);
        sd = nx;
    }
    for (FuncDef *fd = env->funcs; fd;) {
        FuncDef *nx = fd->next;
        free(fd->name);
        if (fd->params) {
            /* TURN 26 — each entry owns its name and its optional type. */
            for (int pi = 0; pi < fd->param_count; pi++) {
                free(fd->params[pi].name);
                free(fd->params[pi].type);
            }
            free(fd->params);
        }
        free(fd->return_type);
        free(fd);
        fd = nx;
    }
    /* lib bundles removed; nothing to free here */
    for (NativeModule *nm = env->modules; nm;) { NativeModule *nx = nm->next; free(nm->name); free(nm); nm = nx; }
    for (int i = 0; i < env->extern_dll_count; i++) free(env->extern_dlls[i].dll_name);
    for (int i = 0; i < env->extern_reg_count; i++) { free(env->extern_regs[i].dll_name); free(env->extern_regs[i].func_name); }
}

/* Native callbacks may outlive a run. Invalidate their borrowed host state
   before freeing the environment. */
static void cleanup_active_env(GclEnv *env) {
    trace_release(g_error_trace);
    g_error_trace = NULL;
    g_call_stack = NULL;
    g_active_runner = NULL;
    g_host_api.host = NULL;
    env_cleanup(env);
}

int gcl_run_program(GclProgram *prog,
                    const char *base_dir,
                    const char **native_modules,
                    int native_count,
                    const char **extern_dlls,
                    int extern_dll_count,
                    const char **extern_regs,
                    int extern_reg_count,
                    int argc,
                    char **argv) {
    if (!prog) return -1;
    /* The interpreter uses process-wide state. A second full run cannot
       safely replace an active run; native callbacks use host_call_gcl. */
    if (g_active_runner) {
        fputs("Runtime error: nested GCL runs are not supported\n", stderr);
        return 1;
    }
    gcl_diag_list_clear(rt_diags());
    g_err_hint = NULL;
    trace_release(g_error_trace);
    g_error_trace = NULL;
    g_call_stack = NULL;
    g_call_depth = 0;
    g_max_call_depth = 0;
    init_stack_bounds();
    gcl_runtime_errors = 0;   /* B17: her kosu kendi hata sayaciyla baslar */
    /* try/catch durumu da her kosuda sifirlanir: onceki kosudan kalan bir
       "bekleyen hata" yeni programi etkilememelidir. */
    g_err_msg[0] = '\0';
    g_err_code = 0;
    g_err_line = 0;
    g_err_col = 0;
    g_err_valid = 0;
    g_err_is_throw = 0;
    g_unwinding = 0;
    g_try_depth = 0;
    g_current_stmt_span = span_none();
    g_native_faulted = 0;
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    if (!native_handlers_install()) {
        runtime_errorf(span_none(),
                       "GCL could not install native fault handlers; refusing to run without native crash diagnostics");
        return 1;
    }
#endif
    if (gcl_debug) fprintf(stderr, "gcl_run_program: start\n");
    GclEnv env = { 0 };
    Runner r = { 0 };
    r.env = &env;
    if (base_dir) {
        int n = snprintf(env.base_dir, sizeof(env.base_dir), "%s", base_dir);
        if (n < 0 || (size_t)n + sizeof("/Library") > sizeof(env.base_dir)) {
            runtime_errorf(span_none(), "project directory path is too long");
            return 1;
        }
    }

    /* Host API'yi YÜKLEMEDEN ÖNCE hazırla: native_load modüllere bu tabloyu
       verir, modüller de callback'leri bu yolla çağırır. */
    g_host_api.abi_version = GCL_HOST_ABI_VERSION;
    g_host_api.call_gcl    = host_call_gcl;
    g_host_api.host        = &env;
    g_active_runner        = &r;
    g_tick_count           = 0;

    /* #native ile bildirilen modülleri yükle (Library/ dizininden) */
    for (int i = 0; i < native_count; i++) {
        if (!native_modules[i]) continue;
        /* B27 — YUKLEME ANI TANILAMASI. Eskiden `native_load` basarisiz olunca
           HICBIR SEY soylenmiyordu: hata ancak modulun bir uyesi CAGRILINCA
           stderr'e dusuyordu ve o ana kadar exit kodu 0 kaliyordu. Bozuk bir
           `#native <X>` bildirimi artik program BASLARKEN bildirilir.

           Neden tanilama burada: `native_load` basarisizlikta yalnizca NULL
           DONER ve hicbir sey basmaz (govdesindeki her hata yolu
           `free(m->name); free(m); return NULL;` seklindedir) — cagiranin
           karar vermesi icin sessizlik kasitli bir tasarimdir, cunku
           `call_native_member` ayni modulu TEMBEL olarak yeniden yuklemeyi
           deneyebilir (Math/Stdio/Embed icin). */
        if (!native_load(&env, native_modules[i])) {
            if (g_native_load_error[0])
                runtime_errorcf(GCL_E_SEM_NATIVE_LOAD, span_none(),
                                "could not load module '%s': %s", native_modules[i], g_native_load_error);
            else
                runtime_errorcf(GCL_E_SEM_UNKNOWN_MODULE, span_none(),
                                "unknown module '%s' (#native) - module could not be loaded",
                                native_modules[i]);
        }
    }
    /* NOTE: #lib/.gclib support removed — do not load GCL library bundles here. */

    /* #extern DLL'leri yükle */
    for (int i = 0; i < extern_dll_count; i++) {
        if (extern_dlls[i]) extern_dll_load(&env, extern_dlls[i]);
    }
    /* #register kayıtlarını parse et */
    for (int i = 0; i < extern_reg_count; i++) {
        if (extern_regs[i]) extern_register_parse(&env, extern_regs[i]);
    }

    /* Önce fonksiyon ve typedef/enum/struct tanımlarını topla,
       sonra gövdeyi çalıştır — çünkü bildirimden önce çağrılabilir. */
    for (int i = 0; i < prog->count; i++) {
        GclStmt *s = prog->stmts[i];
        if (s && (s->kind == STMT_FUNC_DECL || s->kind == STMT_TYPEDEF ||
                  s->kind == STMT_ENUM || s->kind == STMT_STRUCT_DECL)) {
            exec_stmt(s, &r);
        }
    }
    /* Program scope: a file-level `defer` runs when the program finishes.
       Top-level statements run through this plain loop rather than exec_block,
       so this is the frame their registrations belong to. `g_defer_count` is
       reset first so a previous run in the same process cannot leak into this
       one (the IDE and the test harness both call gcl_run_program repeatedly). */
    g_defer_count = 0;
    int top_defer_mark = g_defer_count;
    for (int i = 0; i < prog->count; i++) {
        GclStmt *s = prog->stmts[i];
        if (s && (s->kind == STMT_FUNC_DECL || s->kind == STMT_TYPEDEF ||
                  s->kind == STMT_ENUM || s->kind == STMT_STRUCT_DECL)) {
            continue;
        }
        if (exec_stmt(s, &r) != 0) {
            /* Hata ZATEN raporlandiysa (ya da `throw` ile uretildiyse) ikinci bir
               ic-iz satiri basmak kullaniciyi yaniltir: gercek mesaj stderr'de
               duruyor. Yalnizca ACIKLANAMAYAN bir -1 icin ek satir basilir. */
            if (!g_err_valid && gcl_runtime_errors == 0)
                runtime_errorf(span_of_stmt(s), "top-level statement %d (kind=%d) returned error",
                               i, (int)(s ? s->kind : (GclStmtKind)-1));
            cleanup_active_env(&env);
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
            native_handlers_restore();
#endif
            /* DIKKAT: bu satir eskiden `gcl_debug` kapisi OLMADAN basiliyordu.
               `-debug` verilmese bile kullanicinin stderr'ine bir IC iz dusuyordu
               (golden test ciktilarinda da goruluyordu: "gcl_run_program: returning
               -1 due to top-level stmt"). Diger tum debug ciktisi gcl_debugf() ile
               kapili oldugu icin bu satir da ayni kapiya baglandi. */
            if (gcl_debug) fprintf(stderr, "gcl_run_program: returning -1 due to top-level stmt\n");
            return -1;
        }
        if (g_native_faulted) {
            cleanup_active_env(&env);
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
            native_handlers_restore();
#endif
            return 1;
        }
        if (r.return_flag) break;
    }

    /* main() varsa otomatik çağır — argc/argv parametrelerini bağla */
    env.arg_count = argc;
    env.arg_vals = argv;
    FuncDef *main_fd = find_func(&env, "main");
    int main_rc = 0;
    if (main_fd) {
        Runner sub;
        memcpy(&sub, &r, sizeof(sub));
        sub.return_flag = 0;
        sub.return_value = 0;
        sub.break_flag = 0;
        sub.continue_flag = 0;
        /* B31: main() de dongu baglamini devralmaz. */
        sub.loop_depth = 0;
        sub.breakable_depth = 0;
        /* argc parametresi */
        if (main_fd->param_count > 0) env_set_num(&env, main_fd->params[0].name, (double)argc);
        int rc = 0;
        RuntimeCallFrame main_frame = { main_fd->name, span_none(), main_fd->definition,
                                        g_call_stack, NULL, GCL_FRAME_ENTRY };
        g_call_stack = &main_frame;
        if (main_fd->body && main_fd->body->kind == STMT_BLOCK) rc = exec_block(main_fd->body, &sub);
        else if (main_fd->body) rc = exec_stmt(main_fd->body, &sub);
        g_call_stack = main_frame.previous;
        /* B17 — main()'in donus degeri artik YOK SAYILMIYOR: exit code olur.
           exec_stmt/exec_block -1 donerse (guard/erken hata) 1'e eslenir. */
        if (rc != 0) main_rc = 1;
        else if (sub.return_value != 0) main_rc = (int)sub.return_value;
    }

    if (g_native_faulted) {
        cleanup_active_env(&env);
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
        native_handlers_restore();
#endif
        return 1;
    }

    /* Run program-level deferred actions now: after main(), while the globals
       they may reference are still alive. */
    defers_run_frame(&r, top_defer_mark);

    cleanup_active_env(&env);
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    native_handlers_restore();
#endif
    /* B17 — yakalanmamis runtime hatasi varsa exit code ≠ 0. Eskiden her hata
       stderr'e yazilip program 0 ile cikiyordu; CI/IDE hatayi goremiyordu. */
    if (gcl_runtime_errors > 0) {
        if (gcl_debug) fprintf(stderr, "gcl_run_program: %d runtime error(s)\n", gcl_runtime_errors);
        return 1;
    }
    if (main_rc != 0) {
        if (gcl_debug) fprintf(stderr, "gcl_run_program: main returned %d\n", main_rc);
        return main_rc;
    }
    if (gcl_debug) fprintf(stderr, "gcl_run_program: return 0\n");
    return 0;
}
