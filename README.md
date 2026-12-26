# CycleScript

A fast, embeddable **Dynamic Register-Based Bytecode VM** written in **Modern C (C23)**, designed for general scripting and game development.

## Key Features
- **Low-Pause Incremental Tri-color GC:** Dual-White mark-and-sweep GC with Backward/Forward Write Barriers, debt-based pacing, and a game-loop frame-budget API (`cy_gc_step_budget(vm, max_us)`).
- **Lua-Style Table & Metatable (0-Based Indexing):** Hybrid contiguous Array Part (`0, 1, 2, ...`) + Power-of-2 Hash Part, `setmetatable` / `getmetatable`, and full metamethod dispatch (`__index`, `__newindex`, `__add`..`__pow`, `__band`..`__ushr`, `__len`, `__tostring`, `__call`, `__eq`, `__lt`, `__le`).
- **Optional Hybrid Typing with Type Erasure:** Write clean optional annotations (`let int count = 0`, `function add(int a, int b) int {}`, `type Vec2 { ... }`) that are **erased at runtime** while powering **type-guided fast-path opcodes** (`OP_ADD_INT`, `OP_SUB_INT`, `OP_MUL_INT`) and the warning-only static checker (`cy check`).
- **Game-Friendly Modules:** Automatic `public` exports, expression-based `import("levels/" + name)`, module caching, and `reload(path)` for hot-reloading.
- **Protected Calls & Sandboxing:** `pcall`, `xpcall` (with pre-unwind `traceback`), `error`, `assert`, plus `cy_vm_set_instruction_limit` for safely running untrusted mods.
- **Bitwise, Base Literals & Compound Assignment:** `0x`, `0b`, `0o`, `_` digit separators, 64-bit bitwise (`&`, `|`, `^`, `~`, `<<`, `>>`, `>>>`), floor division (`//`), power (`**`), and single-LHS compound assignment (`+=`, `//=`, `**=`, `&=`, ...).

## Quick Example

```lua
-- Single-line comment  |  --[ Multi-line comment ]--
public type Vec2 {
    int x
    int y
}

const Vec2 = {}
Vec2.__index = Vec2

function Vec2.new(int x, int y) Vec2 {
    return setmetatable({ x: x, y: y }, Vec2)
}

function Vec2:__add(other) Vec2 {
    return Vec2.new(self.x + other.x, self.y + other.y)
}

function Vec2:__tostring() string {
    return "(" + self.x + ", " + self.y + ")"
}

let Vec2 pos = Vec2.new(3, 4) + Vec2.new(7, 6)
print("Position:", pos) -- Position: (10, 10)
```

## Build & Test (C23 + ASan/UBSan)

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

## CLI Usage

```bash
./build/cy                        # Start interactive REPL (:gc, :quit)
./build/cy examples/hello.cy      # Run a CycleScript file
./build/cy check examples/hello.cy # Run warning-only static checker
./build/cy --tokens examples/hello.cy
```

## Documentation
- [Language & Syntax Specification](docs/LANGUAGE_SPEC.md)
- [Number Base Literals, Bitwise & Compound Assignment](docs/OPERATORS_AND_LITERALS.md)
- [Error Handling (`pcall`, `xpcall`, `error`, `assert`)](docs/ERROR_HANDLING.md)
- [VM & Incremental Tri-color GC Architecture](docs/VM_ARCHITECTURE.md)
- [Project Roadmap](docs/ROADMAP.md)
