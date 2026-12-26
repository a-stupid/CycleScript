#ifndef CY_GC_H
#define CY_GC_H

#include "cyclescript.h"
#include "value.h"

enum CyObjType : uint8_t {
    CY_OBJ_STRING = 0,
    CY_OBJ_TABLE,
    CY_OBJ_PROTO,
    CY_OBJ_CLOSURE,
    CY_OBJ_UPVALUE,
    CY_OBJ_NATIVE,
};

enum CyGCColor : uint8_t {
    CY_GC_WHITE0 = 0,
    CY_GC_WHITE1 = 1,
    CY_GC_GRAY   = 2,
    CY_GC_BLACK  = 3,
};

enum CyGCState : uint8_t {
    CY_GC_PAUSE = 0,
    CY_GC_MARK_ROOTS,
    CY_GC_PROPAGATE,
    CY_GC_ATOMIC,
    CY_GC_SWEEP,
};

enum : uint8_t {
    CY_GC_FLAG_FINALIZED = 1u << 0,
};

struct CyObj {
    CyObj*          next;
    enum CyObjType  type;
    enum CyGCColor  gc_color;
    uint8_t         gc_flags;
};

typedef struct CyString  CyString;
typedef struct CyTable   CyTable;
typedef struct CyClosure CyClosure;
typedef struct CyUpvalue CyUpvalue;

#define CY_MAX_STACK  4096u
#define CY_MAX_FRAMES 256u

typedef struct CyCallFrame {
    CyClosure* closure;
    uint32_t   pc;
    uint32_t   base;
    uint32_t   ret_slot;       /* Absolute stack slot where results go */
    uint8_t    wanted_results; /* Number of results caller expects */
} CyCallFrame;

struct CyVM {
    /* All heap-allocated GC objects */
    CyObj*          objects;
    size_t          total_objects;

    /* Incremental Tri-color GC state */
    enum CyGCState  gc_state;
    enum CyGCColor  current_white;
    enum CyGCColor  sweep_white;
    CyObj**         sweep_cursor;

    CyObj**         gray_stack;
    size_t          gray_count;
    size_t          gray_cap;

    CyObj**         gray_again;
    size_t          gray_again_count;
    size_t          gray_again_cap;

    size_t          bytes_allocated;
    size_t          next_gc_threshold;
    int64_t         gc_debt;
    size_t          gc_cycles_completed;
    size_t          gc_steps_executed;
    bool            gc_inhibited;

    /* Weak string interning table */
    CyString**      intern_buckets;
    uint32_t        intern_cap;
    uint32_t        intern_count;

    /* VM execution state */
    CyValue*        stack;
    uint32_t        stack_top;
    CyCallFrame*    frames;
    uint32_t        frame_count;
    CyUpvalue*      open_upvalues;

    /* Sandbox instruction limit (0 = unlimited) */
    uint64_t        instruction_limit;
    uint64_t        instructions_executed;

    /* Error state */
    CyValue         error_obj;
    char            error_msg[256];

    /* VM roots (globals, modules, exports + explicit root stack) */
    CyTable*        globals;
    CyTable*        modules;
    CyTable*        current_exports;
    char            module_base_dir[512];
    CyValue*        roots;
    size_t          root_count;
    size_t          root_cap;
};

/* Raw memory allocation tracked by GC */
void* cy_realloc_raw(CyVM* vm, void* ptr, size_t old_size, size_t new_size);

/* Allocate a new GC-managed object */
CyObj* cy_gc_alloc_obj(CyVM* vm, size_t size, enum CyObjType type);

/* Marking & Write Barriers */
void cy_gc_mark_obj(CyVM* vm, CyObj* obj);
void cy_gc_mark_val(CyVM* vm, CyValue val);

/* Backward barrier (for CyTable mutations): black parent -> gray_again */
void cy_gc_barrier_back(CyVM* vm, CyObj* parent, CyValue child_val);
/* Forward barrier (for closures, upvalues, setmetatable): black parent -> mark white child */
void cy_gc_barrier_fwd(CyVM* vm, CyObj* parent, CyObj* child);

/* Root stack helpers (keeps temporary values alive across allocations) */
void cy_vm_push_root(CyVM* vm, CyValue val);
void cy_vm_pop_root(CyVM* vm);

#endif /* CY_GC_H */
