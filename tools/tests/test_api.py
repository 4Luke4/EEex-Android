"""Tests for the API registry validator and the committed registry itself."""

import copy
import json
import re
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import check_api
import extract_api


def entry(name="EEex_Area_GetVisible", **overrides):
    base = {"name": name, "params": [], "file": "EEex_Area.lua", "documented": True, "visibility": "public",
            "source": "lua", "alias_of": None, "status": "unimplemented"}  # fmt: skip
    return {**base, **overrides}


def registry(*functions):
    return {
        "statuses": ["unimplemented", "implemented", "verified"],
        "sources": ["lua", "lua-nested", "alias", "called-only"],
        "functions": list(functions),
    }


class ValidatorTests(unittest.TestCase):
    def test_valid_registry(self):
        self.assertEqual(check_api.validate(registry(entry(), entry("EEex_Foo.bar", params=["a", "b"]))), [])

    def test_problems_are_reported(self):
        cases = {
            "duplicate": registry(entry(), entry()),
            "unknown status": registry(entry(status="done")),
            "bad name": registry(entry("not a name")),
            "bad visibility": registry(entry(visibility="secret")),
            "bad params": registry(entry(params=[""])),
            "empty": registry(),
            "unknown source": registry(entry(source="magic")),
            "called-only with params": registry(entry(source="called-only", params=[])),
            "alias without target": registry(entry(source="alias")),
            "target on non-alias": registry(entry(alias_of="EEex_X")),
        }
        for label, reg in cases.items():
            self.assertTrue(check_api.validate(reg), label)

    def test_called_only_and_alias_entries_are_valid(self):
        good = registry(
            entry("EEex_Malloc", params=None, source="called-only"),
            entry("EEex_Old", source="alias", alias_of="EEex_Area_GetVisible"),
        )
        self.assertEqual(check_api.validate(good), [])

    def test_missing_field(self):
        broken = entry()
        del broken["file"]
        self.assertTrue(check_api.validate(registry(broken)))


class ExtractorTests(unittest.TestCase):
    def test_private_detection(self):
        for name in ("EEex_Options_Private_Foo", "EEex_Options_PrivateAccessor.new", "EEex_X:_init", "EEex_X._y"):
            self.assertTrue(extract_api.is_private(name), name)
        for name in ("EEex_Area_GetVisible", "EEex_Options_Register", "EEex_Sprite.new"):
            self.assertFalse(extract_api.is_private(name), name)

    def test_alias_and_call_regexes(self):
        text = (
            "EEex_Old = EEex_New\nEEex_X = function(a)\nend\nobj.EEex_Member(1)\nEEex_Free(p)\nlocal x = EEex_Y -- c\n"
        )
        aliases = [(m["new"], m["old"]) for m in extract_api.ALIAS_RE.finditer(text)]
        self.assertEqual(aliases, [("EEex_Old", "EEex_New")])  # `local x = ...` and function assignments excluded
        self.assertEqual([m.group(1) for m in extract_api.CALL_RE.finditer(text)], ["EEex_Free"])

    def test_definition_regex_takes_only_global_definitions(self):
        text = (
            "function EEex_A_B(x, y)\nend\n"
            "EEex_C_D = function(z)\nend\n"
            "\tfunction EEex_Nested(q)\n"  # indented: a nested helper, not API
            "local function EEex_Local()\nend\n"
        )
        names = [m["n1"] or m["n2"] for m in extract_api.DEFINITION_RE.finditer(text)]
        self.assertEqual(names, ["EEex_A_B", "EEex_C_D"])


class CommittedRegistryTests(unittest.TestCase):
    def test_committed_registry_is_valid_and_nonempty(self):
        data = json.loads(check_api.REGISTRY.read_text())
        self.assertEqual(check_api.validate(data), [])
        self.assertGreater(len(data["functions"]), 100)
        self.assertRegex(data["upstream"]["commit"], r"^[0-9a-f]{40}$")
        # The function named in the project brief must be part of the compatibility surface.
        names = {f["name"] for f in data["functions"]}
        self.assertIn("EEex_Area_GetVisible", names)
        # Natively provided functions that upstream Lua only calls must be tracked too.
        self.assertIn("EEex_Malloc", names)
        for function in data["functions"]:
            if function["source"] == "alias":
                self.assertIn(function["alias_of"], names)

    def test_registry_is_sorted_and_stable(self):
        data = json.loads(check_api.REGISTRY.read_text())
        names = [f["name"] for f in data["functions"]]
        self.assertEqual(names, sorted(names))
        self.assertEqual(copy.deepcopy(data), data)


class NativeFunctionRegistryTests(unittest.TestCase):
    """The names registered by src/lua_natives.cpp and the registry must agree, both ways.

    A native function that the registry does not list as `implemented` (or the reverse) would make
    the coverage report lie, and a native must be a public registry function.
    """

    SOURCE = Path(__file__).resolve().parent.parent.parent / "src" / "lua_natives.cpp"

    def native_names(self):
        text = self.SOURCE.read_text(encoding="utf-8")
        table = text.split("constexpr Native kNatives[] = {", 1)[1].split("};", 1)[0]
        return set(re.findall(r'\{"([A-Za-z_][A-Za-z0-9_]*)",', table))

    def test_natives_and_registry_agree(self):
        registry_data = json.loads(check_api.REGISTRY.read_text(encoding="utf-8"))
        implemented = {f["name"] for f in registry_data["functions"] if f["status"] != "unimplemented"}
        natives = self.native_names()
        self.assertTrue(natives, "no natives found: the table syntax in lua_natives.cpp changed")
        # Natives are not the only way to implement a function (Lua sources will be), so only the
        # direction "every native is registered as implemented" is an invariant.
        self.assertEqual(natives - implemented, set())

    def test_natives_are_public_registry_functions(self):
        registry_data = json.loads(check_api.REGISTRY.read_text(encoding="utf-8"))
        by_name = {f["name"]: f for f in registry_data["functions"]}
        for name in self.native_names():
            self.assertIn(name, by_name)
            self.assertEqual(by_name[name]["visibility"], "public")


class LuaSourceRegistryTests(unittest.TestCase):
    """The globals defined by lua/*.lua and the registry must agree, in both directions.

    The parameter names are part of the contract (mods may be read against them), so a `function`
    definition's parameter list must equal the registry's. An alias assignment must name the
    registry's `alias_of` target.
    """

    LUA_DIR = Path(__file__).resolve().parent.parent.parent / "lua"
    FUNCTION = re.compile(r"^function ([A-Za-z_][A-Za-z0-9_]*)\(([^)]*)\)", re.M)
    # `NAME = true|false|nil` assigns a literal, it is not an alias of another function.
    ALIAS = re.compile(r"^([A-Za-z_][A-Za-z0-9_]*) = (?!(?:true|false|nil)\s*$)([A-Za-z_][A-Za-z0-9_]*)\s*$", re.M)

    def setUp(self):
        registry_data = json.loads(check_api.REGISTRY.read_text(encoding="utf-8"))
        self.by_name = {f["name"]: f for f in registry_data["functions"]}
        self.functions = {}  # name -> params, from `function NAME(params)` at column 0
        self.aliases = {}  # name -> target, from `NAME = TARGET` at column 0
        for path in sorted(self.LUA_DIR.glob("*.lua")):
            text = path.read_text(encoding="utf-8")
            for name, params in self.FUNCTION.findall(text):
                self.assertNotIn(name, self.functions, f"{name} defined twice")
                self.functions[name] = [p.strip() for p in params.split(",") if p.strip()]
            for name, target in self.ALIAS.findall(text):
                self.aliases[name] = target

    def test_found_something(self):
        self.assertTrue(self.functions and self.aliases, "no definitions found: the Lua style changed")

    def test_every_defined_name_is_an_implemented_registry_function(self):
        for name in [*self.functions, *self.aliases]:
            self.assertIn(name, self.by_name, f"{name} is defined but not in the registry")
            self.assertNotEqual(self.by_name[name]["status"], "unimplemented", f"{name} is defined but unimplemented")

    def test_parameter_names_match_the_registry(self):
        for name, params in self.functions.items():
            registered = self.by_name[name]["params"]
            if registered is None:
                # A "called-only" name: upstream defines it natively, so the registry has no
                # parameter list to compare with (docs/adr/0017: EEex_RunWithStack(size, func)).
                self.assertEqual(self.by_name[name]["source"], "called-only", f"{name}: registry has no parameters")
                continue
            self.assertEqual(params, registered, f"{name}: parameter list differs from the registry")

    def test_aliases_point_to_the_registry_target(self):
        for name, target in self.aliases.items():
            entry = self.by_name[name]
            self.assertEqual(entry["source"], "alias", f"{name} is not an alias in the registry")
            self.assertEqual(entry["alias_of"], target)
            self.assertIn(target, self.functions, f"{name}: target {target} is not defined in lua/")

    def test_every_implemented_name_has_an_implementation(self):
        natives = NativeFunctionRegistryTests().native_names()
        defined = {*self.functions, *self.aliases, *natives}
        for name, entry in self.by_name.items():
            if entry["status"] != "unimplemented":
                self.assertIn(name, defined, f"{name} is marked {entry['status']} but nothing defines it")


class LuaCatsStyleTests(unittest.TestCase):
    """Public API functions in lua/ are documented in LuaCATS (https://luals.github.io/wiki/annotations/).

    The required shape, as in the maintainer's example: a `---` description, then one
    `---@param <name> <type> [description]` per parameter (`...` for varargs) and a `---@return <type>
    [name]` unless the function returns nothing. An alias assignment needs a `---` description.
    The Lua Language Server (`lua-language-server --check lua/`) validates the annotations
    themselves; this test only guards that they are present, so a new function cannot skip them.
    """

    ROOT = Path(__file__).resolve().parent.parent.parent
    # These return nothing, so they carry no `---@return` line.
    NO_RETURN = {
        "EEex_RunWithStack",
        "EEex_Resource_Free2DA",
        "EEex_Resource_FreeIDS",
        "EEex_Resource_IterateIDSEntries",
        "EEex_Resource_IterateUnpackedIDSEntries",
        "EEex_Resource_Iterate2DAColumnIndex",
        "EEex_Resource_Iterate2DAColumnLabel",
        "EEex_Resource_Iterate2DARowIndex",
        "EEex_Resource_Iterate2DARowLabel",
        "EEex_Utility_ProcessIteratorValues",
        "EEex_Utility_RemoveValue",
        "EEex_Utility_FreeCPtrList",
        "EEex_Utility_IterateCPtrList",
        "EEex_Utility_IterateMapAsSorted",
        "EEex_Utility_Switch",
        "EEex_Sprite_IterateSelectedIDs",
        "EEex_Sprite_IterateSelected",
        "EEex_GameState_SetGlobalInt",
        "EEex_GameState_SetGlobalString",
        "EEex_GameState_SetInputMode",
        "EEex_GameState_TogglePause",
        "EEex_GameState_AddBeforeIncludesListener",
        "EEex_GameState_AddAfterIncludesListener",
        "EEex_GameState_AddInitializedListener",
        "EEex_GameState_AddDestroyedListener",
        "EEex_GameState_AddShutdownListener",
        "EEex_GameState_Hook_OnBeforeIncludes",
        "EEex_GameState_Hook_OnAfterIncludes",
        "EEex_GameState_LuaHook_OnInitialized",
        "EEex_GameState_Hook_OnDestroyed",
        "EEex_GameState_Hook_OnBeforeShutdown",
        "EEex_Variable_SetInt",
        "EEex_Variable_SetString",
        "EEex_Key_AddPressedListener",
        "EEex_Key_AddReleasedListener",
        "EEex_Key_EnterCaptureMode",
        "EEex_Key_ExitCaptureMode",
        "EEex_Key_Private_RemoveFromPressedStack",
    }

    def comment_block_above(self, lines, index):
        """The contiguous `---` lines directly above lines[index], top to bottom."""
        block = []
        i = index - 1
        while i >= 0 and lines[i].startswith("---"):
            block.append(lines[i])
            i -= 1
        return list(reversed(block))

    def test_public_functions_have_luacats(self):
        function = re.compile(r"^function ([A-Za-z_][A-Za-z0-9_]*)\(([^)]*)\)")
        checked = 0
        for path in sorted((self.ROOT / "lua").glob("*.lua")):
            lines = path.read_text(encoding="utf-8").split("\n")
            for index, line in enumerate(lines):
                match = function.match(line)
                if not match:
                    continue
                name, params = match.group(1), [p.strip() for p in match.group(2).split(",") if p.strip()]
                block = self.comment_block_above(lines, index)
                checked += 1
                self.assertTrue(block and not block[0].startswith("---@"), f"{name}: needs a `---` description first")
                self.assertTrue(block[0].startswith("--- "), f"{name}: description lines are written `--- Text`")
                documented = [m.group(1) for b in block if (m := re.match(r"---@param (\S+?)\??\s+\S", b))]
                self.assertEqual(documented, params, f"{name}: ---@param lines must match the parameters in order")
                if name not in self.NO_RETURN:
                    self.assertTrue(any(b.startswith("---@return ") for b in block), f"{name}: needs ---@return")
        self.assertGreater(checked, 10, "no public functions found: the Lua style changed")

    def test_aliases_have_a_description(self):
        alias = re.compile(r"^[A-Za-z_][A-Za-z0-9_]* = (?!(?:true|false|nil)\s*$)[A-Za-z_][A-Za-z0-9_]*\s*$")
        for path in sorted((self.ROOT / "lua").glob("*.lua")):
            lines = path.read_text(encoding="utf-8").split("\n")
            for index, line in enumerate(lines):
                if alias.match(line):
                    block = self.comment_block_above(lines, index)
                    self.assertTrue(block and not block[0].startswith("---@"), f"{line}: needs a `---` description")
                    self.assertTrue(block[0].startswith("--- "), f"{line}: description lines are written `--- Text`")

    def test_native_functions_are_declared_for_the_language_server(self):
        """lua/meta/EEex_Natives.lua declares every native (`---@meta`), with the registry's parameters."""
        meta = (self.ROOT / "lua" / "meta" / "EEex_Natives.lua").read_text(encoding="utf-8")
        self.assertTrue(meta.startswith("---@meta"))
        registry_data = json.loads(check_api.REGISTRY.read_text(encoding="utf-8"))
        by_name = {f["name"]: f for f in registry_data["functions"]}
        declaration = re.compile(r"^function ([A-Za-z_][A-Za-z0-9_]*)\(([^)]*)\) end$", re.M)
        declared = {}
        for match in declaration.finditer(meta):
            declared[match.group(1)] = [p.strip() for p in match.group(2).split(",") if p.strip()]
        natives = NativeFunctionRegistryTests().native_names()
        self.assertEqual(set(declared), natives)
        for name, params in declared.items():
            # `called-only` functions have no parameter list in the registry (upstream's Lua never
            # defines them); the declaration then carries the names of our own specification.
            if by_name[name]["params"] is not None:
                self.assertEqual(params, by_name[name]["params"], name)

    def test_meta_files_are_not_embedded(self):
        """Only lua/*.lua is embedded and run; a meta file there would overwrite the native functions."""
        self.assertFalse(list((self.ROOT / "lua").glob("*Natives*.lua")), "meta declarations must live in lua/meta/")


if __name__ == "__main__":
    unittest.main()
