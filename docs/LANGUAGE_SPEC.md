# CycleScript Language & VM Specification (Draft v0.1)

เอกสารนี้อธิบายการออกแบบภาษา **CycleScript** ซึ่งเป็นภาษาสคริปต์แบบ **Dynamic VM** ที่ออกแบบมาให้เหมาะกับการพัฒนาโปรแกรมทั่วไปและงานสายเกม (Game Scripting) โดยมีจุดเด่นคือ:

- **Zero/Low-Pause GC:** ใช้ **Incremental Tri-color Mark-and-Sweep GC** แทน Stop-The-World (STW) แบบเดิม เพื่อลดอาการกระตุกขณะรันเกม
- **Lua-Style Table & Metatable:** โครงสร้างข้อมูลหลักคือ Table + Metatable (`setmetatable` / `getmetatable`) รองรับ OOP และการเปลี่ยนแปลงข้อมูลตอน Runtime ได้อย่างอิสระ
- **Optional Hybrid Typing (Type Erasure):** เขียน Type ได้แบบกระชับ (`let int count = 0`, `function test(int data) string {}`) ไม่บังคับตรง Type ตอนรัน และ **ตัด Type ทิ้งตอน Runtime** เพื่อความเร็วสูงสุด โดยยังคงใช้เป็น Compiler Hint และเครื่องมือช่วยพัฒนา (LSP / Warning)
- **Game-Friendly Module System:** ใช้ `public` สำหรับส่งออก และ `import(...)` แบบ Expression รองรับการโหลดแบบ Dynamic และ Hot-Reloading

> **เอกสารเพิ่มเติม:**
> - แผนการพัฒนา (Roadmap): [ROADMAP.md](./ROADMAP.md)
> - เลขฐาน, Bitwise Operators, Floor Division (`//`), Power (`**`), Compound Assignment และ Precedence: [OPERATORS_AND_LITERALS.md](./OPERATORS_AND_LITERALS.md)
> - การจัดการ Error (`pcall`, `xpcall`, `error`, `assert`) และ Multiple Return Values: [ERROR_HANDLING.md](./ERROR_HANDLING.md)
> - สถาปัตยกรรม VM (C23), 32-bit Register Bytecode และ Incremental Tri-color GC: [VM_ARCHITECTURE.md](./VM_ARCHITECTURE.md)

---

## 1. ภาพรวมโครงสร้างภาษา (Lexical & Syntax Basics)

- **นามสกุลไฟล์ (แนะนำ):** `.cy`
- **Block:** ใช้ปีกกา `{ ... }`
- **Statement Termination:** จบคำสั่งด้วยการขึ้นบรรทัดใหม่ (ไม่บังคับ `;` แต่ใส่ได้ถ้าต้องการเขียนหลายคำสั่งในบรรทัดเดียว)
- **Comments:** ใช้ `--` สำหรับคอมเมนต์บรรทัดเดียว (สไตล์ Lua เพื่อให้ `//` ใช้เป็น Floor Division เช่น `10 // 3`) และ `--[ ... ]--` สำหรับคอมเมนต์หลายบรรทัด
  ```lua
  -- คอมเมนต์บรรทัดเดียว

  --[
     คอมเมนต์หลายบรรทัด
  ]--
  ```

### Keywords หลัก
| หมวด | Keywords |
| --- | --- |
| การประกาศ & Visibility | `public`, `let`, `const`, `function`, `type` |
| ค่าพื้นฐาน | `nil`, `true`, `false`, `self` |
| Control Flow | `if`, `else`, `while`, `for`, `in`, `break`, `continue`, `return` |
| Module | `import` |

---

## 2. ชนิดข้อมูลพื้นฐาน (Runtime Value Types)

ในระดับ VM มีชนิดข้อมูลพื้นฐาน 7 ชนิด:

1. `nil` — ไม่มีค่า
2. `bool` — `true` / `false`
3. `int` — จำนวนเต็ม (64-bit signed integer)
4. `float` — ทศนิยม (64-bit IEEE-754 floating point)
5. `string` — ข้อความ (Immutable, UTF-8, Interned สำหรับ string สั้น/ชื่อ field)
6. `function` — ฟังก์ชัน / Closure (First-class value)
7. `table` — โครงสร้างข้อมูลหลัก (Array + Hash Map + Object + Metatable)

---

## 3. ตัวแปรและค่าคงที่ (`let` & `const`)

- **Default Visibility เป็น Private** ภายในไฟล์ หากต้องการเปิดให้ไฟล์อื่นเข้าถึงได้ให้เติม `public` นำหน้า
- สามารถระบุ Type หรือละไว้ก็ได้ โดยวาง Type ไว้ **หน้าชื่อตัวแปร**

```js
// ตัวแปรเปลี่ยนค่าได้ (Mutable)
let count = 0
let int score = 100
let string playerName = "Hero"

// ค่าคงที่ (Immutable Binding)
const MAX_RETRY = 3
public const string VERSION = "0.1.0"

// const กับ Table: ห้าม reassign ตัวแปร แต่เพิ่ม/แก้ไข field ข้างในได้
const Vec2 = {}
Vec2.x = 10       // ผ่าน
// Vec2 = 123     // Error: cannot reassign const binding
```

---

## 4. ฟังก์ชันและ Method (`function`)

### รูปแบบการประกาศ
- ระบุ Type ของ Parameter ไว้ **หน้าชื่อ Parameter** (`int data`)
- ระบุ Return Type ไว้ **หลังวงเล็บปิด `)` ก่อนปีกกา `{`**
- Type ทั้งหมดเป็น **Optional** (ไม่ใส่เลย หรือใส่แค่บางตัวก็ได้)

```js
// ใส่ Type ครบ
public function add(int a, int b) int {
    return a + b
}

// ไม่ใส่ Type เลย
function greet(name) {
    return "Hello, " + name
}

// Anonymous function (First-class)
const square = function(int x) int {
    return x * x
}
```

### Method และ Function บน Table (สไตล์ Lua)
รองรับครบทั้ง 3 รูปแบบ:

```js
const Vec2 = {}
Vec2.__index = Vec2

// 1. แบบ Colon (:) — แทรก `self` เป็น parameter แรกให้อัตโนมัติ
function Vec2:__len() int {
    return 2
}

function Vec2:length() float {
    return math.sqrt(self.x * self.x + self.y * self.y)
}

// 2. แบบ Dot (.) — ไม่แทรก `self` (เหมาะกับ Constructor / Static function)
function Vec2.new(float x, float y) Vec2 {
    return setmetatable({ x: x, y: y }, Vec2)
}

// 3. แบบ Assign Anonymous Function ตรงๆ
Vec2.__tostring = function(self) string {
    return "(" + self.x + ", " + self.y + ")"
}
```

### การเรียกใช้งาน
- `pos:length()` → เทียบเท่า `pos.length(pos)` (ส่ง `pos` เข้าไปเป็น `self` อัตโนมัติ)
- `Vec2.new(10, 20)` → เรียกฟังก์ชันปกติ ไม่ส่ง `self`

---

## 5. ระบบ Type (Optional Hybrid + Type Erasure)

### กฎการทำงานของ Type
1. **ไม่บังคับตอน Runtime (Unchecked):** การส่งค่าหรือกำหนดค่าที่ไม่ตรงกับ Type Annotation **จะไม่ทำให้โปรแกรมพังตอนรัน**
2. **ตัดทิ้งตอน Runtime (Type Erasure):** เมื่อคอมไพล์เป็น Bytecode จะไม่สร้างโค้ดเช็ก Type ตอนรัน (Zero runtime overhead)
3. **ประโยชน์ของ Type:**
   - **Compiler Hints:** คอมไพเลอร์สามารถใช้ Type ช่วย Optimize ได้ เช่น Pre-allocate ขนาด Table ตามจำนวน field ใน `type` หรือเลือกใช้ Fast-path Opcode สำหรับตัวเลข
   - **Developer Tooling (LSP / Linter):** ใช้ทำ Autocomplete, Go-to-Definition และแสดง Warning เบาๆ เมื่อพิมพ์ชื่อ field ผิดโดยไม่บล็อกการรัน

### การประกาศ `type`
```js
// Structural Type (บอกรูปร่างของ Table)
public type Vec2 {
    float x
    float y
    function length() float
}

// Union & Literal Types (เหมาะกับ State / Enum ในเกม)
public type PlayerState = "idle" | "run" | "jump" | "dead"

// Nullable
let Vec2 | nil targetPos = nil

// Intersection (สำหรับ Mixin / การขยาย Table)
public type Boss = Enemy & {
    int phase
    function castUlt()
}

// Function / Callback Type
public type OnDamage = function(Enemy target, int amount)
```

### กฎการ Parse (LL(2) ไม่กำกวม)
- **หลัง `let` / `const`:** ถ้าเจอ `<IDENT>` ตามด้วย `=` หรือจบบรรทัด → ไม่มี Type; ถ้าเจอ `<TYPE> <IDENT>` → มี Type
- **ใน Parameter List:** ถ้าเจอ `<IDENT>` ตามด้วย `,` หรือ `)` หรือ `=` → ไม่มี Type; ถ้าเจอ `<TYPE> <IDENT>` → มี Type
- **Return Type:** หลัง `)` ถ้าเจอ `{` ทันที → ไม่มี Return Type; ถ้าไม่ใช่ `{` → อ่านเป็น Return Type แล้วตามด้วย `{`

---

## 6. โครงสร้างข้อมูล: Table และ Metatable (สไตล์ Lua)

**Table** คือโครงสร้างข้อมูลอเนกประสงค์ตัวเดียวของภาษา (ทำหน้าที่เป็นทั้ง Array, Dictionary/Map, Object, และ Module) โดย **Index ของ Array และ Table เริ่มต้นที่ `0` (0-based indexing)**

```js
// Array-style (0-based indexing)
let items = [10, 20, 30]
let first = items[0]   // 10
let last  = items[2]   // 30

// Map / Object-style
let player = {
    name: "Hero",
    hp: 100
}

// ใช้ key ตัวเลขใน Table ก็เริ่มที่ 0 เช่นกัน
let grid = {}
grid[0] = "start"
grid[1] = "middle"

// แก้ไข/เพิ่ม field ตอน runtime ได้อิสระ
player.isAlive = true
```

### Metatable API
ใช้ชื่อเต็มแบบ Lua เพื่อความชัดเจน:
- `setmetatable(table, metatable)` — ผูก `metatable` ให้ `table` และคืนค่า `table` นั้นกลับมา
- `getmetatable(table)` — คืนค่า `metatable` ของ `table` (หรือ `nil` ถ้าไม่มี)

### Metamethods มาตรฐาน
| Metamethod | การทำงาน |
| --- | --- |
| `__index` | ทำงานเมื่ออ่าน key ที่ไม่มีใน table (รับได้ทั้ง table หรือ function — หัวใจของ OOP Inheritance) |
| `__newindex` | ทำงานเมื่อเขียนค่าลง key ที่ยังไม่มีใน table |
| `__add`, `__sub`, `__mul`, `__div`, `__mod`, `__pow` | Operator overloading ทางคณิตศาสตร์ |
| `__eq`, `__lt`, `__le` | การเปรียบเทียบ (`==`, `<`, `<=`) |
| `__len` | การหาความยาว (`#obj` หรือ `len(obj)`) |
| `__tostring` | การแปลงเป็น string |
| `__call` | ทำให้ table ถูกเรียกเหมือนฟังก์ชันได้ (`obj(...)`) |
| `__gc` | Finalizer ก่อนที่ GC จะเก็บกู้ table (รองรับการคืน resource ฝั่ง native/engine) |

### ตัวอย่าง OOP Inheritance ด้วย Metatable
```js
// Base "Class"
public const Entity = {}
Entity.__index = Entity

function Entity.new(string name) {
    return setmetatable({ name: name, hp: 100 }, Entity)
}

function Entity:takeDamage(int amount) {
    self.hp = self.hp - amount
}

// Subclass สืบทอดจาก Entity
public const Boss = setmetatable({}, Entity)
Boss.__index = Boss

function Boss.new(string name, int phase) {
    let self = setmetatable(Entity.new(name), Boss)
    self.phase = phase
    return self
}

function Boss:enrage() {
    self.phase = self.phase + 1
}
```

---

## 7. ระบบ Module (`public` & `import`)

ออกแบบมาให้เหมาะกับงานสายเกมที่ต้องการ **Dynamic Loading**, **Lazy Loading**, และ **Hot-Reloading**

- `import(path)` เป็น **Expression** ไม่จำเป็นต้องอยู่บนสุดของไฟล์เท่านั้น
- ทุกสัญลักษณ์ที่ประกาศด้วย `public` ในไฟล์จะถูกรวบรวมเป็น **Module Table** คืนกลับให้อัตโนมัติ (ไม่ต้องเขียน `return M` ท้ายไฟล์เหมือน Lua)
- ผลลัพธ์ของ `import(path)` ถูก Cache ไว้ใน VM และสามารถสั่งล้าง Cache เพื่อทำ Hot-Reload ได้ (เช่น `reload(path)`)

```js
// ไฟล์ entities/player.cy
const MAX_HP = 100 // private

// ไม่ต้องใส่ public ก็ใช้งานได้ เพราะ object ที่คืนจาก spawn() ผูก metatable Player ติดไปด้วยแล้ว
// (จะใส่ `public const Player = {}` ก็ต่อเมื่ออยากให้ไฟล์ข้างนอกนำไปทำ setmetatable({}, playerMod.Player) หรือสืบทอดต่อเอง)
const Player = {}
Player.__index = Player

function Player:heal(int amount) {
    self.hp = self.hp + amount
}

public function spawn(float x, float y) {
    return setmetatable({ x: x, y: y, hp: MAX_HP }, Player)
}
```

```js
// ไฟล์ main.cy
// 1. โหลดแบบปกติบนสุดของไฟล์
const playerMod = import("entities/player")
let p = playerMod.spawn(0, 0)
p:heal(20) // เรียก method บน Player ได้ตามปกติ แม้ Player จะเป็น private ใน entities/player.cy

// 2. โหลดแบบ Dynamic ตามตัวแปร (เหมาะกับด่าน / Mod / Plugin)
function loadLevel(string levelName) {
    const level = import("levels/" + levelName)
    level.start()
}
```

---

## 8. Control Flow & Iterators

รองรับ `if / else if / else`, `while`, `for ... in`, รวมถึง **`continue`** และ **`break`** ในทุก loop และมี built-in iterator **`ipairs`** กับ **`pairs`** สไตล์ Luau:

- `ipairs(table)` — วนส่วนที่เป็น Array เรียงลำดับตั้งแต่ index **`0, 1, 2, ...`** (ตามกฎ 0-based indexing) จนกว่าจะเจอ `nil`
- `pairs(table)` — วนทุกคู่ `key, value` ทั้งหมดใน Table (ทั้งส่วน Array และ Hash Part)

```js
// if / else if / else
if (hp <= 0) {
    die()
} else if (hp < 20) {
    warnLowHp()
} else {
    idle()
}

// while พร้อม continue และ break
while (running) {
    if (isPaused) {
        continue // ข้ามรอบนี้ไปเช็กเงื่อนไขรอบถัดไป
    }
    if (shouldQuit) {
        break    // ออกจาก loop ทันที
    }
    update(dt)
}

// for-in กับ ipairs (0-based: i = 0, 1, 2, ...)
for i, item in ipairs(items) {
    if (item == nil) {
        break
    }
    if (item.disabled) {
        continue
    }
    process(i, item)
}

// for-in กับ pairs (วนทุก key-value ใน Table)
for k, v in pairs(player) {
    print(k, v)
}
```

---

## 9. สถาปัตยกรรม VM และระบบจัดการ Memory

### Execution Pipeline
```mermaid
flowchart LR
    Src["Source (.cy)"] --> Lex["Lexer"]
    Lex --> Parse["Parser (LL(2) Hybrid Types)"]
    Parse --> AST["AST + Type Hints"]
    AST --> Erase["Type Erasure & Bytecode Compiler"]
    Erase --> BC["Bytecode"]
    BC --> VM["CycleScript VM"]
    VM <--> GC["Incremental Tri-color GC"]
```

### Table Representation ภายใน VM
- แบ่งโครงสร้าง Table ออกเป็น **2 ส่วน** (แนวเดียวกับ Lua แต่ใช้ **0-based indexing**):
  1. **Array Part:** เก็บ key จำนวนเต็มที่ต่อเนื่องกันตั้งแต่ `0, 1, 2, ..., n - 1` เป็น flat array เข้าถึงด้วย $O(1)$ โดยไม่ต้อง hash (และไม่ต้องบวก/ลบ offset `-1` แบบ Lua)
  2. **Hash Part:** เก็บ key ชนิดอื่น (string, table, เลขติดลบ, หรือเลขที่กระโดดห่าง) และรองรับการเพิ่ม/ลบ key ตอน runtime ได้อิสระ

### Memory Management: Incremental Tri-color Mark-and-Sweep GC
เพื่อหลีกเลี่ยงปัญหา **Stop-The-World (STW)** ที่ทำให้เกมกระตุก CycleScript VM ใช้ **Incremental Tri-color GC** ที่แบ่งงานเก็บขยะเป็นชิ้นเล็กๆ แทรกทำงานไประหว่างการรัน Bytecode:

- **Tri-color States:**
  - **White:** Object ที่ยังไม่ถูกตรวจสอบ (ถ้าจบรอบ Mark ยังเป็น White จะถูกเก็บคืน)
  - **Gray:** Object ที่เข้าถึงได้แล้ว แต่ยังไม่ได้ไล่ตรวจลูก (reference ข้างใน)
  - **Black:** Object ที่ตรวจสอบครบทั้งตัวเองและลูกแล้ว
- **Write Barrier:**
  - ทุกครั้งที่ VM เขียน reference ใหม่ลงใน Table/Object ที่เป็น **Black** (เช่น `blackObj.x = whiteObj`) ตัว Write Barrier จะเปลี่ยน `blackObj` กลับเป็น **Gray** (Backward barrier) หรือเปลี่ยน `whiteObj` เป็น **Gray** (Forward barrier) เพื่อให้แน่ใจว่า GC จะไม่เผลอลบ Object ที่เพิ่งถูกเชื่อมโยงใหม่ระหว่างรอบ Incremental Mark
- **Pacing (การคุมจังหวะ):**
  - ทุกครั้งที่มีการ Allocate memory ใหม่ VM จะทำงาน GC step เล็กๆ ตามสัดส่วน (Debt-based pacing) ทำให้ Pause time อยู่ในระดับ **microsecond** และไม่เกิดเฟรมตกในเกม
