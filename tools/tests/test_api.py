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
    the coverage report lie. Natives are also restricted to functions whose behaviour upstream
    documents (the `documented` flag): implementing an undocumented one would mean guessing.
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

    def test_natives_are_documented_public_functions(self):
        registry_data = json.loads(check_api.REGISTRY.read_text(encoding="utf-8"))
        by_name = {f["name"]: f for f in registry_data["functions"]}
        for name in self.native_names():
            self.assertIn(name, by_name)
            self.assertTrue(by_name[name]["documented"], f"{name}: upstream does not document it")
            self.assertEqual(by_name[name]["visibility"], "public")


if __name__ == "__main__":
    unittest.main()
