#ifndef CYCLESCRIPT_H
#define CYCLESCRIPT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CY_VERSION_MAJOR 0
#define CY_VERSION_MINOR 1
#define CY_VERSION_PATCH 0
#define CY_VERSION_STRING "0.1.0"

typedef struct CyVM CyVM;

enum CyStatus : uint8_t {
    CY_OK = 0,
    CY_ERR_SYNTAX,
    CY_ERR_COMPILE,
    CY_ERR_RUNTIME,
    CY_ERR_MEMORY,
};

typedef struct CyGCStats {
    size_t bytes_allocated;
    size_t next_gc_threshold;
    size_t total_objects;
    size_t gc_cycles_completed;
    size_t gc_steps_executed;
} CyGCStats;

/* Public C ABI value wrapper for host <-> script interop */
enum CyCValKind : uint8_t {
    CY_CVAL_NIL = 0,
    CY_CVAL_BOOL,
    CY_CVAL_INT,
    CY_CVAL_FLOAT,
    CY_CVAL_STRING,
};

typedef struct CyCVal {
    enum CyCValKind kind;
    union {
        bool        boolean;
        int64_t     integer;
        double      number;
        const char* string;
    } as;
} CyCVal;

static inline CyCVal cy_cval_nil(void)              { return (CyCVal){ .kind = CY_CVAL_NIL, .as.integer = 0 }; }
static inline CyCVal cy_cval_bool(bool b)           { return (CyCVal){ .kind = CY_CVAL_BOOL, .as.boolean = b }; }
static inline CyCVal cy_cval_int(int64_t i)         { return (CyCVal){ .kind = CY_CVAL_INT, .as.integer = i }; }
static inline CyCVal cy_cval_float(double f)        { return (CyCVal){ .kind = CY_CVAL_FLOAT, .as.number = f }; }
static inline CyCVal cy_cval_string(const char* s)  { return (CyCVal){ .kind = CY_CVAL_STRING, .as.string = s }; }

/* Host C function callback: return 1 if *out_ret is set, 0 for nil/void, <0 for runtime error */
typedef int (*CyHostFunc)(CyVM* vm, int argc, const CyCVal* argv, CyCVal* out_ret);

/* VM lifecycle */
CyVM* cy_vm_new(void);
void  cy_vm_free(CyVM* vm);

/* Compile and execute CycleScript source code */
enum CyStatus cy_vm_eval(CyVM* vm, const char* source, const char* chunk_name);
const char*   cy_vm_last_error(const CyVM* vm);
void          cy_vm_set_module_dir(CyVM* vm, const char* dir);

/* Sandbox: instruction limit (0 = unlimited) */
void     cy_vm_set_instruction_limit(CyVM* vm, uint64_t limit);
void     cy_vm_reset_instructions(CyVM* vm);
uint64_t cy_vm_get_instructions_executed(const CyVM* vm);

/* Host C Embedding API: globals & native function registration */
void cy_vm_set_global_int(CyVM* vm, const char* name, int64_t val);
void cy_vm_set_global_float(CyVM* vm, const char* name, double val);
void cy_vm_set_global_bool(CyVM* vm, const char* name, bool val);
void cy_vm_set_global_string(CyVM* vm, const char* name, const char* str);

bool cy_vm_get_global_int(const CyVM* vm, const char* name, int64_t* out);
bool cy_vm_get_global_float(const CyVM* vm, const char* name, double* out);
bool cy_vm_get_global_bool(const CyVM* vm, const char* name, bool* out);
bool cy_vm_get_global_string(const CyVM* vm, const char* name, const char** out_str, size_t* out_len);

void cy_vm_register_fn(CyVM* vm, const char* name, CyHostFunc fn);

/* Incremental GC control (including game-loop frame-budget API) */
void      cy_gc_step(CyVM* vm, size_t work_budget);
size_t    cy_gc_step_budget(CyVM* vm, uint64_t max_microseconds);
void      cy_gc_collect_full(CyVM* vm);
CyGCStats cy_gc_get_stats(const CyVM* vm);

/* Warning-only static checker (never blocks runtime execution) */
enum CyStatus cy_check_source(const char* source, FILE* out, size_t* out_warning_count);

#ifdef __cplusplus
}
#endif

#endif /* CYCLESCRIPT_H */
