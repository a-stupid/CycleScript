#include "cyclescript.h"
#include "cy_string.h"
#include "gc.h"
#include "table.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static CyValue get_g(CyVM* vm, const char* name) {
    return cy_table_get_str(vm->globals, cy_string_from_cstr(vm, name));
}

static void run_ok(CyVM* vm, const char* src, const char* name) {
    enum CyStatus st = cy_vm_eval(vm, src, name);
    if (st != CY_OK) {
        fprintf(stderr, "[FAIL %s] %s\n", name, cy_vm_last_error(vm));
    }
    assert(st == CY_OK);
}

/* Bug Hunt #1: Sparse integer key in Hash Part must survive when Array Part grows past it! */
static void test_sparse_to_array_migration(void) {
    CyVM* vm = cy_vm_new();
    run_ok(vm,
        "let t = {}\n"
        "t[20] = \"twenty\"\n"
        "let int i = 0\n"
        "while (i < 20) {\n"
        "    t[i] = i\n"
        "    i += 1\n"
        "}\n"
        "public const string VAL20 = t[20]\n"
        "public const int LEN = #t\n",
        "migrate.cy");

    assert(cy_val_equal(get_g(vm, "VAL20"), cy_obj_val((CyObj*)cy_string_from_cstr(vm, "twenty"))));
    assert(cy_val_equal(get_g(vm, "LEN"),   cy_int(21)));
    cy_vm_free(vm);
    printf("[PASS] test_sparse_to_array_migration\n");
}

/* Bug Hunt #2: Closures inside for-in loop must capture per-iteration i and v! */
static void test_for_in_closure_per_iteration(void) {
    CyVM* vm = cy_vm_new();
    run_ok(vm,
        "let arr = [100, 200, 300]\n"
        "let fns = []\n"
        "for i, v in ipairs(arr) {\n"
        "    fns[i] = function() int {\n"
        "        return i + v\n"
        "    }\n"
        "}\n"
        "public const int F0 = fns[0]()\n"
        "public const int F1 = fns[1]()\n"
        "public const int F2 = fns[2]()\n",
        "for_closure.cy");

    assert(cy_val_equal(get_g(vm, "F0"), cy_int(100))); /* 0 + 100 */
    assert(cy_val_equal(get_g(vm, "F1"), cy_int(201))); /* 1 + 200 */
    assert(cy_val_equal(get_g(vm, "F2"), cy_int(302))); /* 2 + 300 */
    cy_vm_free(vm);
    printf("[PASS] test_for_in_closure_per_iteration\n");
}

/* Bug Hunt #3: INT64_MIN edge cases & two's-complement wrap (no UBSan / SIGFPE) */
static void test_int64_overflow_and_min(void) {
    CyVM* vm = cy_vm_new();
    run_ok(vm,
        "let int min_i = 1 << 63   -- INT64_MIN (-9223372036854775808)\n"
        "let int max_i = ~min_i    -- INT64_MAX ( 9223372036854775807)\n"
        "public const int WRAP_ADD = max_i + 1\n"
        "public const int WRAP_SUB = min_i - 1\n"
        "public const int WRAP_NEG = -min_i\n"
        "public const int WRAP_IDIV = min_i // -1\n"
        "public const int WRAP_MOD = min_i % -1\n"
        "public const bool MIN_EQ = (WRAP_ADD == min_i && WRAP_SUB == max_i && WRAP_NEG == min_i)\n"
        "public const bool DIV_OK = (WRAP_IDIV == min_i && WRAP_MOD == 0)\n",
        "int64_min.cy");

    assert(cy_val_equal(get_g(vm, "MIN_EQ"), cy_bool(true)));
    assert(cy_val_equal(get_g(vm, "DIV_OK"), cy_bool(true)));
    cy_vm_free(vm);
    printf("[PASS] test_int64_overflow_and_min\n");
}

/* Bug Hunt #4: Chained method calls + deeply nested calls + compound on method result */
static void test_chained_methods_and_nested_calls(void) {
    CyVM* vm = cy_vm_new();
    run_ok(vm,
        "const Builder = {}\n"
        "Builder.__index = Builder\n"
        "function Builder.new(int v) {\n"
        "    return setmetatable({ v: v }, Builder)\n"
        "}\n"
        "function Builder:add(int x) {\n"
        "    self.v += x\n"
        "    return self\n"
        "}\n"
        "function Builder:mul(int x) {\n"
        "    self.v *= x\n"
        "    return self\n"
        "}\n"
        "function Builder:val() int {\n"
        "    return self.v\n"
        "}\n"
        "function sum2(int a, int b) int { return a + b }\n"
        "\n"
        "public const int CHAIN = Builder.new(2):add(3):mul(4):add(1):val()\n"
        "public const int NEST = sum2(sum2(1, 2), sum2(3, sum2(4, 5)))\n",
        "chain.cy");

    assert(cy_val_equal(get_g(vm, "CHAIN"), cy_int(21)));
    assert(cy_val_equal(get_g(vm, "NEST"),  cy_int(15)));
    cy_vm_free(vm);
    printf("[PASS] test_chained_methods_and_nested_calls\n");
}

int main(void) {
    test_sparse_to_array_migration();
    test_for_in_closure_per_iteration();
    test_int64_overflow_and_min();
    test_chained_methods_and_nested_calls();
    return 0;
}
