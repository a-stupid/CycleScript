-- ตัวอย่าง Module: entities/player.cy
-- MAX_HP และ Player เป็น private (ข้างนอกมองไม่เห็น)
-- แต่ instance ที่คืนจาก spawn() ผูก metatable Player ติดไปด้วยจึงเรียก method ได้ตามปกติ

const int MAX_HP = 100
let int spawnCount = 0

const Player = {}
Player.__index = Player

function Player:heal(int amount) {
    self.hp += amount
    if (self.hp > MAX_HP) {
        self.hp = MAX_HP
    }
}

function Player:takeDamage(int amount) {
    self.hp -= amount
}

public function spawn(float x, float y) {
    spawnCount += 1
    return setmetatable({ x: x, y: y, hp: MAX_HP, id: spawnCount }, Player)
}

public function getSpawnCount() int {
    return spawnCount
}
