# CycleScript VM & Incremental GC Architecture (Modern C / C23)

เอกสารนี้ออกแบบสถาปัตยกรรมภายในของ **CycleScript VM** สำหรับการพัฒนาด้วย **Modern C (C23)** โดยยึดหลัก **ความเร็วสูง (Game-ready)**, **Embed ง่ายผ่าน C ABI**, และ **Incremental Tri-color GC** ที่หลีกเลี่ยงอาการกระตุก (Stop-The-World)

---

## 1. ภาพรวมสถาปัตยกรรม (Register-Based Bytecode VM)

CycleScript ใช้ **Register-Based Bytecode VM** ขนาดคำสั่งคงที่ **32-bit** (แนวเดียวกับ Lua 5.x / Luau) แทน Stack-Based VM เพื่อ:
- ลดจำนวนคำสั่งที่ต้อง dispatch ในแต่ละเฟรมของเกม (ไม่ต้อง `PUSH`/`POP` บ่อย)
- ตัวแปร local (`let`/`const`) แมปเข้ากับ Register slot โดยตรง
- ทำงานร่วมกับ Multiple Return Values (`pcall`, `xpcall`, `pairs`, `ipairs`) ได้สะดวก

```mermaid
flowchart TD
    Source["Source (.cy)"] --> Lexer["Lexer (Tokens + Base Literals)"]
    Lexer --> Parser["Pratt Parser (LL(2) Hybrid Types)"]
    Parser --> AST["AST + Type Hints"]
    AST --> Compiler["Bytecode Compiler (Type Erasure + Hints)"]
    Compiler --> Proto["CyProto (32-bit Bytecode + Constants)"]
    Proto --> VM["Register VM Dispatch Loop"]
    VM <--> Table["Hybrid Table (0-based Array + Hash + Metatable)"]
    VM <--> GC["Incremental Tri-color GC + Write Barriers"]
```

---

## 2. การแทนค่าข้อมูล (`CyValue`) ใน C23

เนื่องจาก CycleScript รองรับทั้ง **64-bit signed `int`** (สำหรับ Bitwise 64-bit) และ **64-bit `float` (IEEE-754 `double`)** อย่างเต็มรูปแบบ จึงใช้ **16-byte Tagged Union** แทน NaN-boxing 8-byte (ซึ่งจะตัด `int` เหลือแค่ 48-51 บิต):

```c
enum CyValueType : uint8_t {
    CY_VAL_NIL = 0,
    CY_VAL_BOOL,
    CY_VAL_INT,
    CY_VAL_FLOAT,
    CY_VAL_OBJ,     // Heap-allocated GC object (string, table, closure, etc.)
};

typedef struct CyObj CyObj;

typedef struct CyValue {
    enum CyValueType type;
    union {
        bool    boolean;
        int64_t integer;
        double  number;
        CyObj*  obj;
    } as;
} CyValue;

static_assert(sizeof(CyValue) == 16);
```

- **ข้อดี:** เก็บ `int64_t` และ `double` ได้เต็ม 64 บิต ไม่มีปัญหา precision loss ตอนทำ Bitwise, พอร์ตง่ายทุก CPU (x86_64, ARM64, WASM) และคอมไพเลอร์ optimize ได้ดี

---

## 3. โครงสร้าง Heap Object & GC Header (`CyObj`)

Object ทุกตัวที่อยู่บน Heap จะฝัง `CyObj` ไว้ที่ตำแหน่งแรกสุดของ struct (Intrusive Header) เพื่อให้ GC จัดการได้แบบ Uniform:

```c
enum CyObjType : uint8_t {
    CY_OBJ_STRING = 0,
    CY_OBJ_TABLE,
    CY_OBJ_PROTO,       // Compiled function prototype (bytecode + constants)
    CY_OBJ_CLOSURE,     // Function instance + captured upvalues
    CY_OBJ_UPVALUE,     // Open/closed captured variable
    CY_OBJ_NATIVE,      // C host function
};

enum CyGCColor : uint8_t {
    CY_GC_WHITE0 = 0,   // Current white (unmarked)
    CY_GC_WHITE1 = 1,   // Alternate white (used during incremental sweep)
    CY_GC_GRAY   = 2,   // Reachable, children not yet scanned
    CY_GC_BLACK  = 3,   // Reachable, children scanned
};

typedef struct CyObj {
    struct CyObj*   next;       // Intrusive linked list of all allocated objects
    enum CyObjType  type;
    enum CyGCColor  gc_color;
    uint8_t         gc_flags;   // e.g., CY_GC_FINALIZED (__gc already called)
} CyObj;
```

- **Dual-White (`WHITE0` / `WHITE1`):** ช่วยให้ Object ที่ถูกสร้างใหม่ระหว่างรอบ `GC_SWEEP` ได้สี "White รอบถัดไป" ทำให้ไม่โดน Sweep ทิ้งผิดพลาดโดยไม่ต้องหยุดโลก

---

## 4. โครงสร้าง Table (`CyTable`) — 0-Based Array + Hash + Metatable

```c
typedef struct CyTableEntry {
    CyValue key;        // CY_VAL_NIL = empty slot, tombstone flag for deleted
    CyValue value;
    bool    tombstone;
} CyTableEntry;

typedef struct CyTable {
    CyObj          header;

    // 1. Array Part (0-based: index 0 .. array_cap - 1)
    CyValue*       array;
    uint32_t       array_cap;
    uint32_t       array_len;   // Cached contiguous length from 0

    // 2. Hash Part (Power-of-2 open addressing, uses <stdbit.h>)
    CyTableEntry*  entries;
    uint32_t       hash_cap;    // Always 0 or power of 2
    uint32_t       hash_count;

    // 3. Metatable (nullptr if none)
    struct CyTable* metatable;
} CyTable;
```

- **Fast Path:** ถ้า `key` เป็น `CY_VAL_INT` และ `(uint64_t)key.as.integer < table->array_cap` → อ่าน/เขียน `table->array[idx]` ด้วย $O(1)$ ทันที (ไม่ต้อง hash และไม่ต้อง `- 1` แบบ Lua)
- **String Interning:** `CyString` ถูก intern และเก็บ `uint32_t hash` ไว้ล่วงหน้า ทำให้การ lookup field (`player.hp`) เทียบแค่ pointer + cached hash

---

## 5. ระบบ Incremental Tri-color Mark-and-Sweep GC

ออกแบบให้ทำงานเป็น **State Machine** ที่แบ่งงานทีละน้อย (Micro-steps) แทรกไประหว่างการรัน Bytecode เพื่อคุม Pause Time ให้อยู่ในระดับ **microsecond**:

```mermaid
stateDiagram-v2
    [*] --> GC_PAUSE
    GC_PAUSE --> GC_MARK_ROOTS: bytes_allocated >= threshold
    GC_MARK_ROOTS --> GC_PROPAGATE: mark stack/globals/modules
    GC_PROPAGATE --> GC_PROPAGATE: pop N gray objects
    GC_PROPAGATE --> GC_ATOMIC: gray list empty
    GC_ATOMIC --> GC_SWEEP: remark gray_again & flip white
    GC_SWEEP --> GC_SWEEP: sweep N objects
    GC_SWEEP --> GC_FINALIZE: sweep done
    GC_FINALIZE --> GC_PAUSE: run __gc & update threshold
```

### Write Barriers (หัวใจของ Incremental GC)
ทุกครั้งที่โปรแกรมแก้ reference ระหว่างรอบ `GC_PROPAGATE` ต้องผ่าน Barrier:

1. **Backward Barrier (`cy_gc_barrier_back`) — ใช้กับ `CyTable`:**
   - เมื่อ `table` เป็น **Black** และเขียน `value` ที่เป็น **White** ลงไป → เปลี่ยน `table` กลับเป็น **Gray** แล้วใส่ลง `gray_again` list
   - **ข้อดี:** ถ้า Table ถูกแก้ไขรัวๆ ใน 1 เฟรม (เช่น position/inventory) จะติด barrier แค่ครั้งแรกครั้งเดียว ไม่ต้องตรวจซ้ำทุกรอบ
2. **Forward Barrier (`cy_gc_barrier_fwd`) — ใช้กับ `CyClosure`, `CyUpvalue`, และ `setmetatable`:**
   - เมื่อ parent เป็น **Black** และ child เป็น **White** → เปลี่ยน child เป็น **Gray** แล้วใส่ลง `gray_stack` ทันที

### Debt-Based Pacing
- ทุกครั้งที่มีการ allocate memory จะบวกจำนวน byte เข้า `vm->gc_debt`
- เมื่อ `vm->gc_debt > 0` จะเรียก `cy_gc_step(vm, work_budget)` เพื่อทำงาน GC ชิ้นเล็กๆ (เช่น mark 8–16 objects หรือ sweep 32 objects) แล้วลด debt ลง
- สำหรับ Game Loop สามารถเรียก `cy_gc_step_budget(vm, max_microseconds)` ตอนท้ายเฟรม (เช่น เหลือเวลาในเฟรม 0.5ms ค่อยให้ GC ทำความสะอาด) ได้อีกด้วย

---

## 6. รูปแบบ Bytecode (32-bit Instructions)

แต่ละคำสั่งมีขนาด **32 บิต (`uint32_t`)** แบ่งเป็น 3 รูปแบบหลัก:

```
Format iABC : [ OpCode: 8 ] [ A: 8 ] [ B: 8 ] [ C: 8 ]
Format iABx : [ OpCode: 8 ] [ A: 8 ] [     Bx: 16     ]  (unsigned)
Format iAsBx: [ OpCode: 8 ] [ A: 8 ] [    sBx: 16     ]  (signed jump offset)
```

### กลุ่ม OpCodes หลัก (`enum CyOpCode : uint8_t`)

| กลุ่ม | OpCodes ตัวอย่าง | หน้าที่ |
| --- | --- | --- |
| Load / Move | `OP_MOVE`, `OP_LOADK`, `OP_LOADNIL`, `OP_LOADBOOL`, `OP_LOADINT` | ย้ายค่าและโหลดค่าคงที่เข้า Register |
| Table & Meta | `OP_NEWTABLE`, `OP_GETTABLE`, `OP_SETTABLE`, `OP_GETFIELD`, `OP_SETFIELD`, `OP_SELF` | สร้าง/อ่าน/เขียน Table และเตรียม `self` สำหรับ `:` |
| Arithmetic | `OP_ADD`, `OP_SUB`, `OP_MUL`, `OP_DIV`, `OP_MOD`, `OP_POW`, `OP_UNM`, `OP_LEN` | คำนวณ + Fallback ไป Metamethod (`__add`, `__len`, ฯลฯ) |
| Bitwise | `OP_BAND`, `OP_BOR`, `OP_BXOR`, `OP_BNOT`, `OP_SHL`, `OP_SHR`, `OP_USHR` | Bitwise 64-bit `int` + Fallback ไป `__band`, `__bor`, ฯลฯ |
| Type-Hint Fast Path | `OP_ADD_INT`, `OP_SUB_INT`, `OP_MUL_FLOAT` *(Optional Opt)* | Fast-path opcode จาก Type Hints ของ Compiler |
| Compare & Jump | `OP_EQ`, `OP_LT`, `OP_LE`, `OP_TEST`, `OP_JMP` | เปรียบเทียบและกระโดด (`if`, `while`, `break`, `continue`) |
| Iterators | `OP_IPAIRS_PREP`, `OP_IPAIRS_NEXT`, `OP_PAIRS_NEXT` | วนลูป `ipairs` (0-based) และ `pairs` แบบเร็ว |
| Functions | `OP_CALL`, `OP_RETURN`, `OP_CLOSURE`, `OP_GETUPVAL`, `OP_SETUPVAL`, `OP_CLOSE` | เรียกฟังก์ชัน, Multiple Return Values, Closure & Upvalues |
| Modules | `OP_IMPORT`, `OP_EXPORT` | โหลด module แบบ Expression และส่งออก `public` |

---

## 7. Call Frames, Multiple Returns & `pcall` / `xpcall`

- **VM Register Stack:** Flat array ของ `CyValue` (`vm->stack`) ใช้ร่วมกันทุก CallFrame โดยแต่ละ `CyCallFrame` เก็บ `uint32_t base` (จุดเริ่ม register ของฟังก์ชันนั้น), `CyClosure* closure`, และ `const uint32_t* pc`
- **Multiple Return Values:** คำสั่ง `OP_CALL A B C` ระบุจำนวน argument (`B`) และจำนวนค่า return ที่ต้องการ (`C`) ส่วน `OP_RETURN A B` คัดลอกค่า return กลับไปวางที่ `frame->base`
- **Protected Calls (`pcall` / `xpcall`) โดยไม่ใช้ `setjmp`/`longjmp`:**
  - ใช้ **Explicit Error Status (`CyStatus`)** + **CallFrame Unwinding Loop** ใน VM Dispatch Loop:
    - เมื่อเกิด `error(msg)` หรือ Runtime Error → ตั้ง `vm->error_obj = msg` และคืน `CY_ERR_RUNTIME`
    - VM ตรวจว่ามี `CyProtectedFrame` ที่ `pcall`/`xpcall` ปักหมุดไว้หรือไม่
    - ถ้าเป็น `xpcall` → เรียก `errHandler(vm->error_obj)` **ก่อน** unwind stack เพื่อสร้าง Stack Trace
    - ปิด Open Upvalues ทั้งหมดที่สูงกว่าจุดปักหมุด (`cy_close_upvalues`), คืน `frame_count` และ `stack_top`, แล้ววาง `false, err` ลง Register ผลลัพธ์
  - **ข้อดีเหนือ `setjmp`/`longjmp`:** ปลอดภัย 100% เมื่อ embed ในโปรเจกต์ C++ (ไม่ข้าม C++ destructors), ทำงานร่วมกับ ASan/UBSan ได้สมบูรณ์, และดีบักง่ายกว่ามาก

---

## 8. โครงสร้างโปรเจกต์ C23 ที่แนะนำ

```text
CycleScript/
├── CMakeLists.txt           # C23 (-std=c23 -Wall -Wextra -Werror + ASan/UBSan)
├── docs/
│   ├── LANGUAGE_SPEC.md
│   ├── OPERATORS_AND_LITERALS.md
│   ├── ERROR_HANDLING.md
│   └── VM_ARCHITECTURE.md
├── include/
│   └── cyclescript.h        # Public C API สำหรับ Embed ใน Game Engine
├── src/
│   ├── common.h             # Types, macros, <stdbit.h> helpers
│   ├── value.h / value.c    # CyValue & equality/truthiness
│   ├── gc.h / gc.c          # Incremental Tri-color GC & Write Barriers
│   ├── string.h / string.c  # Interned UTF-8 CyString
│   ├── table.h / table.c    # 0-based Hybrid Array/Hash Table & Metatable
│   ├── lexer.h / lexer.c    # Tokenizer (0x, 0b, 0o, _, operators)
│   ├── parser.h / parser.c  # LL(2) Pratt Parser (Optional Hybrid Types)
│   ├── bytecode.h           # 32-bit OpCodes & CyProto
│   ├── compiler.h / compiler.c # AST -> Register Bytecode + Type Erasure
│   ├── vm.h / vm.c          # Register VM Dispatch, pcall/xpcall, import
│   ├── stdlib.h / stdlib.c  # print, ipairs, pairs, setmetatable, pcall, xpcall
│   └── main.c               # CLI Runner (REPL + run .cy files)
└── tests/
    ├── test_lexer.c
    ├── test_table_gc.c      # Stress test Incremental GC & Write Barriers
    └── scripts/             # .cy integration tests
```
