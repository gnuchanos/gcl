#!/bin/sh
set -eu

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO=$(CDPATH= cd -- "$HERE/../.." && pwd)
GCL_BIN=${GCL_BIN:-"$REPO/_temp/language-build/gnuLinux/gcl"}
TMP=$(mktemp -d "${TMPDIR:-/tmp}/gcl-native-crash.XXXXXX")
REPORT="$TMP/report"
cleanup() { rm -rf "$TMP"; }
trap cleanup EXIT HUP INT TERM

if [ ! -x "$GCL_BIN" ]; then
    printf 'GCL executable not found: %s\n' "$GCL_BIN" >&2
    exit 2
fi
mkdir -p "$TMP/Library"
cc -std=c11 -fPIC -shared -I "$REPO/src/include" \
    "$HERE/native_crash_fixture.c" -o "$TMP/Library/NativeCrash.so"
cat >"$TMP/vector-arguments.gcsf" <<'GCSF'
#native <NativeCrash>
int main() {
    return NativeCrash.CheckVector((Raylib.Vector3){1, 2, 3},
        (Raylib.Vector3){0.70, 0.70, 0.70},
        NativeCrash.Color(68, 181, 232, 255));
}
GCSF
"$GCL_BIN" -run "$TMP/vector-arguments.gcsf" >"$REPORT" 2>&1 || {
    cat "$REPORT" >&2
    echo "compound Vector3 arguments were not flattened into seven native values" >&2
    exit 1
}
cat >"$TMP/short-sphere-arguments.gcsf" <<'GCSF'
#native <Raylib>
int main() {
    Raylib.DrawSphere();
    Raylib.DrawSphereEx();
    Raylib.DrawSphereWires();
    return 0;
}
GCSF
"$GCL_BIN" -run "$TMP/short-sphere-arguments.gcsf" >"$REPORT" 2>&1 || {
    cat "$REPORT" >&2
    echo "Raylib sphere wrappers did not safely reject short argument lists" >&2
    exit 1
}

cat >"$TMP/crash.gcsf" <<'GCSF'
#native <NativeCrash>
int main() {
    NativeCrash.Crash();
    return 0;
}
GCSF

status=0
"$GCL_BIN" -run "$TMP/crash.gcsf" >"$REPORT" 2>&1 || status=$?
[ "$status" -ne 0 ] || { cat "$REPORT" >&2; echo "native crash unexpectedly succeeded" >&2; exit 1; }
grep -Fq 'native call NativeCrash.Crash terminated with SIGSEGV' "$REPORT"
grep -Fq 'native code accessed invalid or expired memory' "$REPORT"
grep -Fq 'at 3:' "$REPORT"
if grep -Eq 'Segmentation fault|0x[0-9a-fA-F]+' "$REPORT"; then
    cat "$REPORT" >&2
    echo "native crash report leaked a raw process fault line/address" >&2
    exit 1
fi

cat >"$TMP/try.gcsf" <<'GCSF'
#native <NativeCrash>
int main() {
    try {
        NativeCrash.Crash();
    } catch (err) {
        Stdio.printf("CAUGHT_NATIVE_CRASH\n");
    } finally {
        Stdio.printf("FINALLY_AFTER_NATIVE_CRASH\n");
    }
    return 0;
}
GCSF
status=0
"$GCL_BIN" -run "$TMP/try.gcsf" >"$REPORT" 2>&1 || status=$?
[ "$status" -ne 0 ] || { cat "$REPORT" >&2; echo "fatal native error was caught" >&2; exit 1; }
grep -Fq 'native call NativeCrash.Crash terminated with SIGSEGV' "$REPORT"
if grep -Eq 'CAUGHT_NATIVE_CRASH|FINALLY_AFTER_NATIVE_CRASH' "$REPORT"; then
    cat "$REPORT" >&2
    echo "interpreter continued after a fatal native crash" >&2
    exit 1
fi
printf 'Native crash diagnostics passed.\n'
