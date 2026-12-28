file(MAKE_DIRECTORY "${TEST_DIR}")

function(check_semantic name expected code)
    execute_process(COMMAND "${GCL}" -run "${TEST_DIR}/${name}.gcsf"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 15)
    if(NOT "${result}" STREQUAL "${expected}")
        message(FATAL_ERROR "${name}: exit ${result}, expected ${expected}\n${output}\n${error}")
    endif()
    if(NOT "${code}" STREQUAL "")
        string(FIND "${error}" "${code}" found)
        if(found EQUAL -1)
            message(FATAL_ERROR "${name}: missing ${code}\n${error}")
        endif()
    endif()
endfunction()

file(WRITE "${TEST_DIR}/break.gcsf" [====[
int main() {
    if (0) { break; }
    return 0;
}
]====])
file(WRITE "${TEST_DIR}/continue.gcsf" [====[
int main() {
    switch (1) {
        case 1: continue;
    }
    return 0;
}
]====])
file(WRITE "${TEST_DIR}/param.gcsf" [====[
int f(int x, int x) { return x; }
int main() { return 0; }
]====])
file(WRITE "${TEST_DIR}/duplicate.gcsf" [====[
int f() { return 1; }
int f() { return 2; }
int main() { return 0; }
]====])
file(WRITE "${TEST_DIR}/valid.gcsf" [====[
int main() {
    int i = 0;
    while (i < 3) {
        i = i + 1;
        switch (i) {
            case 1: continue;
            default: break;
        }
        if (i == 3) { break; }
    }
    return 0;
}
]====])
file(WRITE "${TEST_DIR}/const_write.gcsf" [====[
int main() {
    const int score = 3;
    score++;
    return 0;
}
]====])
file(WRITE "${TEST_DIR}/array_size.gcsf" [====[
int main() {
    int values[2] = {1, 2, 3};
    return 0;
}
]====])
file(WRITE "${TEST_DIR}/shadow.gcsf" [====[
int main() {
    const int score = 3;
    {
        int score = 4;
        score++;
    }
    return 0;
}
]====])
file(WRITE "${TEST_DIR}/arity.gcsf" [====[
int main() {
    if (0) { return add(1); }
    return 0;
}
int add(int a, int b) {
    return a + b;
}
]====])
file(WRITE "${TEST_DIR}/forward.gcsf" [====[
int main() {
    return add(1, 2) - 3;
}
int add(int a, int b) {
    return a + b;
}
]====])
file(WRITE "${TEST_DIR}/nested.gcsf" [====[
int f(int a) { return a; }
int main() {
    int f(int a, int b) { return a + b; }
    return f(1, 2) - 3;
}
]====])
check_semantic(break 1 GCL3015)
check_semantic(continue 1 GCL3015)
check_semantic(param 1 GCL3023)
check_semantic(duplicate 1 GCL3022)
check_semantic(valid 0 "")
check_semantic(const_write 1 GCL3004)
check_semantic(array_size 1 GCL3021)
check_semantic(shadow 0 "")
check_semantic(arity 1 GCL3007)
check_semantic(forward 0 "")
check_semantic(nested 0 "")

file(WRITE "${TEST_DIR}/switch_colon.gcsf" [====[
int main() {
    switch (1) { case 1 return 7; default: return 0; }
}
]====])
file(WRITE "${TEST_DIR}/switch_default.gcsf" [====[
int main() {
    switch (1) { default: return 2; default: return 3; }
}
]====])
file(WRITE "${TEST_DIR}/switch_open.gcsf" [====[
int main() { switch (1) case 1: return 0; }
]====])
check_semantic(switch_colon 1 "expected ':' after case")
check_semantic(switch_default 1 "duplicate default")
check_semantic(switch_open 1 "expected '{' after switch")

file(WRITE "${TEST_DIR}/scope_index.gcsf" [====[
int f(int x) {
    int tempval = x + 1;
    return tempval;
}
int main() {
    int x = 7;
    int total = f(2);
    {
        int x = 11;
        total = total + x;
    }
    total = total + x + f(3);
    return total - 25;
}
]====])
check_semantic(scope_index 0 "")

if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    file(WRITE "${TEST_DIR}/small_stack.gcsf" [====[
int recurse(int n) { return recurse(n + 1); }
int main() { return recurse(0); }
]====])
    execute_process(
        COMMAND sh -c "ulimit -c 0; ulimit -s 1024; exec \"\$1\" -run \"\$2\"" sh "${GCL}" "${TEST_DIR}/small_stack.gcsf"
        RESULT_VARIABLE stack_result OUTPUT_VARIABLE stack_out ERROR_VARIABLE stack_err TIMEOUT 15)
    if(NOT "${stack_result}" STREQUAL "1" OR NOT stack_err MATCHES "GCL3016")
        message(FATAL_ERROR "small stack: ${stack_result}\n${stack_out}\n${stack_err}")
    endif()
endif()
