#include "gcl_value_types.h"
#include <limits.h>
#include <math.h>
#include <string.h>

/* Narrow `val` to a long long with a DEFINED result for inf/nan, and with the
   DECLARED type's own bounds wherever the C conversion is undefined.

   Two regimes, and the line between them is exactly where C stops defining the
   answer (TURN 43):

   1. -2^63 <= val < 2^63 -- `(long long)val` is DEFINED, so GCL follows C and
      nothing here interferes: the caller's cast performs the C conversion, so
      `int8 = 200` is -56, `uint8 = -1` is 255, `uint64 = -1` is 2^64-1.
   2. |val| >= 2^63 -- `(long long)val` is UNDEFINED BEHAVIOUR (on x86-64
      cvttsd2si yields INT64_MIN, so a POSITIVE overflow came back NEGATIVE).
      TURN 31 clamped here, but only to `long long`, and the declared type's
      cast then took the LOW BITS of that clamp: the sign-flip TURN 31 removed
      at int64 survived one level down -- `char x = 1e30` printed -1 and
      `int x = 1e30` printed -1 -- while `uint64 x = -1e30` printed
      +9.2233720368547758e+18 instead of 0. The clamp now uses the DECLARED
      TYPE's own bounds, so a value too large for its type saturates to that
      type's ceiling: `int8 = 1e30` is 127, `int = 1e30` is 2147483647,
      `uint64 = -1e30` is 0.

   Non-finite (inf/nan) narrows to 0: the GCL3008 diagnostic is what reports the
   error, the stored value only has to be predictable. Float/double targets are
   NOT affected -- they keep IEEE inf/nan (see the float branches).

   2^63 is written as a double ON PURPOSE: it is exactly representable, while
   the integer constant LLONG_MAX (2^63-1) would round back UP to 2^63 as a
   double and make the comparison useless. `val < -2^63` (not <=) because -2^63
   itself IS representable in long long and belongs to regime 1. */
#define GCL_LL_TWO63      9223372036854775808.0    /*  2^63 exact, as a double */
#define GCL_LL_NEG_TWO63 (-9223372036854775808.0)  /* -2^63 exact, as a double */

/* The declared integer type's own floor and ceiling, carried as the long long
   BIT PATTERN that saturates to it. Unsigned 64-bit types are why the ceiling
   is a pattern and not a value: the largest uint64 has no positive long long
   spelling, so its ceiling is -1 (all ones) and the caller's `(unsigned long
   long)` cast turns it into 2^64-1 -- exactly as it does for a real value. */
typedef struct {
    long long lo;
    long long hi;
} GclIntBounds;

/* 1 when `decl_type` is an integer type this runner narrows; `out` then holds
   its bounds. A type that is NOT an integer (float, double, gcChar, a struct, a
   typedef alias) answers 0 and is narrowed by its own branch instead. */
static int int_type_bounds(const char *decl_type, GclIntBounds *out) {
    if (!decl_type || !decl_type[0]) return 0;
    /* signed -- as wide as the C type the matching branch down below casts to */
    if (strcmp(decl_type, "int8") == 0)  { out->lo = -128L;   out->hi = 127L;   return 1; }
    if (strcmp(decl_type, "int16") == 0) { out->lo = -32768L; out->hi = 32767L; return 1; }
    if (strcmp(decl_type, "char") == 0)  { out->lo = -128L;   out->hi = 127L;   return 1; }
    if (strcmp(decl_type, "int64") == 0 || strcmp(decl_type, "int128") == 0 ||
        strcmp(decl_type, "long long") == 0 || strcmp(decl_type, "long long int") == 0) {
        out->lo = LLONG_MIN; out->hi = LLONG_MAX; return 1;
    }
    if (strcmp(decl_type, "int32") == 0 || strcmp(decl_type, "int") == 0 ||
        strcmp(decl_type, "long") == 0 || strcmp(decl_type, "long int") == 0 ||
        strcmp(decl_type, "unsigned") == 0 || strcmp(decl_type, "unsigned int") == 0 ||
        strcmp(decl_type, "unsigned long") == 0) {
        /* The C basics AND their unsigned spellings. Every one of them is
           narrowed through the SAME `(int)` cast below, so `unsigned int` is
           32-bit here. Giving `unsigned` a real unsigned range is a SEPARATE
           decision and cannot be made in this branch alone: regime 1 follows C,
           and C says `(unsigned)-1` is 2^32-1, which the DEFINED path would
           have to change too. Left as it is, on purpose. */
        out->lo = -2147483648L; out->hi = 2147483647L; return 1;
    }
    if (strcmp(decl_type, "short") == 0 || strcmp(decl_type, "short int") == 0) {
        out->lo = -32768L; out->hi = 32767L; return 1;
    }
    /* unsigned */
    if (strcmp(decl_type, "uint8") == 0)  { out->lo = 0L; out->hi = 255L;        return 1; }
    if (strcmp(decl_type, "uint16") == 0) { out->lo = 0L; out->hi = 65535L;      return 1; }
    if (strcmp(decl_type, "uint32") == 0) { out->lo = 0L; out->hi = 4294967295L; return 1; }
    if (strcmp(decl_type, "uint64") == 0 || strcmp(decl_type, "uint128") == 0) {
        out->lo = 0L;
        out->hi = -1L;   /* all ones -- 2^64-1 through the (unsigned long long) cast */
        return 1;
    }
    return 0;
}

static long long gcl_to_ll(double val, const char *decl_type) {
    if (!isfinite(val)) return 0;
    if (val >= GCL_LL_NEG_TWO63 && val < GCL_LL_TWO63)
        return (long long)val;                    /* regime 1: C is defined */
    GclIntBounds b;
    if (!int_type_bounds(decl_type, &b))
        return val > 0 ? LLONG_MAX : LLONG_MIN;   /* not an integer type here */
    return val > 0 ? b.hi : b.lo;                 /* regime 2: the declared type's bound */
}

/* TURN 34 - may the exact-lexeme mirror be kept for this literal?

   `uint64`/`uint128` keep a mirror of the literal's EXACT text so that a value
   beyond 2^53 can print its digits instead of a double's rounded ones (see the
   declaration path below). Two gates decide whether keeping it is truthful.

   1. The text must BE an integer spelling. A lexeme carrying a point, an
      exponent or a suffix (`1e18`, `10.0`, `9007199254740993u`) is not one:
      keeping it would print `1e18` for a `uint64` that stores
      1000000000000000000 - the "one value, two texts" wart this gate exists to
      prevent. Exponent literals only reach here at all because the lexer now
      accepts them (TURN 33).

   2. The written DIGITS must fit the type. The old gate compared the parsed
      double against 2^63, and a double cannot answer this question: both
      18446744073709551615 and 18446744073709551616 parse to the SAME double
      2^64, yet only the first is a `uint64`; and 12345678901234567890 - a
      perfectly good `uint64` - was dropped and printed as 1.2345678901234567e+19
      even though it WAS stored exactly. So the comparison is a decimal
      digit-string compare against the type's own ceiling.

   `uint64` and `uint128` share that ceiling: the interpreter stores both through
   the SAME 64-bit gate (`truncate_to_declared_type` casts both to
   `unsigned long long`; the "128" in the name is aspirational - see
   simple_doc.md), so a uint128 literal above 2^64-1 is saturated just like a
   uint64 one and must not keep its mirror either. Negative values cannot reach
   this function: the lexer only produces digits, and a leading '-' is a
   separate unary operator. */
#define GCL_UINT64_MAX_DIGITS "18446744073709551615"

int unsigned_mirror_digits_fit(const char *lex, const char *decl_type) {
    if (!lex || !lex[0] || !decl_type) return 0;
    if (strcmp(decl_type, "uint64") != 0 && strcmp(decl_type, "uint128") != 0) return 0;
    /* (1) an integer spelling: decimal digits only */
    for (const char *q = lex; *q; q++) {
        if (*q < '0' || *q > '9') return 0;
    }
    /* (2) the value fits: compare digit strings; leading zeros are not significant */
    const char *p = lex;
    while (*p == '0') p++;
    if (!*p) return 1;                       /* the value 0 */
    const char *maxd = GCL_UINT64_MAX_DIGITS;
    size_t len = strlen(p), maxlen = strlen(maxd);
    if (len != maxlen) return len < maxlen;
    return strcmp(p, maxd) <= 0;
}

/* THE single narrowing choke point: it is named in exactly ONE forward
   declaration and every storage path in this file reaches it (declaration,
   plain assignment, compound assignment, compound-literal leaves, struct
   members, array elements, cast). A value is a double; this gives each declared
   type its own width on top of it.

   WIDTHS, stated here because three of the spellings are WIDER-NAMING THAN THE
   STORAGE (TURN 43, documented in simple_doc.md):
     int8/int16/int32/int64    REAL - 1/2/4/8 bytes, C conversion at regime 1
     uint8/uint16/uint32/uint64 REAL
     int128 / uint128          ALIASES of int64 / uint64. There is no 128-bit
                               arithmetic in the interpreter - the stored value
                               is an IEEE double, which is already only exact to
                               2^53 - so a "128-bit" type would hold exactly the
                               same bits as its 64-bit neighbour. They are
                               accepted as spellings and narrowed identically.
     float16 / float32         ALIASES of `float` (4 bytes)
     float64 / double          the stored form itself
     float128                  ALIAS of `double`
     bool                      0/1
   `int`/`long`/`short`/`char` and their unsigned spellings are C's basics; each
   casts to the C type named in its branch (see int_type_bounds for the note on
   `unsigned` being narrowed through `int`). */
double truncate_to_declared_type(double val, const char *decl_type) {
    if (!decl_type || !decl_type[0]) return val;
    /* bool → 0/1 */
    if (strcmp(decl_type, "bool") == 0) return val != 0.0 ? 1.0 : 0.0;
    /* signed integers. gcl_to_ll takes the type so that a value outside long
       long saturates to THIS type's ceiling instead of taking the low bits of
       a long long clamp. */
    if (strcmp(decl_type, "int8") == 0) return (double)(signed char)gcl_to_ll(val, decl_type);
    if (strcmp(decl_type, "int16") == 0) return (double)(short)gcl_to_ll(val, decl_type);
    if (strcmp(decl_type, "int32") == 0) return (double)(int)gcl_to_ll(val, decl_type);
    if (strcmp(decl_type, "int64") == 0) return (double)gcl_to_ll(val, decl_type);
    if (strcmp(decl_type, "int128") == 0) return (double)gcl_to_ll(val, decl_type);
    /* unsigned integers */
    if (strcmp(decl_type, "uint8") == 0) return (double)(unsigned char)gcl_to_ll(val, decl_type);
    if (strcmp(decl_type, "uint16") == 0) return (double)(unsigned short)gcl_to_ll(val, decl_type);
    if (strcmp(decl_type, "uint32") == 0) return (double)(unsigned int)gcl_to_ll(val, decl_type);
    if (strcmp(decl_type, "uint64") == 0) return (double)(unsigned long long)gcl_to_ll(val, decl_type);
    if (strcmp(decl_type, "uint128") == 0) return (double)(unsigned long long)gcl_to_ll(val, decl_type);
    /* float tipleri — float16/float32 collapse to a 4-byte float, and
       float128 collapses to the 8-byte double that IS the storage. The
       branches name them so the widths are stated in the code rather than
       falling out of the default `return val`. */
    if (strcmp(decl_type, "float") == 0 || strcmp(decl_type, "float32") == 0 || strcmp(decl_type, "float16") == 0)
        return (double)(float)val;
    if (strcmp(decl_type, "float64") == 0 || strcmp(decl_type, "double") == 0 ||
        strcmp(decl_type, "float128") == 0)
        return val;
    /* B3 — C'nin TEMEL tam sayı tipleri. Eskiden yalnızca int8..int128 /
       uint8..uint128 tanınıyordu; `int`/`long`/`short`/`char` listede yoktu ve
       değer double olarak saklanıyordu: `int c = 7 / 2;` → 3.5 (C'de 3). */
    if (strcmp(decl_type, "int") == 0 || strcmp(decl_type, "long") == 0 ||
        strcmp(decl_type, "long int") == 0 || strcmp(decl_type, "unsigned") == 0 ||
        strcmp(decl_type, "unsigned int") == 0 || strcmp(decl_type, "unsigned long") == 0)
        return (double)(int)gcl_to_ll(val, decl_type);
    if (strcmp(decl_type, "short") == 0 || strcmp(decl_type, "short int") == 0)
        return (double)(short)gcl_to_ll(val, decl_type);
    if (strcmp(decl_type, "char") == 0) return (double)(signed char)gcl_to_ll(val, decl_type);
    if (strcmp(decl_type, "long long") == 0 || strcmp(decl_type, "long long int") == 0)
        return (double)gcl_to_ll(val, decl_type);
    return val;
}

/* The width, in bytes, of one stored value of a declared type -- the number
   `sizeof(T)` reports (TURN 43).

   It is derived from the SAME fact truncate_to_declared_type narrows with, and
   that is the whole point of having it here: the runtime value is a double, and
   each sized type keeps the C width of the cast it narrows through. So the
   "128-bit" names report 8 and `float16` reports 4 -- see the WIDTHS note above
   truncate_to_declared_type.

   One table, so `sizeof(uint128)` cannot disagree with what a `uint128`
   declaration actually stores. The list used to live inside the sizeof branch
   of eval_expr and had drifted in exactly the two places you would expect: the
   three "128-bit" names claimed 16 bytes while the interpreter stores 8, and
   `float16` was missing altogether so it fell through to the double default.

   Returns 0 for a name that is not a sized type (gcChar, a struct, a module
   type, a typo); the caller keeps its own default. */
int decl_type_size(const char *t) {
    if (!t || !t[0]) return 0;
    if (strcmp(t, "bool") == 0 || strcmp(t, "char") == 0 ||
        strcmp(t, "int8") == 0 || strcmp(t, "uint8") == 0) return 1;
    if (strcmp(t, "short") == 0 || strcmp(t, "short int") == 0 ||
        strcmp(t, "int16") == 0 || strcmp(t, "uint16") == 0) return 2;
    /* `unsigned`/`unsigned long` are narrowed through `(int)` (see
       int_type_bounds), so they are 4 here for the same reason. */
    if (strcmp(t, "int") == 0 || strcmp(t, "int32") == 0 || strcmp(t, "uint32") == 0 ||
        strcmp(t, "long") == 0 || strcmp(t, "long int") == 0 ||
        strcmp(t, "unsigned") == 0 || strcmp(t, "unsigned int") == 0 ||
        strcmp(t, "unsigned long") == 0 ||
        strcmp(t, "float") == 0 || strcmp(t, "float32") == 0 ||
        strcmp(t, "float16") == 0) return 4;
    /* int128/uint128/float128 are ALIASES of the 8-byte types they narrow
       through, so they report 8. `long double` has no narrowing branch at all
       (it is not one of the lexer's sized type names), so a value declared that
       way is simply the stored double -- also 8. */
#if defined(__SIZEOF_FLOAT128__)
    if (strcmp(t, "float128") == 0) return 16;
#endif
#if defined(__SIZEOF_INT128__)
    if (strcmp(t, "int128") == 0 || strcmp(t, "uint128") == 0) return 16;
#endif
    if (strcmp(t, "long long") == 0 || strcmp(t, "long long int") == 0 ||
        strcmp(t, "int64") == 0 || strcmp(t, "uint64") == 0 ||
        strcmp(t, "int128") == 0 || strcmp(t, "uint128") == 0 ||
        strcmp(t, "double") == 0 || strcmp(t, "float64") == 0 ||
        strcmp(t, "float128") == 0 || strcmp(t, "long double") == 0) return 8;
    return 0;
}

