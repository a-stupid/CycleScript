# CycleScript Roadmap

แผนการพัฒนา **CycleScript VM (Modern C / C23)** แบ่งออกเป็น 5 Milestone หลัก ตั้งแต่แกนหลักของ Runtime ไปจนถึงเครื่องมือสำหรับ Game Engine

---

## Milestone 1: Core Runtime, Incremental GC & Lexer — ✅ เสร็จแล้ว
- [x] โครงสร้างโปรเจกต์ C23 (`CMakeLists.txt`, `-Wall -Wextra -Werror`, ASan + UBSan)
- [x] `CyValue` 16-byte Tagged Union (64-bit `int`, 64-bit `float`, `bool`, `nil`, `CyObj*`)
- [x] Interned UTF-8 `CyString` พร้อม Weak Intern Table sweep
- [x] **Incremental Tri-color Mark-and-Sweep GC** (Dual-White, Backward/Forward Write Barriers, Debt-based pacing)
- [x] **0-Based Hybrid `CyTable`** (Array Part เริ่มที่ `0` + Power-of-2 Hash Part + `setmetatable`/`getmetatable` + `pairs` cursor)
- [x] **Lexer** (เลขฐาน `0x`, `0b`, `0o`, `_` separator, Bitwise, Power `**`, Floor Division `//`, Compound Assignment, `--` / `--[ ... ]--` comments)
- [x] Unit Tests ผ่านครบ 100% ภายใต้ ASan + UBSan (`test_gc_table`, `test_lexer`)

---

## Milestone 2: Parser, Bytecode Compiler & Register VM (Core Execution) — ✅ เสร็จแล้ว
- [x] **AST & LL(2) Pratt Parser**
  - รองรับ Optional Hybrid Types (`let int x = 0`, `function f(int a) string {}`, `type ...`)
  - รองรับ `public`, `let`, `const`, `function`, `Vec2:method()`, `Vec2.func()`, `if/else`, `while`, `for ... in`, `break`, `continue`, `return`
  - รองรับ Compound Assignment แบบ Single LHS Evaluation
- [x] **Type Erasure & Bytecode Compiler**
  - ตัด Type ทิ้งตอนคอมไพล์เป็น 32-bit Register Bytecode (`iABC`, `iABx`, `iAsBx`)
- [x] **Register VM Dispatch Loop**
  - คำสั่ง Arithmetic (`+`, `-`, `*`, `/`, `//`, `%`, `**`), Bitwise (`&`, `|`, `^`, `~`, `<<`, `>>`, `>>>`), Comparison, Logical
  - Call Frames, Function Calls, Multiple Return Values
  - Closures & Upvalues (`OP_CLOSURE`, `OP_GETUPVAL`, `OP_SETUPVAL`, `OP_CLOSE`)
  - Built-ins พื้นฐาน (`print`, `setmetatable`, `getmetatable`, `typeof`, `ipairs`, `pairs`) และ `__index` table lookup

---

## Milestone 3: Lua-Style OOP, Error Handling & Game Modules — ✅ เสร็จแล้ว
- [x] **Metatable Dispatch เต็มรูปแบบ:**
  - `__index` (table & function), `__newindex` (table & function), `__add`, `__sub`, `__mul`, `__div`, `__idiv`, `__mod`, `__pow`, `__unm`, `__len`, `__tostring`, `__call`, `__eq`, `__lt`, `__le`, `__band`, `__bor`, `__bxor`, `__bnot`, `__shl`, `__shr`, `__ushr`
- [x] **Protected Calls & Error Unwinding:**
  - `error(msg)`, `assert(cond, msg)`, `pcall(fn, ...)`, `xpcall(fn, handler, ...)`, `traceback(err)`
  - Explicit `CyStatus` unwinding (ไม่ใช้ `setjmp`/`longjmp`) + ปิด Upvalues อัตโนมัติ
- [x] **Built-in Iterators & Stdlib:**
  - `ipairs(tbl)` (0-based), `pairs(tbl)`, `setmetatable`, `getmetatable`, `print`, `typeof`, `tostring`, `tonumber`, `math`
- [x] **Module System (`public` & `import`):**
  - Expression `import(path)` รองรับ Dynamic path + Module caching + `OP_EXPORT`
  - `reload(path)` สำหรับ Hot-Reloading สคริปต์ระหว่างรันเกม

---

## Milestone 4: Performance & Game Engine Integration — ✅ เสร็จแล้ว
- [x] **Frame-Budget GC API:** `cy_gc_step_budget(vm, max_us)` สำหรับคุมงบเวลา GC ต่อเฟรมเกม
- [x] **Type-Guided Fast Paths:** Fast-path Opcodes (`OP_ADD_INT`, `OP_SUB_INT`, `OP_MUL_INT`) จาก Type Hints พร้อม Dynamic Fallback อัตโนมัติ
- [x] **Public C Embedding API (`cyclescript.h`):**
  - ลงทะเบียน C Host Functions (`cy_vm_register_fn`) และอ่าน/เขียน Globals (`cy_vm_set_global_*` / `cy_vm_get_global_*`) โดยใช้แค่ `<cyclescript.h>`
  - Sandbox Instruction Limit (`cy_vm_set_instruction_limit`) กันสคริปต์ Mod วนลูปไม่รู้จบ
- [x] **CLI & REPL:** รันไฟล์ `.cy` ตรงๆ (`cy main.cy`), `--tokens`, `--version` และ Interactive REPL (`cy` / `cy --repl`)

---

## Milestone 5: Developer Tooling (LSP & Optional Type Checker) — 🚧 กำลังพัฒนา
- [x] **Warning-only Static Checker (`cy check` & `cy_check_source`):** แจ้งเตือน type ไม่ตรง, จำนวน argument ผิด, reassign `const`, และตัวแปรพิมพ์ผิด โดยไม่บล็อกการรัน
- [ ] **LSP Server (VS Code / Neovim):** Autocomplete จาก `type`, Go-to-Definition, Hover docs
