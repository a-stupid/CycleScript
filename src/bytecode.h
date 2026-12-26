#ifndef CY_BYTECODE_H
#define CY_BYTECODE_H

#include "common.h"

/*
 * 32-bit Register-Based Instruction Encoding:
 *   iABC  : [ OpCode: 8 ] [ A: 8 ] [ B: 8 ] [ C: 8 ]
 *   iABx  : [ OpCode: 8 ] [ A: 8 ] [     Bx: 16     ]
 *   iAsBx : [ OpCode: 8 ] [ A: 8 ] [    sBx: 16     ] (biased by CY_SBX_BIAS)
 */

#define CY_SBX_BIAS 32768

enum CyOpCode : uint8_t {
    /* Load & Move */
    OP_MOVE = 0,     /* R[A] = R[B] */
    OP_LOADK,        /* R[A] = K[Bx] */
    OP_LOADNIL,      /* R[A .. A+B] = nil */
    OP_LOADBOOL,     /* R[A] = (bool)B; if (C) pc++ */
    OP_LOADINT,      /* R[A] = (int64_t)sBx */

    /* Globals */
    OP_GETGLOBAL,    /* R[A] = globals[K[Bx]] */
    OP_SETGLOBAL,    /* globals[K[Bx]] = R[A] */

    /* Upvalues */
    OP_GETUPVAL,     /* R[A] = upvals[B] */
    OP_SETUPVAL,     /* upvals[B] = R[A] */
    OP_CLOSE,        /* close all open upvalues >= R[A] */

    /* Tables & Methods */
    OP_NEWTABLE,     /* R[A] = new table(array_hint=B, hash_hint=C) */
    OP_GETTABLE,     /* R[A] = R[B][R[C]] */
    OP_SETTABLE,     /* R[A][R[B]] = R[C] */
    OP_GETFIELD,     /* R[A] = R[B][K[C]] */
    OP_SETFIELD,     /* R[A][K[B]] = R[C] */
    OP_SELF,         /* R[A+1] = R[B]; R[A] = R[B][K[C]] */

    /* Arithmetic & Length */
    OP_ADD,          /* R[A] = R[B] + R[C] */
    OP_ADD_INT,      /* Fast-path int + int (falls back to OP_ADD if non-int) */
    OP_SUB,          /* R[A] = R[B] - R[C] */
    OP_SUB_INT,      /* Fast-path int - int (falls back to OP_SUB if non-int) */
    OP_MUL,          /* R[A] = R[B] * R[C] */
    OP_MUL_INT,      /* Fast-path int * int (falls back to OP_MUL if non-int) */
    OP_DIV,          /* R[A] = R[B] / R[C] */
    OP_IDIV,         /* R[A] = R[B] // R[C] */
    OP_MOD,          /* R[A] = R[B] % R[C] */
    OP_POW,          /* R[A] = R[B] ** R[C] */
    OP_UNM,          /* R[A] = -R[B] */
    OP_NOT,          /* R[A] = !truthy(R[B]) */
    OP_LEN,          /* R[A] = #R[B] */

    /* Bitwise */
    OP_BAND,         /* R[A] = R[B] & R[C] */
    OP_BOR,          /* R[A] = R[B] | R[C] */
    OP_BXOR,         /* R[A] = R[B] ^ R[C] */
    OP_BNOT,         /* R[A] = ~R[B] */
    OP_SHL,          /* R[A] = R[B] << R[C] */
    OP_SHR,          /* R[A] = R[B] >> R[C] */
    OP_USHR,         /* R[A] = R[B] >>> R[C] */

    /* Comparison -> boolean in R[A] */
    OP_EQ,           /* R[A] = (R[B] == R[C]) */
    OP_NEQ,          /* R[A] = (R[B] != R[C]) */
    OP_LT,           /* R[A] = (R[B] <  R[C]) */
    OP_LE,           /* R[A] = (R[B] <= R[C]) */
    OP_GT,           /* R[A] = (R[B] >  R[C]) */
    OP_GE,           /* R[A] = (R[B] >= R[C]) */

    /* Control Flow */
    OP_JMP,          /* pc += sBx */
    OP_JMP_FALSE,    /* if (!truthy(R[A])) pc += sBx */
    OP_JMP_TRUE,     /* if ( truthy(R[A])) pc += sBx */

    /* Functions & Calls */
    OP_CLOSURE,      /* R[A] = new closure(proto[Bx]) */
    OP_CALL,         /* R[A..A+C-1] = R[A](R[A+1..A+B]) */
    OP_RETURN,       /* return R[A .. A+B-1] */

    /* Modules */
    OP_EXPORT,       /* current_exports[K[Bx]] = R[A] */
};

static inline uint32_t cy_ins_abc(enum CyOpCode op, uint8_t a, uint8_t b, uint8_t c) {
    return ((uint32_t)op << 24) | ((uint32_t)a << 16) | ((uint32_t)b << 8) | (uint32_t)c;
}

static inline uint32_t cy_ins_abx(enum CyOpCode op, uint8_t a, uint16_t bx) {
    return ((uint32_t)op << 24) | ((uint32_t)a << 16) | (uint32_t)bx;
}

static inline uint32_t cy_ins_asbx(enum CyOpCode op, uint8_t a, int32_t sbx) {
    uint16_t bx = (uint16_t)(sbx + CY_SBX_BIAS);
    return ((uint32_t)op << 24) | ((uint32_t)a << 16) | (uint32_t)bx;
}

static inline enum CyOpCode cy_get_op(uint32_t ins) { return (enum CyOpCode)(ins >> 24); }
static inline uint8_t       cy_get_a(uint32_t ins)  { return (uint8_t)((ins >> 16) & 0xFFu); }
static inline uint8_t       cy_get_b(uint32_t ins)  { return (uint8_t)((ins >> 8) & 0xFFu); }
static inline uint8_t       cy_get_c(uint32_t ins)  { return (uint8_t)(ins & 0xFFu); }
static inline uint16_t      cy_get_bx(uint32_t ins) { return (uint16_t)(ins & 0xFFFFu); }
static inline int32_t       cy_get_sbx(uint32_t ins){ return (int32_t)(ins & 0xFFFFu) - CY_SBX_BIAS; }

#endif /* CY_BYTECODE_H */
