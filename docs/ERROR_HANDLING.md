# CycleScript: Error Handling (`pcall`, `xpcall`, `error`, `assert`)

CycleScript ใช้ระบบจัดการข้อผิดพลาดแบบ **Protected Call (`pcall` / `xpcall`)** สไตล์ Lua/Luau แทน `try / catch` เพื่อให้ Syntax กระชับ, ตัว VM เรียบง่าย, และเหมาะกับการรันสคริปต์เกม/Mod ที่ต้องดัก Error ไม่ให้เกมทั้งเกมแครช

---

## 1. การโยน Error (`error` & `assert`)

- **`error(message)`** — หยุดการทำงานของ Call Frame ปัจจุบันและโยนค่า `message` (เป็น string, table, หรือค่าใดก็ได้) ขึ้นไปยัง `pcall` / `xpcall` ที่ใกล้ที่สุด
- **`assert(condition, message)`** — ถ้า `condition` เป็น falsy (`false` หรือ `nil`) จะเรียก `error(message)` ทันที; ถ้าเป็น truthy จะคืนค่า `condition` กลับไป

```js
public function divide(float a, float b) float {
    assert(b != 0, "division by zero")
    return a / b
}

function loadConfig(string path) {
    if (path == "") {
        error({ code: 400, msg: "empty config path" }) // โยนเป็น Table ก็ได้
    }
}
```

---

## 2. `pcall` (Protected Call)

รันฟังก์ชันภายใต้โหมดป้องกัน Error โดยรับฟังก์ชันและอาร์กิวเมนต์ที่ต้องการส่งต่อ:

```js
let ok, result = pcall(fn, arg1, arg2, ...)
```

- **กรณีสำเร็จ:** คืนค่า `true` ตามด้วยค่า return ทั้งหมดของ `fn`
- **กรณีเกิด Error:** ไม่ทำให้โปรแกรมพัง แต่คืนค่า `false` ตามด้วยค่า `err` ที่ถูกโยนออกมา

```js
let ok, val = pcall(divide, 10, 0)
if (!ok) {
    print("Error:", val) // Error: division by zero
} else {
    print("Result:", val)
}

// ใช้กับ Anonymous Function ได้สะดวกมาก
let ok2, data = pcall(function() {
    const mod = import("mods/user_script")
    return mod.init()
})
```

---

## 3. `xpcall` (Extended Protected Call)

เหมือน `pcall` แต่รับ **`errHandler`** เพิ่มเข้ามาเป็นตัวที่ 2:

```js
let ok, result = xpcall(fn, errHandler, arg1, arg2, ...)
```

### จุดต่างสำคัญจาก `pcall`
- `errHandler(err)` จะถูกเรียก **ก่อนที่ VM จะ unwind Call Stack** ทำให้สามารถดึง **Stack Trace** เต็มๆ ของจุดที่พังได้ (เช่น ผ่าน `traceback(err)`) ซึ่งสำคัญมากสำหรับการดีบักเกมและระบบ Mod
- ค่าที่ `errHandler` return ออกมา จะกลายเป็นค่า error ที่ `xpcall` คืนให้ผู้เรียก

```js
function onScriptError(err) string {
    return "[ModCrash] " + traceback(err)
}

let ok, res = xpcall(function() {
    const mod = import("mods/broken_mod")
    mod.onUpdate(0.016)
}, onScriptError)

if (!ok) {
    logError(res) // ได้ทั้งข้อความ Error และ Stack Trace เต็มๆ โดยเกมไม่แครช
}
```

---

## 4. Multiple Return Values (การคืนค่าหลายตัว)

เพื่อให้ `pcall`, `xpcall`, `ipairs`, และ `pairs` ทำงานได้ลื่นไหลแบบ Lua/Luau ฟังก์ชันใน CycleScript รองรับการคืนค่าหลายตัว:

```js
function getBounds() {
    return 0, 100
}

let min, max = getBounds()
let ok, a, b = pcall(getBounds) // ok = true, a = 0, b = 100
```

---

## 5. การทำงานภายใน CycleScript VM

1. **Protected Call Frame:** เมื่อเรียก `pcall` / `xpcall` ตัว VM จะปักหมุดความลึกของ Call Stack และ Value Stack ปัจจุบันไว้
2. **Error Unwinding:**
   - เมื่อเกิด `error(msg)` หรือ Runtime Error (เช่น หารด้วยศูนย์, เรียกค่า `nil`):
   - ถ้าอยู่ใน `xpcall` → เรียก `errHandler(err)` บน Stack ปัจจุบันก่อน เพื่อให้เก็บ Stack Trace ได้ครบ
   - ปิด Upvalues ที่เปิดค้างอยู่ใน Frame ที่ถูกยกเลิก และคืนระดับ Call Stack / Value Stack กลับไปยังจุดที่ `pcall` / `xpcall` ปักหมุดไว้
   - Push `false` และ `err` กลับลง Stack แล้วรันต่อตามปกติ
3. **GC Safety:** Object ที่ถูกสร้างค้างไว้ใน Frame ที่ถูก unwind จะหลุดจาก VM Stack Roots ทันที ทำให้ **Incremental Tri-color GC** เก็บกวาดคืนได้อัตโนมัติโดยไม่มี Memory Leak
