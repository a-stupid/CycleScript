#include "cyclescript.h"

#include <assert.h>
#include <stdio.h>

static void test_checker_clean_code(void) {
    const char* src =
        "public function add(int a, int b) int {\n"
        "    return a + b\n"
        "}\n"
        "let int x = 10\n"
        "let float y = x\n"
        "let int z = add(x, 20)\n"
        "print(z, y)\n";

    size_t warnings = 999;
    enum CyStatus st = cy_check_source(src, nullptr, &warnings);
    assert(st == CY_OK);
    assert(warnings == 0);
    printf("[PASS] test_checker_clean_code\n");
}

static void test_checker_warnings_non_blocking(void) {
    const char* src =
        "function damage(int hp, int amount) int {\n"
        "    return hp - amount\n"
        "}\n"
        "let int hp = \"wrong_type\"       -- warning 1: int initialized with string\n"
        "hp = \"still_wrong\"              -- warning 2: string assigned to int\n"
        "let r1 = damage(\"oops\", 5)      -- warning 3: arg 1 expects int, got string\n"
        "let r2 = damage(10)             -- warning 4: expects 2 args, got 1\n"
        "let r3 = undeclaredTypo         -- warning 5: undeclared identifier\n";

    size_t warnings = 0;
    enum CyStatus st = cy_check_source(src, nullptr, &warnings);
    assert(st == CY_OK);
    assert(warnings == 5);

    /* Prove warning-only design: type mismatch alone NEVER blocks VM execution */
    CyVM* vm = cy_vm_new();
    enum CyStatus run_st = cy_vm_eval(vm,
        "let int loose = \"hello\"\n"
        "public const string OUT = loose + \"!\"\n",
        "non_blocking.cy");
    assert(run_st == CY_OK);
    cy_vm_free(vm);

    printf("[PASS] test_checker_warnings_non_blocking (warnings=%zu)\n", warnings);
}

int main(void) {
    test_checker_clean_code();
    test_checker_warnings_non_blocking();
    return 0;
}
