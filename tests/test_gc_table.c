#include "cyclescript.h"
#include "gc.h"
#include "cy_string.h"
#include "table.h"
#include "value.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_value_and_interning(void) {
    CyVM* vm = cy_vm_new();
    size_t baseline = cy_gc_get_stats(vm).total_objects;

    assert(cy_val_equal(cy_int(42), cy_float(42.0)));
    assert(cy_val_hash(cy_int(42)) == cy_val_hash(cy_float(42.0)));
    assert(!cy_val_equal(cy_int(42), cy_float(42.5)));
    assert(!cy_is_truthy(cy_nil()));
    assert(!cy_is_truthy(cy_bool(false)));
    assert(cy_is_truthy(cy_int(0)));

    CyString* a = cy_string_from_cstr(vm, "CycleScript");
    CyString* b = cy_string_from_cstr(vm, "CycleScript");
    assert(a == b); /* Interned: pointer equality */

    /* Unrooted string should be collected and swept from weak intern table */
    cy_gc_collect_full(vm);
    CyGCStats stats = cy_gc_get_stats(vm);
    assert(stats.total_objects == baseline);

    cy_vm_free(vm);
    printf("[PASS] test_value_and_interning\n");
}

static void test_table_zero_based_and_metatable(void) {
    CyVM* vm = cy_vm_new();

    CyTable* arr = cy_table_new(vm);
    cy_vm_push_root(vm, cy_obj_val((CyObj*)arr));

    /* 0-based indexing */
    cy_table_set_int(vm, arr, 0, cy_int(10));
    cy_table_set_int(vm, arr, 1, cy_int(20));
    cy_table_set_int(vm, arr, 2, cy_int(30));

    assert(cy_table_len(arr) == 3);
    assert(cy_val_equal(cy_table_get_int(arr, 0), cy_int(10)));
    assert(cy_val_equal(cy_table_get_int(arr, 1), cy_int(20)));
    assert(cy_val_equal(cy_table_get_int(arr, 2), cy_int(30)));
    assert(cy_is_nil(cy_table_get_int(arr, 3)));
    /* Float 1.0 accesses exact same 0-based slot as int 1 */
    assert(cy_val_equal(cy_table_get(arr, cy_float(1.0)), cy_int(20)));

    /* Hash part + pairs() iteration */
    CyString* k_name = cy_string_from_cstr(vm, "name");
    CyString* v_hero = cy_string_from_cstr(vm, "Hero");
    cy_table_set_str(vm, arr, k_name, cy_obj_val((CyObj*)v_hero));
    assert(cy_val_equal(cy_table_get_str(arr, k_name), cy_obj_val((CyObj*)v_hero)));

    uint32_t cursor = 0;
    uint32_t count = 0;
    CyValue k, v;
    while (cy_table_next(arr, &cursor, &k, &v)) {
        count++;
    }
    assert(count == 4); /* 0, 1, 2, "name" */

    /* Metatable */
    CyTable* meta = cy_table_new(vm);
    cy_table_set_metatable(vm, arr, meta);
    assert(cy_table_get_metatable(arr) == meta);

    /* Full GC must keep meta alive because arr references it */
    cy_gc_collect_full(vm);
    assert(cy_table_get_metatable(arr) == meta);
    assert(cy_val_equal(cy_table_get_str(arr, k_name), cy_obj_val((CyObj*)v_hero)));

    cy_vm_pop_root(vm);
    cy_vm_free(vm);
    printf("[PASS] test_table_zero_based_and_metatable\n");
}

static void test_incremental_gc_write_barrier(void) {
    CyVM* vm = cy_vm_new();

    /* Rooted parent table */
    CyTable* parent = cy_table_new(vm);
    cy_vm_push_root(vm, cy_obj_val((CyObj*)parent));

    /* Step GC until parent is marked BLACK during GC_PROPAGATE */
    cy_gc_step(vm, 1); /* PAUSE -> MARK_ROOTS -> PROPAGATE */
    while (vm->gc_state == CY_GC_PROPAGATE && parent->header.gc_color != CY_GC_BLACK) {
        cy_gc_step(vm, 1);
    }
    assert(parent->header.gc_color == CY_GC_BLACK);

    /* Allocate a brand-new WHITE child table and store it inside the BLACK parent.
       The backward write barrier MUST move parent back to GRAY/gray_again so child survives! */
    CyTable* child = cy_table_new(vm);
    CyString* secret = cy_string_from_cstr(vm, "must_survive");
    cy_table_set_int(vm, child, 0, cy_obj_val((CyObj*)secret));

    CyString* key = cy_string_from_cstr(vm, "child");
    cy_table_set_str(vm, parent, key, cy_obj_val((CyObj*)child));
    assert(parent->header.gc_color == CY_GC_GRAY);

    /* Finish the incremental GC cycle step by step */
    while (vm->gc_state != CY_GC_PAUSE) {
        cy_gc_step(vm, 2);
    }

    /* Verify child and its string survived! */
    CyValue got = cy_table_get_str(parent, key);
    assert(cy_is_obj(got) && got.as.obj == (CyObj*)child);
    CyValue got_secret = cy_table_get_int(child, 0);
    assert(cy_is_obj(got_secret) && got_secret.as.obj == (CyObj*)secret);
    assert(strcmp(((CyString*)got_secret.as.obj)->chars, "must_survive") == 0);

    cy_vm_pop_root(vm);
    cy_vm_free(vm);
    printf("[PASS] test_incremental_gc_write_barrier\n");
}

static void test_gc_stress_incremental(void) {
    CyVM* vm = cy_vm_new();
    size_t baseline = cy_gc_get_stats(vm).total_objects;

    /* Allocate thousands of short-lived tables and strings to trigger incremental GC cycles */
    for (int i = 0; i < 4000; i++) {
        CyTable* tmp = cy_table_new(vm);
        cy_vm_push_root(vm, cy_obj_val((CyObj*)tmp));
        char buf[32];
        snprintf(buf, sizeof(buf), "str_%d", i);
        CyString* s = cy_string_from_cstr(vm, buf);
        cy_table_set_int(vm, tmp, 0, cy_obj_val((CyObj*)s));
        cy_table_set_str(vm, tmp, s, cy_int(i));
        cy_vm_pop_root(vm);
    }

    CyGCStats mid = cy_gc_get_stats(vm);
    assert(mid.gc_steps_executed > 0);
    assert(mid.gc_cycles_completed > 0);

    cy_gc_collect_full(vm);
    CyGCStats end = cy_gc_get_stats(vm);
    assert(end.total_objects == baseline);

    cy_vm_free(vm);
    printf("[PASS] test_gc_stress_incremental (cycles=%zu, steps=%zu)\n",
           end.gc_cycles_completed, end.gc_steps_executed);
}

int main(void) {
    test_value_and_interning();
    test_table_zero_based_and_metatable();
    test_incremental_gc_write_barrier();
    test_gc_stress_incremental();
    return 0;
}
