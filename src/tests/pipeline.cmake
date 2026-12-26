file(MAKE_DIRECTORY "${TEST_DIR}")
function(check_case name expected)
    execute_process(COMMAND "${GCL}" -run "${TEST_DIR}/${name}.gcsf"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 30)
    if(ARGC GREATER 2)
        string(FIND "${error}" "${ARGV2}" found)
        if(found EQUAL -1)
            message(FATAL_ERROR "${name}: missing diagnostic ${ARGV2}\n${error}")
        endif()
    endif()
    if(NOT "${result}" STREQUAL "${expected}")
        message(FATAL_ERROR "${name}: exit ${result}, expected ${expected}\n${output}\n${error}")
    endif()
endfunction()
file(WRITE "${TEST_DIR}/inactive.gcsf" [====[
#native <Math>
#if 0
#native <MissingModule>
#define LEAK 1
#include "missing.gcsf"
#endif
#ifdef LEAK
#error inactive macro leaked
#endif
int main() { return 7; }
]====])
file(WRITE "${TEST_DIR}/nested.gcsf" [====[#native <Math>
]====])
file(WRITE "${TEST_DIR}/include.gcsf" [====[#include "nested.gcsf"
int main() { return Math.sqrt(81); }
]====])
file(WRITE "${TEST_DIR}/missing.gcsf" [====[#native <MissingModule>
int main() { return 0; }
]====])
string(REPEAT "// padding xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\n" 301 padding)
file(WRITE "${TEST_DIR}/large.gcsf" "${padding}int value = 42;\n")
file(WRITE "${TEST_DIR}/large-main.gcsf" [====[#native <Math>
#include "large.gcsf"
int main() { return value; }
]====])
file(WRITE "${TEST_DIR}/precedence.gcsf" [====[#if 1 * 2 + 3 == 5
int main() { return 23; }
#else
int main() { return 1; }
#endif
]====])
file(WRITE "${TEST_DIR}/fraction.gcsf" [====[#if 1 % 0.5
int main() { return 1; }
#else
int main() { return 0; }
#endif
]====])
file(WRITE "${TEST_DIR}/short.gcsf" [====[#if 1 || 1 / 0
int main() { return 17; }
#endif
]====])
string(REPEAT "(" 300 left)
string(REPEAT ")" 300 right)
file(WRITE "${TEST_DIR}/expr-depth.gcsf" "#if ${left}1${right}\nint main() { return 77; }\n#endif\n")
file(WRITE "${TEST_DIR}/zero.gcsf" [====[#if 1 % 0
int main() { return 1; }
#endif
]====])
file(WRITE "${TEST_DIR}/depth.gcsf" [====[#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 1
#if 0
int main() { return 77; }
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
]====])
file(WRITE "${TEST_DIR}/unclosed.gcsf" [====[#if 1
int main() { return 77; }
]====])
file(WRITE "${TEST_DIR}/native-path.gcsf" [====[#native <../outside>
int main() { return 0; }
]====])
string(REPEAT " " 4096 padding)
file(WRITE "${TEST_DIR}/long.gcsf" "//${padding}#error injected\nint main() { return 0; }\n")

check_case(inactive 7)
check_case(include 9)
check_case(missing 1 [====[unknown module 'MissingModule']====])
check_case(large-main 42)
check_case(precedence 23)
check_case(fraction 0)
check_case(short 17)
check_case(expr-depth 1 [====[invalid preprocessor condition]====])
check_case(zero 1 [====[invalid preprocessor condition]====])
check_case(depth 1 [====[conditional depth limit]====])
check_case(unclosed 1 [====[unterminated preprocessor conditional]====])
check_case(native-path 1 [====[invalid native module name]====])
check_case(long 1 [====[exceeds the preprocessor limit]====])
