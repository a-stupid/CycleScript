#include "cyclescript.h"
#include "cy_string.h"
#include "gc.h"
#include "table.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static CyValue get_global(CyVM* vm, const char* name) {
    return cy_table_get_str(vm->globals, cy_string_from_cstr(vm, name));
}

static void run_ok(CyVM* vm, const char* src) {
    enum CyStatus st = cy_vm_eval(vm, src, "test.cy");
    if (st != CY_OK) {
        fprintf(stderr, "VM failed: %s\n", cy_vm_last_error(vm));
    }
    assert(st == CY_OK);
}

static void test_hybrid_types_and_arithmetic(void) {
    CyVM* vm = cy_vm_new();
    run_ok(vm,
        "public type Vec2 {\n"
        "    float x\n"
        "    float y\n"
        "}\n"
        "public type State = \"idle\" | \"run\"\n"
        "-- Optional types are erased at runtime (even mismatched values run)\n"
        "let int count = 10\n"
        "let int loose = \"still works\"\n"
        "count += 5\n"
        "count //= 4   -- 15 // 4 = 3\n"
        "count **= 3   -- 3 ** 3 = 27\n"
        "public const int RESULT = count\n"
        "public const int NEG_FDIV = -7 // 2\n"
        "public const int BITMASK = (0b1100 & 0b1010) | (1 << 4)\n"
        "public const int RGBA_R = (0xFF_88_00_FF >>> 24) & 0xFF\n"
    );

    assert(cy_val_equal(get_global(vm, "RESULT"),   cy_int(27)));
    assert(cy_val_equal(get_global(vm, "NEG_FDIV"), cy_int(-4)));
    assert(cy_val_equal(get_global(vm, "BITMASK"),  cy_int(0b11000)));
    assert(cy_val_equal(get_global(vm, "RGBA_R"),   cy_int(0xFF)));

    cy_vm_free(vm);
    printf("[PASS] test_hybrid_types_and_arithmetic\n");
}

static void test_const_enforcement(void) {
    CyVM* vm = cy_vm_new();
    enum CyStatus st = cy_vm_eval(vm,
        "const int X = 10\n"
        "X = 20\n",
        "const_err.cy");
    assert(st == CY_ERR_COMPILE);
    assert(strstr(cy_vm_last_error(vm), "const") != nullptr);
    cy_vm_free(vm);
    printf("[PASS] test_const_enforcement\n");
}

static void test_compound_single_lhs_eval(void) {
    CyVM* vm = cy_vm_new();
    run_ok(vm,
        "let int calls = 0\n"
        "function nextIdx() int {\n"
        "    calls += 1\n"
        "    return 1\n"
        "}\n"
        "let arr = [10, 20, 30]\n"
        "arr[nextIdx()] += 5\n"
        "public const int CALL_COUNT = calls\n"
        "public const int ELEM1 = arr[1]\n"
    );
    assert(cy_val_equal(get_global(vm, "CALL_COUNT"), cy_int(1)));
    assert(cy_val_equal(get_global(vm, "ELEM1"),      cy_int(25)));
    cy_vm_free(vm);
    printf("[PASS] test_compound_single_lhs_eval\n");
}

static void test_closures_and_recursion(void) {
    CyVM* vm = cy_vm_new();
    run_ok(vm,
        "function makeCounter(int start) {\n"
        "    let int n = start\n"
        "    return function() int {\n"
        "        n += 1\n"
        "        return n\n"
        "    }\n"
        "}\n"
        "const c = makeCounter(10)\n"
        "let int a = c()\n"
        "let int b = c()\n"
        "function fib(int k) int {\n"
        "    if (k <= 1) { return k }\n"
        "    return fib(k - 1) + fib(k - 2)\n"
        "}\n"
        "public const int A = a\n"
        "public const int B = b\n"
        "public const int FIB10 = fib(10)\n"
    );
    assert(cy_val_equal(get_global(vm, "A"),     cy_int(11)));
    assert(cy_val_equal(get_global(vm, "B"),     cy_int(12)));
    assert(cy_val_equal(get_global(vm, "FIB10"), cy_int(55)));
    cy_vm_free(vm);
    printf("[PASS] test_closures_and_recursion\n");
}

static void test_loops_ipairs_pairs_and_oop(void) {
    CyVM* vm = cy_vm_new();
    run_ok(vm,
        "-- 0-based ipairs + continue/break\n"
        "let items = [10, 20, 30, 40]\n"
        "let int sum = 0\n"
        "let int idx_sum = 0\n"
        "for i, v in ipairs(items) {\n"
        "    if (i == 1) { continue }\n"
        "    if (i == 3) { break }\n"
        "    idx_sum += i\n"
        "    sum += v\n"
        "}\n"
        "-- Lua-style OOP with private metatable\n"
        "const Vec2 = {}\n"
        "Vec2.__index = Vec2\n"
        "function Vec2.new(int x, int y) {\n"
        "    return setmetatable({ x: x, y: y }, Vec2)\n"
        "}\n"
        "function Vec2:scale(int factor) {\n"
        "    self.x *= factor\n"
        "    self.y *= factor\n"
        "}\n"
        "function Vec2:coords() {\n"
        "    return self.x, self.y\n"
        "}\n"
        "let p = Vec2.new(3, 4)\n"
        "p:scale(5)\n"
        "let px, py = p:coords()\n"
        "public const int SUM = sum\n"
        "public const int IDX_SUM = idx_sum\n"
        "public const int PX = px\n"
        "public const int PY = py\n"
    );
    assert(cy_val_equal(get_global(vm, "SUM"),     cy_int(40))); /* 10 + 30 */
    assert(cy_val_equal(get_global(vm, "IDX_SUM"), cy_int(2)));  /* 0 + 2 */
    assert(cy_val_equal(get_global(vm, "PX"),      cy_int(15)));
    assert(cy_val_equal(get_global(vm, "PY"),      cy_int(20)));
    cy_vm_free(vm);
    printf("[PASS] test_loops_ipairs_pairs_and_oop\n");
}

int main(void) {
    test_hybrid_types_and_arithmetic();
    test_const_enforcement();
    test_compound_single_lhs_eval();
    test_closures_and_recursion();
    test_loops_ipairs_pairs_and_oop();
    return 0;
}
