#ifndef CY_VM_H
#define CY_VM_H

#include "gc.h"
#include "object.h"

void          cy_vm_register_builtins(CyVM* vm);
enum CyStatus cy_vm_run_proto(CyVM* vm, CyProto* proto);

/* Re-entrant call into any callable (closure, native, or table with __call) */
enum CyStatus cy_vm_call_value(CyVM* vm, CyValue callee, uint8_t argc, const CyValue* argv,
                               CyValue* out_ret, uint8_t max_ret, uint8_t* out_count);

/* Upvalue & error helpers used by stdlib (pcall, xpcall, error, traceback) */
void          cy_vm_close_upvalues(CyVM* vm, CyValue* last_slot);
enum CyStatus cy_vm_error(CyVM* vm, uint32_t line, const char* fmt, ...);
enum CyStatus cy_vm_tostring(CyVM* vm, CyValue v, CyString** out_str);
CyString*     cy_vm_format_traceback(CyVM* vm, CyValue err_val);

/* Module loader (used by import() and reload()) */
enum CyStatus cy_vm_import_module(CyVM* vm, CyString* path, bool force_reload, CyValue* out_exports);

#endif /* CY_VM_H */
