#include "cyclescript.h"
#include "cy_string.h"
#include "gc.h"
#include "table.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static CyValue get_global(CyVM* vm, const char* name) {
    return cy_table_get_str(vm->globals, cy_string_from_cstr(vm, name));
}

static void run_ok(CyVM* vm, const char* src) {
    enum CyStatus st = cy_vm_eval(vm, src, "test_m3.cy");
    if (st != CY_OK) {
        fprintf(stderr, "VM failed: %s\n", cy_vm_last_error(vm));
    }
    assert(st == CY_OK);
}

static void test_full_metamethods(void) {
    CyVM* vm = cy_vm_new();
    run_ok(vm,
        "const Vec2 = {}\n"
        "Vec2.__index = Vec2\n"
        "function Vec2.new(int x, int y) {\n"
        "    return setmetatable({ x: x, y: y }, Vec2)\n"
        "}\n"
        "function Vec2:__add(other) {\n"
        "    return Vec2.new(self.x + other.x, self.y + other.y)\n"
        "}\n"
        "function Vec2:__len() int {\n"
        "    return 2\n"
        "}\n"
        "function Vec2:__eq(other) bool {\n"
        "    return self.x == other.x && self.y == other.y\n"
        "}\n"
        "function Vec2:__lt(other) bool {\n"
        "    return (self.x + self.y) < (other.x + other.y)\n"
        "}\n"
        "function Vec2:__tostring() string {\n"
        "    return \"(\" + self.x + \",\" + self.y + \")\"\n"
        "}\n"
        "function Vec2:__call(int k) {\n"
        "    return Vec2.new(self.x * k, self.y * k)\n"
        "}\n"
        "function Vec2:__band(other) {\n"
        "    return Vec2.new(self.x & other.x, self.y & other.y)\n"
        "}\n"
        "\n"
        "let a = Vec2.new(3, 5)\n"
        "let b = Vec2.new(1, 2)\n"
        "let c = a + b\n"
        "let d = c(2)           -- __call\n"
        "let e = Vec2.new(0b110, 0b101) & Vec2.new(0b101, 0b011) -- __band\n"
        "\n"
        "-- __index and __newindex as functions\n"
        "let backing = {}\n"
        "let proxy = setmetatable({}, {\n"
        "    __index: function(t, k) { return backing[k] },\n"
        "    __newindex: function(t, k, v) { backing[k] = v * 10 }\n"
        "})\n"
        "proxy.score = 7\n"
        "\n"
        "public const int CX = c.x\n"
        "public const int CY = c.y\n"
        "public const int DX = d.x\n"
        "public const int VLEN = #a\n"
        "public const bool VEQ = (c == Vec2.new(4, 7))\n"
        "public const bool VLT = (b < a)\n"
        "public const string VSTR = tostring(c)\n"
        "public const int EX = e.x\n"
        "public const int EY = e.y\n"
        "public const int PROXY_SCORE = proxy.score\n"
    );

    assert(cy_val_equal(get_global(vm, "CX"),          cy_int(4)));
    assert(cy_val_equal(get_global(vm, "CY"),          cy_int(7)));
    assert(cy_val_equal(get_global(vm, "DX"),          cy_int(8)));
    assert(cy_val_equal(get_global(vm, "VLEN"),        cy_int(2)));
    assert(cy_val_equal(get_global(vm, "VEQ"),         cy_bool(true)));
    assert(cy_val_equal(get_global(vm, "VLT"),         cy_bool(true)));
    assert(cy_val_equal(get_global(vm, "VSTR"),        cy_obj_val((CyObj*)cy_string_from_cstr(vm, "(4,7)"))));
    assert(cy_val_equal(get_global(vm, "EX"),          cy_int(0b100)));
    assert(cy_val_equal(get_global(vm, "EY"),          cy_int(0b001)));
    assert(cy_val_equal(get_global(vm, "PROXY_SCORE"), cy_int(70)));

    cy_vm_free(vm);
    printf("[PASS] test_full_metamethods\n");
}

static void test_pcall_xpcall_error_assert(void) {
    CyVM* vm = cy_vm_new();
    run_ok(vm,
        "function safeDiv(int a, int b) int {\n"
        "    assert(b != 0, \"div by zero\")\n"
        "    return a // b\n"
        "}\n"
        "let ok1, res1 = pcall(safeDiv, 20, 4)\n"
        "let ok2, err2 = pcall(safeDiv, 20, 0)\n"
        "\n"
        "-- Table error payload\n"
        "let ok3, err3 = pcall(function() {\n"
        "    error({ code: 404, msg: \"missing\" })\n"
        "})\n"
        "\n"
        "-- xpcall captures full stack traceback before unwinding!\n"
        "function deepCrash() {\n"
        "    error(\"boom\")\n"
        "}\n"
        "function outerCall() {\n"
        "    deepCrash()\n"
        "}\n"
        "let ok4, tb = xpcall(outerCall, function(e) {\n"
        "    return traceback(e)\n"
        "})\n"
        "\n"
        "public const bool OK1 = ok1\n"
        "public const int RES1 = res1\n"
        "public const bool OK2 = ok2\n"
        "public const string ERR2 = err2\n"
        "public const bool OK3 = ok3\n"
        "public const int ERR3_CODE = err3.code\n"
        "public const bool OK4 = ok4\n"
        "public const string TB = tb\n"
    );

    assert(cy_val_equal(get_global(vm, "OK1"),       cy_bool(true)));
    assert(cy_val_equal(get_global(vm, "RES1"),      cy_int(5)));
    assert(cy_val_equal(get_global(vm, "OK2"),       cy_bool(false)));
    assert(cy_val_equal(get_global(vm, "ERR2"),      cy_obj_val((CyObj*)cy_string_from_cstr(vm, "div by zero"))));
    assert(cy_val_equal(get_global(vm, "OK3"),       cy_bool(false)));
    assert(cy_val_equal(get_global(vm, "ERR3_CODE"), cy_int(404)));
    assert(cy_val_equal(get_global(vm, "OK4"),       cy_bool(false)));

    CyValue tb = get_global(vm, "TB");
    assert(tb.type == CY_VAL_OBJ && tb.as.obj->type == CY_OBJ_STRING);
    const char* tb_str = ((const CyString*)tb.as.obj)->chars;
    assert(strstr(tb_str, "boom") != nullptr);
    assert(strstr(tb_str, "deepCrash") != nullptr);
    assert(strstr(tb_str, "outerCall") != nullptr);

    cy_vm_free(vm);
    printf("[PASS] test_pcall_xpcall_error_assert\n");
}

static void test_modules_import_reload_and_stdlib(void) {
    CyVM* vm = cy_vm_new();
    cy_vm_set_module_dir(vm, "/home/antigravity/a-stupid/CycleScript/examples");

    run_ok(vm,
        "-- Dynamic import expression\n"
        "let string target = \"player\"\n"
        "const playerMod = import(\"entities/\" + target)\n"
        "\n"
        "-- Private symbols are NOT exported, but metatable methods work!\n"
        "public const bool MAX_HP_PRIVATE = (playerMod.MAX_HP == nil)\n"
        "public const bool PLAYER_PRIVATE = (playerMod.Player == nil)\n"
        "\n"
        "let p = playerMod.spawn(10.0, 20.0)\n"
        "p:takeDamage(40)\n"
        "p:heal(15)\n"
        "public const int HP = p.hp\n"
        "\n"
        "-- Cached import returns same module state\n"
        "const sameMod = import(\"entities/player\")\n"
        "public const int COUNT_CACHED = sameMod.getSpawnCount()\n"
        "\n"
        "-- reload() re-executes module with fresh state\n"
        "const freshMod = reload(\"entities/player\")\n"
        "public const int COUNT_RELOADED = freshMod.getSpawnCount()\n"
        "\n"
        "-- math & tonumber\n"
        "public const float SQ = math.sqrt(81)\n"
        "public const int NUM_HEX = tonumber(\"0x20\")\n"
        "public const int ABS_V = math.abs(-42)\n"
    );

    assert(cy_val_equal(get_global(vm, "MAX_HP_PRIVATE"), cy_bool(true)));
    assert(cy_val_equal(get_global(vm, "PLAYER_PRIVATE"), cy_bool(true)));
    assert(cy_val_equal(get_global(vm, "HP"),             cy_int(75)));
    assert(cy_val_equal(get_global(vm, "COUNT_CACHED"),   cy_int(1)));
    assert(cy_val_equal(get_global(vm, "COUNT_RELOADED"), cy_int(0)));
    assert(cy_val_equal(get_global(vm, "SQ"),             cy_float(9.0)));
    assert(cy_val_equal(get_global(vm, "NUM_HEX"),        cy_int(32)));
    assert(cy_val_equal(get_global(vm, "ABS_V"),          cy_int(42)));

    cy_vm_free(vm);
    printf("[PASS] test_modules_import_reload_and_stdlib\n");
}

int main(void) {
    test_full_metamethods();
    test_pcall_xpcall_error_assert();
    test_modules_import_reload_and_stdlib();
    return 0;
}
