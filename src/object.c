#include "object.h"

CyProto* cy_proto_new(CyVM* vm, CyString* name) {
    CyProto* p = (CyProto*)cy_gc_alloc_obj(vm, sizeof(CyProto), CY_OBJ_PROTO);
    p->name          = name;
    p->num_params    = 0;
    p->max_registers = 2;
    p->code          = nullptr;
    p->lines         = nullptr;
    p->code_count    = 0;
    p->code_cap      = 0;
    p->constants     = nullptr;
    p->const_count   = 0;
    p->const_cap     = 0;
    p->protos        = nullptr;
    p->proto_count   = 0;
    p->proto_cap     = 0;
    p->upvalues      = nullptr;
    p->upval_count   = 0;
    p->upval_cap     = 0;
    return p;
}

uint32_t cy_proto_emit(CyVM* vm, CyProto* p, uint32_t ins, uint32_t line) {
    if (p->code_count == p->code_cap) {
        uint32_t new_cap = p->code_cap == 0 ? 32u : p->code_cap * 2u;
        bool prev = vm->gc_inhibited;
        vm->gc_inhibited = true;
        p->code  = (uint32_t*)cy_realloc_raw(vm, p->code,  sizeof(uint32_t) * p->code_cap, sizeof(uint32_t) * new_cap);
        p->lines = (uint32_t*)cy_realloc_raw(vm, p->lines, sizeof(uint32_t) * p->code_cap, sizeof(uint32_t) * new_cap);
        p->code_cap = new_cap;
        vm->gc_inhibited = prev;
    }
    uint32_t idx = p->code_count++;
    p->code[idx]  = ins;
    p->lines[idx] = line;
    return idx;
}

uint16_t cy_proto_add_const(CyVM* vm, CyProto* p, CyValue val) {
    /* Reuse identical constant if already present */
    for (uint32_t i = 0; i < p->const_count; i++) {
        if (p->constants[i].type == val.type && cy_val_equal(p->constants[i], val)) {
            return (uint16_t)i;
        }
    }
    if (p->const_count == p->const_cap) {
        uint32_t new_cap = p->const_cap == 0 ? 16u : p->const_cap * 2u;
        bool prev = vm->gc_inhibited;
        vm->gc_inhibited = true;
        p->constants = (CyValue*)cy_realloc_raw(vm, p->constants,
                                                sizeof(CyValue) * p->const_cap,
                                                sizeof(CyValue) * new_cap);
        p->const_cap = new_cap;
        vm->gc_inhibited = prev;
    }
    uint16_t idx = (uint16_t)p->const_count++;
    p->constants[idx] = val;
    if (val.type == CY_VAL_OBJ) {
        cy_gc_barrier_fwd(vm, (CyObj*)p, val.as.obj);
    }
    return idx;
}

uint16_t cy_proto_add_proto(CyVM* vm, CyProto* p, CyProto* child) {
    if (p->proto_count == p->proto_cap) {
        uint32_t new_cap = p->proto_cap == 0 ? 8u : p->proto_cap * 2u;
        bool prev = vm->gc_inhibited;
        vm->gc_inhibited = true;
        p->protos = (CyProto**)cy_realloc_raw(vm, p->protos,
                                              sizeof(CyProto*) * p->proto_cap,
                                              sizeof(CyProto*) * new_cap);
        p->proto_cap = new_cap;
        vm->gc_inhibited = prev;
    }
    uint16_t idx = (uint16_t)p->proto_count++;
    p->protos[idx] = child;
    cy_gc_barrier_fwd(vm, (CyObj*)p, (CyObj*)child);
    return idx;
}

uint8_t cy_proto_add_upval(CyVM* vm, CyProto* p, uint8_t index, bool is_local) {
    for (uint32_t i = 0; i < p->upval_count; i++) {
        if (p->upvalues[i].index == index && p->upvalues[i].is_local == is_local) {
            return (uint8_t)i;
        }
    }
    if (p->upval_count == p->upval_cap) {
        uint32_t new_cap = p->upval_cap == 0 ? 8u : p->upval_cap * 2u;
        bool prev = vm->gc_inhibited;
        vm->gc_inhibited = true;
        p->upvalues = (CyUpvalDesc*)cy_realloc_raw(vm, p->upvalues,
                                                   sizeof(CyUpvalDesc) * p->upval_cap,
                                                   sizeof(CyUpvalDesc) * new_cap);
        p->upval_cap = new_cap;
        vm->gc_inhibited = prev;
    }
    uint8_t idx = (uint8_t)p->upval_count++;
    p->upvalues[idx].index    = index;
    p->upvalues[idx].is_local = is_local;
    return idx;
}

CyClosure* cy_closure_new(CyVM* vm, CyProto* proto) {
    bool prev = vm->gc_inhibited;
    vm->gc_inhibited = true;

    CyClosure* cl = (CyClosure*)cy_gc_alloc_obj(vm, sizeof(CyClosure), CY_OBJ_CLOSURE);
    cl->proto       = proto;
    cl->upval_count = proto->upval_count;
    cl->upvalues    = nullptr;
    if (proto->upval_count > 0) {
        cl->upvalues = (CyUpvalue**)cy_realloc_raw(
            vm, nullptr, 0, sizeof(CyUpvalue*) * proto->upval_count);
        memset(cl->upvalues, 0, sizeof(CyUpvalue*) * proto->upval_count);
    }

    vm->gc_inhibited = prev;
    return cl;
}

CyUpvalue* cy_upvalue_new(CyVM* vm, CyValue* slot) {
    CyUpvalue* uv = (CyUpvalue*)cy_gc_alloc_obj(vm, sizeof(CyUpvalue), CY_OBJ_UPVALUE);
    uv->location  = slot;
    uv->closed    = cy_nil();
    uv->next_open = nullptr;
    return uv;
}

CyNativeFn* cy_native_new(CyVM* vm, CyString* name, CyNativeCallback fn) {
    CyNativeFn* nf = (CyNativeFn*)cy_gc_alloc_obj(vm, sizeof(CyNativeFn), CY_OBJ_NATIVE);
    nf->name = name;
    nf->fn   = fn;
    return nf;
}

void cy_proto_trace(CyVM* vm, CyProto* p) {
    if (p->name != nullptr) cy_gc_mark_obj(vm, (CyObj*)p->name);
    for (uint32_t i = 0; i < p->const_count; i++) {
        cy_gc_mark_val(vm, p->constants[i]);
    }
    for (uint32_t i = 0; i < p->proto_count; i++) {
        cy_gc_mark_obj(vm, (CyObj*)p->protos[i]);
    }
}

void cy_proto_free_buffers(CyVM* vm, CyProto* p) {
    if (p->code != nullptr)      cy_realloc_raw(vm, p->code,      sizeof(uint32_t) * p->code_cap, 0);
    if (p->lines != nullptr)     cy_realloc_raw(vm, p->lines,     sizeof(uint32_t) * p->code_cap, 0);
    if (p->constants != nullptr) cy_realloc_raw(vm, p->constants, sizeof(CyValue) * p->const_cap, 0);
    if (p->protos != nullptr)    cy_realloc_raw(vm, p->protos,    sizeof(CyProto*) * p->proto_cap, 0);
    if (p->upvalues != nullptr)  cy_realloc_raw(vm, p->upvalues,  sizeof(CyUpvalDesc) * p->upval_cap, 0);
}

void cy_closure_trace(CyVM* vm, CyClosure* cl) {
    if (cl->proto != nullptr) cy_gc_mark_obj(vm, (CyObj*)cl->proto);
    for (uint32_t i = 0; i < cl->upval_count; i++) {
        if (cl->upvalues[i] != nullptr) {
            cy_gc_mark_obj(vm, (CyObj*)cl->upvalues[i]);
        }
    }
}

void cy_closure_free_buffers(CyVM* vm, CyClosure* cl) {
    if (cl->upvalues != nullptr) {
        cy_realloc_raw(vm, cl->upvalues, sizeof(CyUpvalue*) * cl->upval_count, 0);
    }
}

void cy_upvalue_trace(CyVM* vm, CyUpvalue* uv) {
    cy_gc_mark_val(vm, uv->closed);
}

void cy_native_trace(CyVM* vm, CyNativeFn* nf) {
    if (nf->name != nullptr) cy_gc_mark_obj(vm, (CyObj*)nf->name);
}
