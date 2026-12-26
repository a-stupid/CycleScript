/*
 * Milestone 4 Test: embeds CycleScript using ONLY the public header <cyclescript.h>
 * (no private src/ headers), exactly as a C/C++ game engine would!
 */
#include "cyclescript.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static int host_add_bonus(CyVM* vm, int argc, const CyCVal* argv, CyCVal* out_ret) {
    (void)vm;
    if (argc < 2 || argv[0].kind != CY_CVAL_INT || argv[1].kind != CY_CVAL_INT) {
        return -1;
    }
    *out_ret = cy_cval_int(argv[0].as.integer + argv[1].as.integer + 100);
    return 1;
}

static void test_public_embedding_api(void) {
    CyVM* vm = cy_vm_new();

    cy_vm_set_global_int(vm, "HOST_HP", 250);
    cy_vm_set_global_float(vm, "HOST_SPEED", 4.5);
    cy_vm_set_global_bool(vm, "HOST_DEBUG", true);
    cy_vm_set_global_string(vm, "HOST_NAME", "Engine2D");
    cy_vm_register_fn(vm, "hostAddBonus", host_add_bonus);

    enum CyStatus st = cy_vm_eval(vm,
        "public const int TOTAL = hostAddBonus(HOST_HP, 50)\n"
        "public const float FAST = HOST_SPEED * 2\n"
        "public const bool DBG = HOST_DEBUG\n"
        "public const string TITLE = HOST_NAME + \" Ready\"\n",
        "embed.cy");
    if (st != CY_OK) fprintf(stderr, "%s\n", cy_vm_last_error(vm));
    assert(st == CY_OK);

    int64_t total = 0;
    double fast = 0.0;
    bool dbg = false;
    const char* title = nullptr;
    size_t title_len = 0;

    assert(cy_vm_get_global_int(vm, "TOTAL", &total) && total == 400);
    assert(cy_vm_get_global_float(vm, "FAST", &fast) && fast == 9.0);
    assert(cy_vm_get_global_bool(vm, "DBG", &dbg) && dbg == true);
    assert(cy_vm_get_global_string(vm, "TITLE", &title, &title_len));
    assert(title_len == strlen("Engine2D Ready") && strcmp(title, "Engine2D Ready") == 0);

    cy_vm_free(vm);
    printf("[PASS] test_public_embedding_api\n");
}

static void test_sandbox_instruction_limit(void) {
    CyVM* vm = cy_vm_new();
    cy_vm_set_instruction_limit(vm, 5000);

    /* Infinite loop in untrusted mod must be stopped cleanly by sandbox! */
    enum CyStatus st = cy_vm_eval(vm,
        "let int i = 0\n"
        "while (true) {\n"
        "    i += 1\n"
        "}\n",
        "untrusted_mod.cy");
    assert(st == CY_ERR_RUNTIME);
    assert(strstr(cy_vm_last_error(vm), "instruction limit") != nullptr);
    assert(cy_vm_get_instructions_executed(vm) > 5000);

    /* Resetting instruction counter allows subsequent safe scripts to run */
    cy_vm_reset_instructions(vm);
    st = cy_vm_eval(vm, "public const int OK = 1 + 2", "safe.cy");
    assert(st == CY_OK);

    cy_vm_free(vm);
    printf("[PASS] test_sandbox_instruction_limit\n");
}

static void test_type_hint_fastpath_and_dynamic_fallback(void) {
    CyVM* vm = cy_vm_new();
    enum CyStatus st = cy_vm_eval(vm,
        "-- Fast-path OP_ADD_INT / OP_SUB_INT / OP_MUL_INT\n"
        "let int a = 10\n"
        "let int b = 20\n"
        "public const int FAST_SUM = (a + b) * 3 - 5\n"
        "\n"
        "-- Dynamic fallback: type hint says int, but runtime holds string!\n"
        "-- OP_ADD_INT MUST transparently fall back to string concatenation!\n"
        "let int sneaky = \"HP:\"\n"
        "let int num = 99\n"
        "public const string FALLBACK_STR = sneaky + num\n",
        "fastpath.cy");
    if (st != CY_OK) fprintf(stderr, "%s\n", cy_vm_last_error(vm));
    assert(st == CY_OK);

    int64_t sum = 0;
    const char* s = nullptr;
    assert(cy_vm_get_global_int(vm, "FAST_SUM", &sum) && sum == 85);
    assert(cy_vm_get_global_string(vm, "FALLBACK_STR", &s, nullptr) && strcmp(s, "HP:99") == 0);

    cy_vm_free(vm);
    printf("[PASS] test_type_hint_fastpath_and_dynamic_fallback\n");
}

static void test_frame_budget_gc(void) {
    CyVM* vm = cy_vm_new();

    /* Allocate garbage in a simulated game loop and clean up with 500us frame budget */
    enum CyStatus st = cy_vm_eval(vm,
        "let int i = 0\n"
        "while (i < 500) {\n"
        "    let tmp = { x: i, y: i * 2, tag: \"frame_\" + i }\n"
        "    i += 1\n"
        "}\n",
        "game_frame.cy");
    assert(st == CY_OK);

    size_t steps = cy_gc_step_budget(vm, 500);
    (void)steps;
    CyGCStats stats = cy_gc_get_stats(vm);
    assert(stats.gc_steps_executed > 0);

    cy_vm_free(vm);
    printf("[PASS] test_frame_budget_gc (total_steps=%zu, cycles=%zu)\n",
           stats.gc_steps_executed, stats.gc_cycles_completed);
}

int main(void) {
    test_public_embedding_api();
    test_sandbox_instruction_limit();
    test_type_hint_fastpath_and_dynamic_fallback();
    test_frame_budget_gc();
    return 0;
}
