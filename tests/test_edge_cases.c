#include "cyclescript.h"
#include "cy_string.h"
#include "gc.h"
#include "table.h"

#include <assert.h>
#include <math.h>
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

/* 1. Table holes, sparse/negative keys, tombstones, NaN keys, table-as-key */
static void test_table_edge_cases(void) {
    CyVM* vm = cy_vm_new();
    run_ok(vm,
        "-- 0-based holes\n"
        "let a = [10, 20, 30, 40]\n"
        "a[1] = nil\n"
        "public const int LEN_HOLE = #a\n"
        "let int ip_cnt = 0\n"
        "for i, v in ipairs(a) { ip_cnt += 1 }\n"
        "public const int IP_CNT = ip_cnt\n"
        "let int p_cnt = 0\n"
        "for k, v in pairs(a) { p_cnt += 1 }\n"
        "public const int P_CNT = p_cnt\n"
        "\n"
        "-- Sparse, negative, bool, table keys\n"
        "let t = {}\n"
        "t[-5] = \"neg\"\n"
        "t[1000] = \"sparse\"\n"
        "t[true] = 111\n"
        "t[false] = 222\n"
        "let ktbl = { id: 1 }\n"
        "t[ktbl] = 999\n"
        "public const string T_NEG = t[-5]\n"
        "public const string T_SP = t[1000]\n"
        "public const int T_BOOL = t[true] + t[false]\n"
        "public const int T_TBL = t[ktbl]\n"
        "\n"
        "-- Heavy delete + re-insert (tombstone stress)\n"
        "let m = {}\n"
        "let int i = 0\n"
        "while (i < 200) {\n"
        "    let key = \"k_\" + i\n"
        "    m[key] = i\n"
        "    m[key] = nil\n"
        "    i += 1\n"
        "}\n"
        "m[\"alive\"] = 777\n"
        "let int m_live = 0\n"
        "for k, v in pairs(m) { m_live += 1 }\n"
        "public const int M_LIVE = m_live\n"
        "public const int M_ALIVE = m[\"alive\"]\n",
        "table_edges.cy");

    assert(cy_val_equal(get_g(vm, "LEN_HOLE"), cy_int(1))); /* only index 0 before hole */
    assert(cy_val_equal(get_g(vm, "IP_CNT"),   cy_int(1)));
    assert(cy_val_equal(get_g(vm, "P_CNT"),    cy_int(3))); /* 0, 2, 3 */
    assert(cy_val_equal(get_g(vm, "T_NEG"),    cy_obj_val((CyObj*)cy_string_from_cstr(vm, "neg"))));
    assert(cy_val_equal(get_g(vm, "T_SP"),     cy_obj_val((CyObj*)cy_string_from_cstr(vm, "sparse"))));
    assert(cy_val_equal(get_g(vm, "T_BOOL"),   cy_int(333)));
    assert(cy_val_equal(get_g(vm, "T_TBL"),    cy_int(999)));
    assert(cy_val_equal(get_g(vm, "M_LIVE"),   cy_int(1)));
    assert(cy_val_equal(get_g(vm, "M_ALIVE"),  cy_int(777)));

    /* NaN key lookup must not hang or crash */
    CyTable* nt = cy_table_new(vm);
    cy_vm_push_root(vm, cy_obj_val((CyObj*)nt));
    cy_table_set(vm, nt, cy_float(NAN), cy_int(1));
    assert(cy_is_nil(cy_table_get(nt, cy_float(NAN))));
    cy_vm_pop_root(vm);

    cy_vm_free(vm);
    printf("[PASS] test_table_edge_cases\n");
}

/* 2. Arithmetic, Floor Div signs, Power associativity, Bitwise 64-bit, Short-circuit */
static void test_arithmetic_bitwise_and_logic(void) {
    CyVM* vm = cy_vm_new();
    run_ok(vm,
        "-- All sign combinations of floor division\n"
        "public const int FD1 = 7 // 2\n"
        "public const int FD2 = -7 // 2\n"
        "public const int FD3 = 7 // -2\n"
        "public const int FD4 = -7 // -2\n"
        "public const int FD5 = -6 // 2\n"
        "public const int FD6 = 6 // -2\n"
        "\n"
        "-- Right-associative power\n"
        "public const int POW_RA = 2 ** 3 ** 2\n"
        "public const int POW_ZERO = 5 ** 0\n"
        "public const float POW_NEG = 2 ** -1\n"
        "\n"
        "-- Bitwise 64-bit & precedence (bitwise > comparison)\n"
        "public const int BNOT0 = ~0\n"
        "public const int USHR_SIGN = -1 >>> 63\n"
        "public const int ASHR_SIGN = -1 >> 63\n"
        "public const bool PREC_OK = (0b1101 & 0b0101 == 0b0101)\n"
        "public const int FLOAT_BIT = 4.0 | 2.0\n"
        "\n"
        "-- Div/mod/idiv by zero and fractional float bitwise caught by pcall\n"
        "let ok_d, _ = pcall(function() { return 1 / 0 })\n"
        "let ok_f, _ = pcall(function() { return 1 // 0 })\n"
        "let ok_m, _ = pcall(function() { return 1 % 0 })\n"
        "let ok_b, _ = pcall(function() { return 4.5 & 1 })\n"
        "public const bool ALL_ERR = (!ok_d && !ok_f && !ok_m && !ok_b)\n"
        "\n"
        "-- Short-circuit && and || must NOT evaluate RHS\n"
        "let int side = 0\n"
        "function bump() bool { side += 1; return true }\n"
        "let r1 = false && bump()\n"
        "let r2 = true || bump()\n"
        "public const int SIDE = side\n",
        "arith_bit.cy");

    assert(cy_val_equal(get_g(vm, "FD1"),       cy_int(3)));
    assert(cy_val_equal(get_g(vm, "FD2"),       cy_int(-4)));
    assert(cy_val_equal(get_g(vm, "FD3"),       cy_int(-4)));
    assert(cy_val_equal(get_g(vm, "FD4"),       cy_int(3)));
    assert(cy_val_equal(get_g(vm, "FD5"),       cy_int(-3)));
    assert(cy_val_equal(get_g(vm, "FD6"),       cy_int(-3)));
    assert(cy_val_equal(get_g(vm, "POW_RA"),    cy_int(512)));
    assert(cy_val_equal(get_g(vm, "POW_ZERO"),  cy_int(1)));
    assert(cy_val_equal(get_g(vm, "POW_NEG"),   cy_float(0.5)));
    assert(cy_val_equal(get_g(vm, "BNOT0"),     cy_int(-1)));
    assert(cy_val_equal(get_g(vm, "USHR_SIGN"), cy_int(1)));
    assert(cy_val_equal(get_g(vm, "ASHR_SIGN"), cy_int(-1)));
    assert(cy_val_equal(get_g(vm, "PREC_OK"),   cy_bool(true)));
    assert(cy_val_equal(get_g(vm, "FLOAT_BIT"), cy_int(6)));
    assert(cy_val_equal(get_g(vm, "ALL_ERR"),   cy_bool(true)));
    assert(cy_val_equal(get_g(vm, "SIDE"),      cy_int(0)));

    cy_vm_free(vm);
    printf("[PASS] test_arithmetic_bitwise_and_logic\n");
}

/* 3. Nested 3-level closures, loop-captured upvalues, shadowing, varargs padding */
static void test_closures_scoping_and_args(void) {
    CyVM* vm = cy_vm_new();
    run_ok(vm,
        "-- 3-level nested closure capturing from outer\n"
        "function outer(int x) {\n"
        "    return function(int y) {\n"
        "        return function(int z) int {\n"
        "            x += y + z\n"
        "            return x\n"
        "        }\n"
        "    }\n"
        "}\n"
        "let f = outer(10)(20)\n"
        "public const int C1 = f(5)\n"
        "public const int C2 = f(1)\n"
        "\n"
        "-- Closures inside while loop must capture per-iteration block variable!\n"
        "let fns = []\n"
        "let int i = 0\n"
        "while (i < 5) {\n"
        "    let int captured = i * 10\n"
        "    fns[i] = function() int { return captured }\n"
        "    i += 1\n"
        "}\n"
        "public const int LOOP_CL = fns[0]() + fns[2]() + fns[4]()\n"
        "\n"
        "-- Shared upvalue between two closures\n"
        "function makePair() {\n"
        "    let int v = 0\n"
        "    return function(int d) { v += d }, function() int { return v }\n"
        "}\n"
        "let addV, getV = makePair()\n"
        "addV(7)\n"
        "addV(8)\n"
        "public const int SHARED = getV()\n"
        "\n"
        "-- Block shadowing + fewer/more args\n"
        "let int s = 1\n"
        "{\n"
        "    let int s = 99\n"
        "    s += 1\n"
        "}\n"
        "public const int SHADOW = s\n"
        "function twoParams(a, b) {\n"
        "    return a, b\n"
        "}\n"
        "let x1, x2 = twoParams(42)         -- missing arg -> nil\n"
        "let y1, y2, y3 = twoParams(1, 2, 3) -- extra arg ignored, extra target -> nil\n"
        "public const bool ARGS_OK = (x1 == 42 && x2 == nil && y1 == 1 && y2 == 2 && y3 == nil)\n",
        "closures.cy");

    assert(cy_val_equal(get_g(vm, "C1"),      cy_int(35)));
    assert(cy_val_equal(get_g(vm, "C2"),      cy_int(56))); /* 35 + (20 + 1) */
    assert(cy_val_equal(get_g(vm, "LOOP_CL"), cy_int(60))); /* 0 + 20 + 40 */
    assert(cy_val_equal(get_g(vm, "SHARED"),  cy_int(15)));
    assert(cy_val_equal(get_g(vm, "SHADOW"),  cy_int(1)));
    assert(cy_val_equal(get_g(vm, "ARGS_OK"), cy_bool(true)));

    cy_vm_free(vm);
    printf("[PASS] test_closures_scoping_and_args\n");
}

/* 4. Multi-level Metatable OOP, cyclic __index/__newindex, nested pcall/xpcall */
static void test_metatables_and_nested_pcall(void) {
    CyVM* vm = cy_vm_new();
    run_ok(vm,
        "-- 3-level OOP inheritance chain: Grand -> Parent -> Child\n"
        "const Grand = {}\n"
        "Grand.__index = Grand\n"
        "function Grand:who() string { return \"grand:\" + self.name }\n"
        "const Parent = setmetatable({}, Grand)\n"
        "Parent.__index = Parent\n"
        "function Parent:tag() string { return \"parent\" }\n"
        "const Child = setmetatable({}, Parent)\n"
        "Child.__index = Child\n"
        "let inst = setmetatable({ name: \"hero\" }, Child)\n"
        "public const string WHO = inst:who()\n"
        "public const string TAG = inst:tag()\n"
        "\n"
        "-- Cyclic __index must NOT hang\n"
        "let cycA = {}\n"
        "let cycB = {}\n"
        "cycA.__index = cycB\n"
        "cycB.__index = cycA\n"
        "setmetatable(cycA, cycA)\n"
        "setmetatable(cycB, cycB)\n"
        "public const bool CYC_NIL = (cycA.missing == nil)\n"
        "\n"
        "-- Cyclic __newindex must return error caught by pcall\n"
        "let niA = {}\n"
        "niA.__newindex = niA\n"
        "setmetatable(niA, niA)\n"
        "let ok_ni, _ = pcall(function() { niA.x = 1 })\n"
        "public const bool NI_ERR = !ok_ni\n"
        "\n"
        "-- Nested pcall inside xpcall + error inside error handler\n"
        "let ok_outer, res_outer = xpcall(function() {\n"
        "    let ok_in, e_in = pcall(function() { error(\"inner\") })\n"
        "    assert(!ok_in && e_in == \"inner\")\n"
        "    error(\"outer\")\n"
        "}, function(e) {\n"
        "    return \"caught:\" + e\n"
        "})\n"
        "let ok_badh, res_badh = xpcall(function() {\n"
        "    error(\"boom\")\n"
        "}, function(e) {\n"
        "    error(\"handler_crash\")\n"
        "})\n"
        "public const bool OUTER_OK = !ok_outer\n"
        "public const string OUTER_RES = res_outer\n"
        "public const bool BADH_OK = !ok_badh\n"
        "public const string BADH_RES = res_badh\n",
        "meta_pcall.cy");

    assert(cy_val_equal(get_g(vm, "WHO"),       cy_obj_val((CyObj*)cy_string_from_cstr(vm, "grand:hero"))));
    assert(cy_val_equal(get_g(vm, "TAG"),       cy_obj_val((CyObj*)cy_string_from_cstr(vm, "parent"))));
    assert(cy_val_equal(get_g(vm, "CYC_NIL"),   cy_bool(true)));
    assert(cy_val_equal(get_g(vm, "NI_ERR"),    cy_bool(true)));
    assert(cy_val_equal(get_g(vm, "OUTER_OK"),  cy_bool(true)));
    assert(cy_val_equal(get_g(vm, "OUTER_RES"), cy_obj_val((CyObj*)cy_string_from_cstr(vm, "caught:outer"))));
    assert(cy_val_equal(get_g(vm, "BADH_OK"),   cy_bool(true)));
    assert(cy_val_equal(get_g(vm, "BADH_RES"),  cy_obj_val((CyObj*)cy_string_from_cstr(vm, "error in error handler"))));

    cy_vm_free(vm);
    printf("[PASS] test_metatables_and_nested_pcall\n");
}

/* 5. Lexer / Parser adversarial inputs (must NOT crash, OOB-read, or leak) */
static void test_parser_and_lexer_adversarial(void) {
    CyVM* vm = cy_vm_new();

    /* Unterminated multi-line comment ending with ']' right before NUL! */
    assert(cy_vm_eval(vm, "--[ unterminated ]", "eof_comment1.cy") == CY_OK);
    assert(cy_vm_eval(vm, "--[ unterminated ]-", "eof_comment2.cy") == CY_OK);
    assert(cy_vm_eval(vm, "--[ ok ]-- let int x = 1", "ok_comment.cy") == CY_OK);

    /* String escapes & single quotes */
    run_ok(vm,
        "public const string ESC = 'a\\nb\\tc\\\\\\'d'\n"
        "public const int ESC_LEN = #ESC\n",
        "escapes.cy");
    assert(cy_val_equal(get_g(vm, "ESC_LEN"), cy_int(8)));

    /* Trailing commas in array & table literals */
    run_ok(vm,
        "let arr = [1, 2, 3,]\n"
        "let tbl = { a: 10, b: 20, }\n"
        "public const int TR = #arr + tbl.a + tbl.b\n",
        "trailing.cy");
    assert(cy_val_equal(get_g(vm, "TR"), cy_int(33)));

    /* Invalid syntax & compile errors must fail cleanly without crash/leak */
    const char* bad_inputs[] = {
        "let x = \"unterminated",
        "let x = 'unterminated\n",
        "function f( { }",
        "1 + 2 = 3",
        "break",
        "continue",
        "let x = self",
        "const X",
        "public if (true) {}",
        "let x = 0x",
        "let x = 0b",
        "let x = 1e",
        "let x = [1, 2",
        "let x = { a: ",
    };
    for (size_t i = 0; i < sizeof(bad_inputs) / sizeof(bad_inputs[0]); i++) {
        enum CyStatus st = cy_vm_eval(vm, bad_inputs[i], "bad.cy");
        assert(st == CY_ERR_SYNTAX || st == CY_ERR_COMPILE);
    }

    cy_vm_free(vm);
    printf("[PASS] test_parser_and_lexer_adversarial\n");
}

/* 6. Heavy Incremental GC Stress under Live VM Execution + Cyclic Garbage */
static void test_heavy_gc_vm_stress(void) {
    CyVM* vm = cy_vm_new();
    size_t baseline = cy_gc_get_stats(vm).total_objects;

    run_ok(vm,
        "-- Create thousands of cyclic graphs, closures, metatables, strings, and crashing pcalls\n"
        "const M = {}\n"
        "M.__index = M\n"
        "function M:__add(o) { return setmetatable({ v: self.v + o.v }, M) }\n"
        "\n"
        "let int i = 0\n"
        "let int acc = 0\n"
        "while (i < 1500) {\n"
        "    -- Cyclic reference graph (must be collected by Tri-color GC!)\n"
        "    let a = setmetatable({ v: i, name: \"node_\" + i }, M)\n"
        "    let b = setmetatable({ v: 1, peer: a }, M)\n"
        "    a.peer = b\n"
        "    let c = a + b\n"
        "    acc += c.v\n"
        "\n"
        "    -- Closure capturing loop-local table\n"
        "    let fn = function() int { return a.v }\n"
        "    acc += fn()\n"
        "\n"
        "    -- Occasional crashing pcall to stress unwinding + GC\n"
        "    if (i % 50 == 0) {\n"
        "        let ok, err = pcall(function() {\n"
        "            let junk = { x: \"trash_\" + i }\n"
        "            error(junk)\n"
        "        })\n"
        "        assert(!ok)\n"
        "    }\n"
        "    i += 1\n"
        "}\n"
        "public const int STRESS_ACC = acc\n",
        "gc_stress.cy");

    /* Expected: sum_{i=0..1499} ((i + 1) + i) = sum (2i + 1) = 1500^2 = 2250000 */
    assert(cy_val_equal(get_g(vm, "STRESS_ACC"), cy_int(2250000)));

    /* Remove STRESS_ACC from globals and verify ALL cyclic garbage is reclaimed */
    cy_table_delete(vm->globals, cy_obj_val((CyObj*)cy_string_from_cstr(vm, "STRESS_ACC")));
    cy_gc_collect_full(vm);
    CyGCStats st = cy_gc_get_stats(vm);
    assert(st.gc_cycles_completed > 0);
    assert(st.total_objects == baseline);

    cy_vm_free(vm);
    printf("[PASS] test_heavy_gc_vm_stress (cycles=%zu, steps=%zu, reclaimed to baseline=%zu)\n",
           st.gc_cycles_completed, st.gc_steps_executed, st.total_objects);
}

int main(void) {
    test_table_edge_cases();
    test_arithmetic_bitwise_and_logic();
    test_closures_scoping_and_args();
    test_metatables_and_nested_pcall();
    test_parser_and_lexer_adversarial();
    test_heavy_gc_vm_stress();
    return 0;
}
