-- CycleScript Milestone 2 Demo

public type Vec2 {
    int x
    int y
}

const Vec2 = {}
Vec2.__index = Vec2

function Vec2.new(int x, int y) Vec2 {
    return setmetatable({ x: x, y: y }, Vec2)
}

function Vec2:scale(int k) {
    self.x *= k
    self.y *= k
}

let Vec2 pos = Vec2.new(3, 4)
pos:scale(10)
print("Vec2:", pos.x, pos.y)

-- Bitwise + Base Literals + Floor Division + Power
let int mask = 0b0011 | (1 << 3)
print("mask:", mask, "10 // 3 =", 10 // 3, "2 ** 8 =", 2 ** 8)

-- 0-based ipairs with continue & break
let items = ["sword", "shield", "potion", "key"]
for i, name in ipairs(items) {
    if (i == 1) { continue }
    print("slot", i, "->", name)
}
