# CycleScript: Number Literals & Bitwise Operators

เอกสารนี้แยกอธิบายรายละเอียดของ **เลขฐาน (Number Base Literals)**, **ตัวดำเนินการระดับบิต (Bitwise Operators)**, **Metamethods ที่เกี่ยวข้อง**, และ **ลำดับความสำคัญของ Operator (Operator Precedence)** สำหรับ CycleScript VM

---

## 1. เลขฐาน (Number Base Literals)

CycleScript รองรับเลขฐาน 4 รูปแบบ และรองรับตัวคั่น `_` (Digit Separator) เพื่อให้อ่านเลขยาวๆ หรือ bitmask ได้ง่าย (เช่น `0b1111_0000`, `1_000_000`)

| เลขฐาน | Prefix | ตัวอย่าง | Runtime Type |
| --- | --- | --- | --- |
| ฐาน 10 (Decimal) | *(ไม่มี)* | `42`, `1_000_000`, `-7` | `int` |
| ทศนิยม (Float) | *(ไม่มี)* | `3.14`, `0.5`, `1.5e-3`, `2_500.0` | `float` |
| ฐาน 16 (Hexadecimal) | `0x` / `0X` | `0xFF`, `0x1A_2B`, `0xFF_88_00_FF` | `int` |
| ฐาน 2 (Binary) | `0b` / `0B` | `0b1010`, `0b0001_0101` | `int` |
| ฐาน 8 (Octal) | `0o` / `0O` | `0o755`, `0o644` | `int` |

### กฎการเขียนตัวคั่น `_`
- ใช้คั่นระหว่างตัวเลขได้ (เช่น `0xDEAD_BEEF`, `0b1010_0101`)
- ห้ามวางติดหลัง prefix ทันที (`0x_FF` ❌), ห้ามวางท้ายสุด (`100_` ❌), และห้ามวางซ้อนกัน (`1__0` ❌)

---

## 2. ตัวดำเนินการระดับบิต (Bitwise Operators)

ทำงานบนจำนวนเต็ม **64-bit (`int`)** โดยตรงใน VM (เร็วระดับ 1 CPU instruction)

| Operator | ชื่อ | การทำงาน | ตัวอย่าง |
| --- | --- | --- | --- |
| `&` | Bitwise AND | เป็น `1` เมื่อบิตทั้งสองฝั่งเป็น `1` | `0b1100 & 0b1010` → `0b1000` |
| `\|` | Bitwise OR | เป็น `1` เมื่อบิตฝั่งใดฝั่งหนึ่งเป็น `1` | `0b1100 \| 0b1010` → `0b1110` |
| `^` | Bitwise XOR | เป็น `1` เมื่อบิตทั้งสองฝั่งต่างกัน | `0b1100 ^ 0b1010` → `0b0110` |
| `~` | Bitwise NOT | กลับบิตทั้งหมด (Unary, Two's complement) | `~0` → `-1` |
| `<<` | Left Shift | เลื่อนบิตไปทางซ้าย เติม `0` ด้านขวา | `1 << 3` → `8` |
| `>>` | Arithmetic Right Shift | เลื่อนบิตไปทางขวา รักษาบิตเครื่องหมาย (sign bit) | `-8 >> 1` → `-4` |
| `>>>` | Logical Right Shift | เลื่อนบิตไปทางขวา เติม `0` ด้านซ้ายเสมอ (unsigned) | `-1 >>> 60` → `15` |

### พฤติกรรมของ Operand ที่ไม่ใช่ `int`
1. หาก operand เป็น `int` ทั้งคู่ → ทำ bitwise บน 64-bit integer ทันที (Fast path)
2. หาก operand เป็น `float` ที่ไม่มีเศษทศนิยม (เช่น `4.0`) และอยู่ในช่วงของ `int64` → แปลงเป็น `int` อัตโนมัติ (เหมือน Lua 5.3+); หากมีเศษทศนิยม (เช่น `4.5`) → เกิด Runtime Error
3. หาก operand เป็น `table` ที่มี Metatable → เรียก Metamethod ที่ตรงกัน

---

## 3. Compound Assignment (การกำหนดค่าแบบย่อ)

CycleScript รองรับ Compound Assignment ทั้งหมวด **คณิตศาสตร์** และ **Bitwise** (แนวเดียวกับ Luau / JS):

| หมวด | Operators | เทียบเท่ากับ |
| --- | --- | --- |
| คณิตศาสตร์ (Arithmetic) | `+=`, `-=`, `*=`, `/=`, `//=`, `%=`, `**=` | `a = a <op> b` |
| ระดับบิต (Bitwise) | `&=`, `\|=`, `^=`, `<<=`, `>>=`, `>>>=` | `a = a <op> b` |

### คณิตศาสตร์เพิ่มเติม: Power (`**`) และ Floor Division (`//`)
- **ยกกำลัง (`**` / `**=`):** เช่น `2 ** 3` → `8`, `x **= 2` (Right-associative: `2 ** 3 ** 2 == 2 ** (3 ** 2) == 512`, Metamethod: `__pow(a, b)`)
- **หารปัดเศษลง (`//` / `//=`):** เช่น `10 // 3` → `3`, `-7 // 2` → `-4` (ปัดลงหา $-\infty$ เหมือน Lua/Python, Metamethod: `__idiv(a, b)`)
  *(หมายเหตุ: คอมเมนต์บรรทัดเดียวใช้ `--` แทน `//` เพื่อไม่ให้ชนกับ Floor Division)*

### กฎการทำงานสำคัญใน VM
1. **ประเมินฝั่งซ้าย (LHS) แค่ครั้งเดียว (Single Evaluation):**
   เช่น `items[nextIndex()] += 1` ตัว VM จะเรียก `nextIndex()` **เพียง 1 ครั้ง** แล้วนำ key เดิมมาอ่านค่า, บวก, และเขียนกลับลงช่องเดิม (ไม่ประเมิน `nextIndex()` ซ้ำสองรอบ)
2. **ห้ามใช้กับตัวแปร `const`:**
   - `MAX_HP += 10` → Compile/Runtime Error (ไม่สามารถเปลี่ยน binding ของ `const`)
   - แต่ใช้กับ field ข้างใน Table ที่เก็บใน `const` ได้ เช่น `player.hp -= 10` ✅
3. **ทำงานร่วมกับ Metatable อัตโนมัติ:**
   - อ่านค่าเดิมผ่าน `__index` (ถ้าไม่มี key)
   - คำนวณผ่าน Metamethod ของ operator นั้นๆ (เช่น `pos += vel` เรียก `__add`, `flags |= mask` เรียก `__bor`)
   - เขียนค่ากลับผ่าน `__newindex` (ถ้าเป็น key ใหม่)

```js
let int hp = 100
hp -= 25           -- 75
hp //= 2           -- 37 (Floor division)
hp **= 2           -- 1369 (Power)

let string msg = "Hello"
msg += ", World!"  -- "Hello, World!"

-- ใช้งานกับ Table & Metatable
pos += vel         -- เรียก __add ของ Vec2 แล้วกำหนดค่ากลับให้ pos
flags |= 0b0100    -- เปิด bit ที่ 2
flags &= ~0b0001   -- ปิด bit ที่ 0
```

---

## 4. Metamethods สำหรับ Bitwise & Arithmetic พิเศษ

สอดคล้องกับระบบ Metatable ของ CycleScript ทำให้สามารถทำ Bitset / BigInt / Custom Flags เองได้:

| Operator | Metamethod |
| --- | --- |
| `//` | `__idiv(a, b)` |
| `**` | `__pow(a, b)` |
| `&` | `__band(a, b)` |
| `\|` | `__bor(a, b)` |
| `^` | `__bxor(a, b)` |
| `~` | `__bnot(a)` |
| `<<` | `__shl(a, b)` |
| `>>` | `__shr(a, b)` |
| `>>>` | `__ushr(a, b)` |

---

## 5. ลำดับความสำคัญของ Operator (Operator Precedence)

เรียงจาก **ความสำคัญสูงสุด (บน) → ต่ำสุด (ล่าง)** (ใช้เป็นอ้างอิงตรงสำหรับ Pratt Parser):

| ลำดับ | กลุ่ม | Operators | Associativity |
| --- | --- | --- | --- |
| 1 | Member / Call / Index | `.`, `:`, `()`, `[]` | Left-to-right |
| 2 | Unary | `-`, `!`, `~`, `#` | Right-to-left |
| 3 | Power | `**` | Right-to-left |
| 4 | Multiplicative | `*`, `/`, `//`, `%` | Left-to-right |
| 5 | Additive | `+`, `-` | Left-to-right |
| 6 | Bitwise Shift | `<<`, `>>`, `>>>` | Left-to-right |
| 7 | Bitwise AND | `&` | Left-to-right |
| 8 | Bitwise XOR | `^` | Left-to-right |
| 9 | Bitwise OR | `\|` | Left-to-right |
| 10 | Relational | `<`, `<=`, `>`, `>=` | Left-to-right |
| 11 | Equality | `==`, `!=` | Left-to-right |
| 12 | Logical AND | `&&` | Left-to-right |
| 13 | Logical OR | `\|\|` | Left-to-right |
| 14 | Assignment | `=`, `+=`, `-=`, `*=`, `/=`, `//=`, `%=`, `**=`, `&=`, `\|=`, `^=`, `<<=`, `>>=`, `>>>=` | Right-to-left |

> **หมายเหตุ:** ลำดับความสำคัญของ Bitwise (`<< >> >>>` → `&` → `^` → `|`) อยู่ **สูงกว่า** Comparison (`==`, `<`) เหมือนใน Go/Lua/Rust ทำให้เขียน `if ((flags & MASK) != 0)` หรือ `if (flags & MASK == MASK)` ได้ไม่พลาดง่ายเหมือนภาษา C

---

## 6. ตัวอย่างการใช้งานจริง (สายเกม)

### Collision Layer Bitmask (เลขฐาน 2 + Bitwise)
```js
public const int LAYER_PLAYER = 0b0001
public const int LAYER_ENEMY  = 0b0010
public const int LAYER_WALL   = 0b0100
public const int LAYER_BULLET = 0b1000

// ตัวละครชนกับศัตรูและกำแพงได้
let int mask = LAYER_ENEMY | LAYER_WALL

public function canCollide(int layerMask, int targetLayer) bool {
    return (layerMask & targetLayer) != 0
}

// ปิดการชนกำแพง (เช่น เปิดโหมดทะลุกำแพง)
mask &= ~LAYER_WALL
```

### แยกสี RGBA จากเลขฐาน 16 (Hex + Shift + Mask)
```js
const int ORANGE = 0xFF_88_00_FF // R=0xFF, G=0x88, B=0x00, A=0xFF

public function unpackRGBA(int color) {
    return {
        r: (color >>> 24) & 0xFF,
        g: (color >>> 16) & 0xFF,
        b: (color >>> 8)  & 0xFF,
        a: color & 0xFF
    }
}
```
