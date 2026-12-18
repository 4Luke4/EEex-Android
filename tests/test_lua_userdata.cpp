// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host unit tests for the typed userdata layer (src/lua_userdata.*, src/engine_layout.h).
//
// HOW THE ENGINE IS FAKED
//   The layer only reads and writes memory at `address + offset`. Here that memory is an ordinary
//   C++ struct whose members are placed at exactly the offsets of engine_layout.h (static_asserts
//   below pin the layout). The host is a 64-bit little-endian machine like the device, so a
//   `CPtrList` laid out this way is byte-for-byte what the engine's code would produce. What the
//   tests CANNOT show is that the offsets themselves are right for the game: that is static
//   analysis (ADR-0013) plus the device run recorded in ADR-0014.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include "check.h"
#include "engine_layout.h"
#include "lua_natives.h"
#include "lua_userdata.h"
#include "real_api.h"

using eeex::lua::Api;

namespace {

// ---- A fake engine: the arm64 layouts of ADR-0013 fact 3 --------------------------------------
struct FakeNode {
    FakeNode* next;
    FakeNode* prev;
    void* data;
};
struct FakeList {
    void* vtable;
    FakeNode* head;
    FakeNode* tail;
    std::int32_t count;
    std::int32_t pad0;
    FakeNode* free_nodes;
    void* blocks;
    std::int32_t block_size;
    std::int32_t pad1;
};
static_assert(sizeof(FakeNode) == 0x18, "node size");
static_assert(offsetof(FakeNode, next) == 0x00 && offsetof(FakeNode, prev) == 0x08 &&
                  offsetof(FakeNode, data) == 0x10,
              "node offsets");
static_assert(offsetof(FakeList, head) == 0x08 && offsetof(FakeList, tail) == 0x10 &&
                  offsetof(FakeList, count) == 0x18 && offsetof(FakeList, free_nodes) == 0x20 &&
                  offsetof(FakeList, blocks) == 0x28 && offsetof(FakeList, block_size) == 0x30,
              "list offsets");

Api real_api() {
    return eeex_test::real_lua_api();
}

lua_State* new_state() {
    lua_State* L = luaL_newstate();
    luaL_requiref(L, "_G", luaopen_base, 1);
    luaL_requiref(L, "string", luaopen_string, 1);
    luaL_requiref(L, "table", luaopen_table, 1);
    lua_settop(L, 0);
    return L;
}

/// Run Lua source; the single result as text, or "ERR: message".
std::string run(lua_State* L, const std::string& source) {
    const int top = lua_gettop(L);
    if (luaL_loadstring(L, source.c_str()) != 0 || lua_pcall(L, 0, 1, 0) != 0) {
        std::string message = std::string("ERR: ") + lua_tostring(L, -1);
        lua_settop(L, top);
        return message;
    }
    const char* text = lua_tostring(L, -1);
    std::string out = text != nullptr ? text : "<non-string>";
    lua_settop(L, top);
    return out;
}

/// The Lua number a mod would get for `p` (an address below 2^47 has no tag: the plain number).
std::string number_of(const void* p) {
    char text[32];
    std::snprintf(text, sizeof text, "%.0f",
                  static_cast<double>(reinterpret_cast<std::uintptr_t>(p)));
    return text;
}

struct Fixture {
    lua_State* L = new_state();
    Api api = real_api();
    Fixture() {
        CHECK(eeex::lua::register_natives(api, L).ok);
        const auto types = eeex::userdata::register_types(api, L, eeex::layout::kArm64);
        CHECK(types.ok);
        CHECK(types.count == eeex::layout::kArm64.count);
        CHECK(types.stack_restored);
    }
    ~Fixture() { lua_close(L); }
};

void test_registration_and_constants() {
    Fixture f;
    CHECK(run(f.L, "return type(_G['CPtrList'])") == "table");
    CHECK(run(f.L, "return type(_G['CPtrList::CNode'])") == "table");
    CHECK(run(f.L, "return _G['CPtrList::CNode'].sizeof") == "24");
    // sizeof(CPtrList) is not established: absent, never guessed.
    CHECK(run(f.L, "return tostring(CPtrList.sizeof)") == "nil");
    CHECK(run(f.L, "return CPtrList['.offsetof'].m_nCount") == "24");
    CHECK(run(f.L, "return CPtrList['.offsetof'].m_nBlockSize") == "48");
    CHECK(run(f.L, "return _G['CPtrList::CNode']['.offsetof'].data") == "16");
    CHECK(run(f.L, "return CPtrList.usertype_m_pNodeHead") == "CPtrList::CNode");
    CHECK(run(f.L, "return CPtrList.usertype_m_nCount") == "Primitive<int>");
    CHECK(run(f.L, "return _G['CPtrList::CNode'].usertype_data") == "UnmappedUserType");
    CHECK(run(f.L, "return _G['Pointer<CPtrList::CNode>'].usertype_reference") ==
          "CPtrList::CNode");
}

void test_reads_and_walk() {
    Fixture f;
    FakeNode n3{nullptr, nullptr, reinterpret_cast<void*>(0x3000)};
    FakeNode n2{&n3, nullptr, reinterpret_cast<void*>(0x2000)};
    FakeNode n1{&n2, nullptr, nullptr};  // null data reads as nil
    n2.prev = &n1;
    n3.prev = &n2;
    FakeList list{};
    list.head = &n1;
    list.tail = &n3;
    list.count = 3;
    list.block_size = 10;
    const std::string p = number_of(&list);
    const int top = lua_gettop(f.L);

    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p + ", 'CPtrList') return type(l)") == "userdata");
    CHECK(run(f.L, "return EEex_PtrToUD(" + p + ", 'CPtrList').m_nCount") == "3");
    CHECK(run(f.L, "return EEex_PtrToUD(" + p + ", 'CPtrList').m_nBlockSize") == "10");
    // Walk the chain through the typed pointers, as EEex_Utility_IterateCPtrList does.
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') local n, out = l.m_pNodeHead, '' "
                       "while n do out = out .. tostring(EEex_UDToPtr(n.data) or 'nil') .. ',' n = "
                       "n.pNext end "
                       "return out") ==
          "nil," + std::to_string(0x2000) + "," + std::to_string(0x3000) + ",");
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') return tostring(l.m_pNodeFree)") == "nil");
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') return tostring(l.m_pNodeHead.pPrev)") == "nil");
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') return tostring(l.m_pNodeTail.pPrev.pPrev.pPrev == nil)") ==
          "true");
    CHECK(lua_gettop(f.L) == top);  // nothing left behind
}

void test_writes_and_references() {
    Fixture f;
    FakeNode a{};
    FakeNode b{};
    FakeList list{};
    const std::string p = number_of(&list);
    const std::string pa = number_of(&a);
    const std::string pb = number_of(&b);

    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') l.m_nCount = 7 return l.m_nCount") == "7");
    CHECK(list.count == 7);
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') l.m_nCount = -5 return l.m_nCount") == "-5");
    CHECK(list.count == -5);
    // A pointer field takes a userdata, or nil for null.
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') "
                       "l.m_pNodeHead = EEex_PtrToUD(" +
                       pa +
                       ", 'CPtrList::CNode') "
                       "l.m_pNodeTail = EEex_PtrToUD(" +
                       pb + ", 'CPtrList::CNode') return 'ok'") == "ok");
    CHECK(list.head == &a && list.tail == &b);
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') l.m_pNodeHead = nil return tostring(l.m_pNodeHead)") ==
          "nil");
    CHECK(list.head == nullptr);
    // reference_<field> is a userdata AT the field.
    CHECK(
        run(f.L, "local l = EEex_PtrToUD(" + p +
                     ", 'CPtrList') return EEex_UDToPtr(l.reference_m_nCount) - EEex_UDToPtr(l)") ==
        "24");
    CHECK(run(f.L,
              "local l = EEex_PtrToUD(" + p +
                  ", 'CPtrList') local r = l.reference_m_nCount r.value = 11 return l.m_nCount") ==
          "11");
    CHECK(list.count == 11);
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') local r = l.reference_m_pNodeTail r.reference = nil return "
                       "tostring(l.m_pNodeTail)") == "nil");
    CHECK(list.tail == nullptr);
    CHECK(run(f.L,
              "local n = EEex_PtrToUD(" + pa +
                  ", 'CPtrList::CNode') return EEex_UDToPtr(n.reference_data) - EEex_UDToPtr(n)") ==
          "16");
}

void test_errors_and_unknown_names() {
    Fixture f;
    FakeList list{};
    const std::string p = number_of(&list);
    const int top = lua_gettop(f.L);

    // Reading an unknown name is nil (upstream), never an error.
    CHECK(run(f.L, "return tostring(EEex_PtrToUD(" + p + ", 'CPtrList').no_such_field)") == "nil");
    CHECK(run(f.L, "return tostring(EEex_PtrToUD(" + p + ", 'CPtrList')[1])") == "nil");
    // Unknown names, constants and reference_* are stored per object, not in engine memory.
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p + ", 'CPtrList') l.mine = 42 return l.mine") ==
          "42");
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') l.reference_m_nCount = 1 return l.m_nCount") == "0");
    // A numeric key is read as nil, and writing one raises upstream's message.
    CHECK(run(f.L, "return tostring(EEex_PtrToUD(" + p + ", 'CPtrList')[2])") == "nil");
    CHECK(run(f.L, "EEex_PtrToUD(" + p + ", 'CPtrList')[2] = 'x'")
              .find("Attempt to set indexed value on an invalid operand") != std::string::npos);
    CHECK(run(f.L, "EEex_PtrToUD(" + p + ", 'CPtrList')['2'] = 'x'")
              .find("Attempt to set indexed value") != std::string::npos);
    CHECK(list.count == 0);
    // Integer fields follow upstream's setter: booleans are 1/0, numbers must fit 32 bits, the
    // messages are upstream's.
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') l.m_nCount = true return l.m_nCount") == "1");
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') l.m_nCount = false return l.m_nCount") == "0");
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') l.m_nCount = 2.9 return l.m_nCount") == "2");
    CHECK(run(f.L, "EEex_PtrToUD(" + p + ", 'CPtrList').m_nCount = 'x'")
              .find("invalid type 'string' in integer variable setter 'm_nCount'; 'number' or "
                    "'boolean' expected.") != std::string::npos);
    CHECK(run(f.L, "EEex_PtrToUD(" + p + ", 'CPtrList').m_nCount = nil")
              .find("invalid type 'nil' in integer variable setter") != std::string::npos);
    CHECK(run(f.L, "EEex_PtrToUD(" + p + ", 'CPtrList').m_nCount = 2^31")
              .find("invalid integer '2147483648' in integer variable setter 'm_nCount'; "
                    "'[-2147483648-2147483647]' expected.") != std::string::npos);
    CHECK(run(f.L, "EEex_PtrToUD(" + p + ", 'CPtrList').m_nCount = -2^31 - 1")
              .find("invalid integer '-2147483649'") != std::string::npos);
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') l.m_nCount = -2^31 return l.m_nCount") == "-2147483648");
    // A pointer field takes the box of any EEex userdata; every non-userdata value stores null (as
    // upstream's tolua_tousertype_dynamic does).
    FakeNode node{};
    list.head = &node;
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') l.m_pNodeHead = 5 return tostring(l.m_pNodeHead)") == "nil");
    CHECK(list.head == nullptr);
    list.head = &node;
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') l.m_pNodeHead = 'text' return tostring(l.m_pNodeHead)") ==
          "nil");
    CHECK(list.head == nullptr);
    // Each read creates a new userdata and no __eq exists (upstream's equality hook falls back to
    // raw equality), so equal pointers do not compare equal: scripts compare EEex_UDToPtr values.
    list.head = &node;
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') return tostring(l.m_pNodeHead == l.m_pNodeHead)") == "false");
    CHECK(run(f.L, "local l = EEex_PtrToUD(" + p +
                       ", 'CPtrList') return tostring(EEex_UDToPtr(l.m_pNodeHead) == "
                       "EEex_UDToPtr(l.m_pNodeHead))") == "true");
    // PtrToUD / UDToPtr edge cases.
    CHECK(run(f.L, "return tostring(EEex_PtrToUD(0, 'CPtrList'))") == "nil");
    CHECK(run(f.L, "return EEex_PtrToUD(" + p + ", 'NoSuchType')").find("not available") !=
          std::string::npos);
    CHECK(run(f.L, "return EEex_PtrToUD(" + p + ")").find("must be a string") != std::string::npos);
    CHECK(run(f.L, "return EEex_PtrToUD(1.5, 'CPtrList')").find("not a pointer") !=
          std::string::npos);
    CHECK(run(f.L, "return tostring(EEex_UDToPtr(nil))") == "nil");
    CHECK(run(f.L, "return tostring(EEex_UDToPtr(5))") == "nil");
    CHECK(run(f.L, "return tostring(EEex_UDToPtr(EEex_PtrToUD(" + p + ", 'CPtrList')) == " + p +
                       ")") == "true");
    // A userdata EEex did not create is refused instead of read as if it held a pointer.
    lua_newuserdata(f.L, 16);
    lua_setglobal(f.L, "foreign");
    CHECK(run(f.L, "return EEex_UDToPtr(foreign)").find("not created by EEex") !=
          std::string::npos);
    CHECK(run(f.L, "EEex_PtrToUD(" + p + ", 'CPtrList').m_pNodeHead = foreign")
              .find("not created by EEex") != std::string::npos);
    CHECK(lua_gettop(f.L) == top);
}

void test_types_unavailable() {
    // On a build whose layouts are not established (32-bit ABIs) no type is registered: the
    // natives exist but refuse, loudly, instead of returning an untyped value.
    lua_State* L = new_state();
    const Api api = real_api();
    CHECK(eeex::lua::register_natives(api, L).ok);
    const auto none = eeex::userdata::register_types(api, L, eeex::userdata::TypeSet{nullptr, 0});
    CHECK(none.ok && none.count == 0);
    FakeList list{};
    CHECK(
        run(L, "return EEex_PtrToUD(" + number_of(&list) + ", 'CPtrList')").find("not available") !=
        std::string::npos);
    CHECK(run(L, "return tostring(CPtrList)") == "nil");
    lua_close(L);
}

void test_register_failure_is_reported() {
    Api partial = real_api();
    partial.rawsetp = nullptr;  // an incomplete table is refused before anything runs
    lua_State* L = new_state();
    CHECK(eeex::lua::register_natives(real_api(), L).ok);
    const auto result = eeex::userdata::register_types(partial, L, eeex::layout::kArm64);
    CHECK(!result.ok && result.status == -1);
    CHECK(lua_gettop(L) == 0);
    lua_close(L);
}

}  // namespace

// ---- EEex_NewUD / EEex_CastUD / EEex_FreeUD / EEex_LightUDToPtr (ADR-0016)
// -----------------------

/// A userdata of 8 zero bytes with the metatable of `type_expr` (a Lua expression), as the global
/// `name`: a box that EEex "created" but that holds NULL.
void make_null_box(lua_State* L, const char* name, const char* type_expr) {
    CHECK(run(L, std::string("__mt = getmetatable(") + type_expr + ") return type(__mt)") ==
          "table");
    void* box = lua_newuserdata(L, sizeof(void*));
    *static_cast<void**>(box) = nullptr;
    lua_getglobal(L, "__mt");
    lua_setmetatable(L, -2);
    lua_setglobal(L, name);
}

void test_new_cast_free() {
    Fixture f;
    // NewUD: a userdata of the type, backed by sizeof bytes; UDToPtr knows its address.
    CHECK(run(f.L, "local n = EEex_NewUD('CPtrList::CNode') return type(n)") == "userdata");
    CHECK(run(f.L, "local n = EEex_NewUD('CPtrList::CNode') return type(EEex_UDToPtr(n))") ==
          "number");
    CHECK(run(f.L, "return select('#', EEex_NewUD('Primitive<int>'))") == "1");
    // The block is usable: write through the memory natives, read through another type (CastUD).
    CHECK(run(f.L,
              "local n = EEex_NewUD('Primitive<int>') EEex_Write32(EEex_UDToPtr(n), 77) "
              "local c = EEex_CastUD(n, 'Primitive<int>') local v = c.value EEex_FreeUD(n) return "
              "v") == "77");
    CHECK(run(f.L,
              "local n = EEex_NewUD('CPtrList::CNode') EEex_Write32(EEex_UDToPtr(n) + 0x10, 5) "
              "local c = EEex_CastUD(n, 'Primitive<int>') local same = EEex_UDToPtr(c) == "
              "EEex_UDToPtr(n) EEex_FreeUD(n) return tostring(same)") == "true");
    // A cast box is a new userdata (upstream pushes a new box every time) of the new type.
    CHECK(run(f.L,
              "local n = EEex_NewUD('Primitive<int>') local c = EEex_CastUD(n, 'Primitive<int>') "
              "local r = tostring(rawequal(n, c)) EEex_FreeUD(n) return r") == "false");
    // FreeUD returns nothing, and tolerates everything that is not a userdata (free(NULL)).
    CHECK(run(f.L, "return select('#', EEex_FreeUD(EEex_NewUD('Primitive<int>')))") == "0");
    CHECK(run(f.L, "return select('#', EEex_FreeUD())") == "0");
    CHECK(
        run(f.L, "EEex_FreeUD(nil) EEex_FreeUD(5) EEex_FreeUD('x') EEex_FreeUD({}) return 'ok'") ==
        "ok");
    // CastUD of a non-userdata (or no argument) is nil and never looks at the type name.
    CHECK(run(f.L, "return tostring(EEex_CastUD(nil, 'NoSuchType'))") == "nil");
    CHECK(run(f.L, "return tostring(EEex_CastUD(5))") == "nil");
    CHECK(run(f.L, "return select('#', EEex_CastUD())") == "1");
    // A null box casts to nil; a bad or unregistered type name is an error.
    make_null_box(f.L, "NULLBOX", "EEex_NewUD('Primitive<int>')");
    CHECK(run(f.L, "return tostring(EEex_CastUD(NULLBOX, 'Primitive<int>'))") == "nil");
    // ... whatever the second argument is (upstream pushes a null pointer as nil before it reads
    // the type name).
    CHECK(run(f.L, "return tostring(EEex_CastUD(NULLBOX, 7))") == "nil");
    CHECK(run(f.L, "return tostring(EEex_CastUD(NULLBOX))") == "nil");
    CHECK(run(f.L, "EEex_FreeUD(NULLBOX) return 'ok'") == "ok");  // free(NULL)
    CHECK(run(f.L, "return EEex_CastUD(EEex_NewUD('Primitive<int>'), 'NoSuchType')")
              .find("userdata type 'NoSuchType' is not available") != std::string::npos);
    CHECK(run(f.L, "return EEex_CastUD(EEex_NewUD('Primitive<int>'), 7)")
              .find("arg #2 (type name) must be a string") != std::string::npos);
}

void test_new_ud_errors() {
    Fixture f;
    CHECK(run(f.L, "return EEex_NewUD('NoSuchType')")
              .find("userdata type 'NoSuchType' is not available") != std::string::npos);
    // CPtrList has no established size: refuse, never malloc(0) (ADR-0016 decision 1).
    CHECK(run(f.L, "return EEex_NewUD('CPtrList')")
              .find("size of userdata type 'CPtrList' is not established") != std::string::npos);
    CHECK(run(f.L, "return EEex_NewUD()").find("arg #1 (type name) must be a string") !=
          std::string::npos);
    CHECK(run(f.L, "return EEex_NewUD(5)").find("arg #1 (type name) must be a string") !=
          std::string::npos);
}

void test_foreign_and_light_userdata() {
    Fixture f;
    static int target = 0;
    lua_pushlightuserdata(f.L, &target);
    lua_setglobal(f.L, "LIGHT");
    lua_pushlightuserdata(f.L, nullptr);
    lua_setglobal(f.L, "LIGHTNULL");
    lua_newuserdata(f.L, sizeof(void*));  // a full userdata with no metatable at all
    lua_setglobal(f.L, "PLAIN");
    lua_newuserdata(f.L, sizeof(void*));  // ... and one with a metatable that is not ours
    lua_newtable(f.L);
    lua_setmetatable(f.L, -2);
    lua_setglobal(f.L, "OTHER");
    // A userdata made the way the ENGINE's tolua makes its objects (ADR-0016 fact 7, seen on a
    // device: the global `e`): an 8-byte box holding the object pointer, whose metatable is
    // recorded in the registry as registry[metatable] = "<class name>". Such a box is accepted.
    static int engine_object = 0;
    {
        void* box = lua_newuserdata(f.L, sizeof(void*));
        *static_cast<void**>(box) = &engine_object;
        lua_newtable(f.L);
        lua_pushvalue(f.L, -1);
        lua_pushstring(f.L, "CBaldurChitin");
        lua_rawset(f.L, LUA_REGISTRYINDEX);  // registry[metatable] = "CBaldurChitin"
        lua_setmetatable(f.L, -2);
        lua_setglobal(f.L, "TOLUA");
    }
    CHECK(run(f.L, "return tostring(EEex_UDToPtr(TOLUA) == " + number_of(&engine_object) + ")") ==
          "true");
    CHECK(run(f.L,
              "local c = EEex_CastUD(TOLUA, 'Primitive<int>') return tostring(EEex_UDToPtr(c) == " +
                  number_of(&engine_object) + ")") == "true");
    const char* refused = "was not created by EEex";
    for (const char* who : {"LIGHT", "PLAIN", "OTHER"}) {
        for (const char* call : {"EEex_CastUD(%s, 'Primitive<int>')", "EEex_FreeUD(%s)"}) {
            char source[128];
            std::snprintf(source, sizeof source, call, who);
            CHECK(run(f.L, std::string("return ") + source).find(refused) != std::string::npos);
        }
    }
    // LightUDToPtr: a light userdata gives its address; NULL and non-userdata give nil.
    // Compared inside Lua: tostring() prints only 14 significant digits, which would hide the
    // low digits of a high (ASLR) address and make this check depend on where the process landed.
    CHECK(run(f.L, "return tostring(EEex_LightUDToPtr(LIGHT) == " + number_of(&target) + ")") ==
          "true");
    CHECK(run(f.L,
              "return tostring(EEex_LightUDToPtr(LIGHT) == EEex_UDToPtr(EEex_PtrToUD("
              "EEex_LightUDToPtr(LIGHT), 'Primitive<int>')))") == "true");
    CHECK(run(f.L, "return tostring(EEex_LightUDToPtr(LIGHTNULL))") == "nil");
    CHECK(run(f.L, "return tostring(EEex_LightUDToPtr(nil))") == "nil");
    CHECK(run(f.L, "return tostring(EEex_LightUDToPtr(12))") == "nil");
    CHECK(run(f.L, "return select('#', EEex_LightUDToPtr())") == "1");
    // A full userdata is refused (upstream would return the address of Lua's own block).
    CHECK(run(f.L, "return EEex_LightUDToPtr(PLAIN)").find("must be a light userdata") !=
          std::string::npos);
    CHECK(run(f.L, "return EEex_LightUDToPtr(EEex_NewUD('Primitive<int>'))")
              .find("must be a light userdata") != std::string::npos);
    // An address whose tag was never learned is an error, not a corrupt number (ADR-0012).
    lua_pushlightuserdata(f.L,
                          reinterpret_cast<void*>(std::uintptr_t{0x5aULL << 56} | 0x7000'0000));
    lua_setglobal(f.L, "TAGGED");
    CHECK(run(f.L, "return EEex_LightUDToPtr(TAGGED)").find("unknown tag") != std::string::npos);
}

int main() {
    test_registration_and_constants();
    test_reads_and_walk();
    test_writes_and_references();
    test_errors_and_unknown_names();
    test_types_unavailable();
    test_register_failure_is_reported();
    test_new_cast_free();
    test_new_ud_errors();
    test_foreign_and_light_userdata();
    return TEST_MAIN_RETURN();
}
