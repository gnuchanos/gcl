file(MAKE_DIRECTORY "${TEST_DIR}")
file(WRITE "${TEST_DIR}/aliases.gcsf" [====[
typedef && AND;
typedef ^ XOR;
typedef << LEFT_SHIFT;
int main() {
    int a = 10; int b = 30;
    if (!(a < b AND a != b)) { return 1; }
    if ((a XOR b) != 20) { return 2; }
    if ((a LEFT_SHIFT 2) != 40) { return 3; }
    return 0;
}
]====])
execute_process(COMMAND "${GCL}" -run "${TEST_DIR}/aliases.gcsf" RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 30)
if(NOT "${result}" STREQUAL "0" OR NOT "${output}" STREQUAL [====[]====] OR NOT "${error}" STREQUAL "")
    message(FATAL_ERROR "aliases: exit ${result}\n${output}\n${error}")
endif()
file(WRITE "${TEST_DIR}/sizes.gcsf" [====[
struct Item { int id; };
int main() {
    struct Item items[3] = {{1},{2},{3}};
    if (sizeof(items) / sizeof(items[0]) != 3) { return 4; }
    char a[5] = {'a','b','c','d','e'};
    char rows[3][20] = {"a", "b", "c"};
    int nums[5] = {1,2,3,4,5};
    if (sizeof(a) != 5 || sizeof(a[0]) != 1) { return 1; }
    if (sizeof(rows) != 60 || sizeof(rows[0]) != 20) { return 2; }
    if (sizeof(nums) != 20 || sizeof(nums[0]) != 4) { return 3; }
    return 0;
}
]====])
execute_process(COMMAND "${GCL}" -run "${TEST_DIR}/sizes.gcsf" RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 30)
if(NOT "${result}" STREQUAL "0" OR NOT "${output}" STREQUAL [====[]====] OR NOT "${error}" STREQUAL "")
    message(FATAL_ERROR "sizes: exit ${result}\n${output}\n${error}")
endif()
file(WRITE "${TEST_DIR}/wide.gcsf" [====[
#native <Stdio>
uint128 identity(uint128 x) { return x; }
int main() {
    uint128 x = 340282366920938463463374607431768211455;
    int128 y = -170141183460469231731687303715884105728;
    uint128 values[2] = {18446744073709551616, 0};
    values[1] = identity(x);
    x--;
    Stdio.printf("{} {} {} {} {}\n", x, y, values[0], values[1], x + 1);
    return 0;
}
]====])
execute_process(COMMAND "${GCL}" -run "${TEST_DIR}/wide.gcsf" RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 30)
if(NOT "${result}" STREQUAL "0" OR NOT "${output}" STREQUAL [====[340282366920938463463374607431768211454 -170141183460469231731687303715884105728 18446744073709551616 340282366920938463463374607431768211455 340282366920938463463374607431768211455
]====] OR NOT "${error}" STREQUAL "")
    message(FATAL_ERROR "wide: exit ${result}\n${output}\n${error}")
endif()
if(SKIP_FLOAT128)
    message(STATUS "float128 regression skipped: Windows libquadmath runtime was not found")
else()
file(WRITE "${TEST_DIR}/quad.gcsf" [====[
#native <Stdio>
float128 identity(float128 x) { return x; }
int main() {
    float128 x = 1.0000000000000000000000000000000002;
    float128 a[2] = {1.0, 0.0};
    a[1] = identity(x);
    if (a[1] <= a[0]) { return 1; }
    Stdio.printf("{} {}\n", x, a[1]);
    return 0;
}
]====])
execute_process(COMMAND "${GCL}" -run "${TEST_DIR}/quad.gcsf" RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 30)
if(NOT "${result}" STREQUAL "0" OR NOT "${output}" STREQUAL [====[1.0000000000000000000000000000000002 1.0000000000000000000000000000000002
]====] OR NOT "${error}" STREQUAL "")
    message(FATAL_ERROR "quad: exit ${result}\n${output}\n${error}")
endif()
endif()
