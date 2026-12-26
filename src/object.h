#ifndef CY_OBJECT_H
#define CY_OBJECT_H

#include "bytecode.h"
#include "cy_string.h"
#include "gc.h"

typedef struct CyUpvalDesc {
    uint8_t index;
    bool    is_local;
} CyUpvalDesc;

typedef struct CyProto {
    CyObj        header;
    CyString*    name;
    uint8_t      num_params;
    uint8_t      max_registers;

    uint32_t*    code;
    uint32_t*    lines;
    uint32_t     code_count;
    uint32_t     code_cap;

    CyValue*     constants;
    uint32_t     const_count;
    uint32_t     const_cap;

    struct CyProto** protos;
    uint32_t     proto_count;
    uint32_t     proto_cap;

    CyUpvalDesc* upvalues;
    uint32_t     upval_count;
    uint32_t     upval_cap;
} CyProto;

typedef struct CyUpvalue {
    CyObj             header;
    CyValue*          location;
    CyValue           closed;
    struct CyUpvalue* next_open;
} CyUpvalue;

typedef struct CyClosure {
    CyObj       header;
    CyProto*    proto;
    CyUpvalue** upvalues;
    uint32_t    upval_count;
} CyClosure;

typedef enum CyStatus (*CyNativeCallback)(CyVM* vm, uint8_t argc, CyValue* argv,
                                          CyValue* out_ret, uint8_t max_ret,
                                          uint8_t* out_ret_count);

typedef struct CyNativeFn {
    CyObj            header;
    CyString*        name;
    CyNativeCallback fn;
} CyNativeFn;

/* Constructors */
CyProto*    cy_proto_new(CyVM* vm, CyString* name);
CyClosure*  cy_closure_new(CyVM* vm, CyProto* proto);
CyUpvalue*  cy_upvalue_new(CyVM* vm, CyValue* slot);
CyNativeFn* cy_native_new(CyVM* vm, CyString* name, CyNativeCallback fn);

/* Proto builders */
uint32_t cy_proto_emit(CyVM* vm, CyProto* proto, uint32_t ins, uint32_t line);
uint16_t cy_proto_add_const(CyVM* vm, CyProto* proto, CyValue val);
uint16_t cy_proto_add_proto(CyVM* vm, CyProto* proto, CyProto* child);
uint8_t  cy_proto_add_upval(CyVM* vm, CyProto* proto, uint8_t index, bool is_local);

/* GC hooks */
void cy_proto_trace(CyVM* vm, CyProto* proto);
void cy_proto_free_buffers(CyVM* vm, CyProto* proto);
void cy_closure_trace(CyVM* vm, CyClosure* cl);
void cy_closure_free_buffers(CyVM* vm, CyClosure* cl);
void cy_upvalue_trace(CyVM* vm, CyUpvalue* uv);
void cy_native_trace(CyVM* vm, CyNativeFn* nf);

#endif /* CY_OBJECT_H */
