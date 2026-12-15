"""Tests for tools/native_surface.py on a small synthetic pair of checkouts (no upstream files needed)."""

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import native_surface


def write(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def registry(*called_only: str, lua: tuple[str, ...] = ()) -> dict:
    functions = [{"name": n, "source": "called-only"} for n in called_only]
    functions += [{"name": n, "source": "lua"} for n in lua]
    return {"functions": functions}


class NativeSurfaceTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        root = Path(self.tmp.name)
        self.eeex, self.loader = root / "EEex", root / "InfinityLoader"
        scripts = self.eeex / "EEex" / "copy" / "EEex_scripts"
        write(
            scripts / "A.lua", "local x = EEex.DeepCopy(t)\nEEex.Missing(1)\n-- EEex_OnlyInComment()\nEEex_Native(1)\n"
        )
        write(self.eeex / "EEex" / "patch" / "ACTION.IDS", "474 EEex_ScriptKeyword(S:Name*)\n")
        write(
            self.loader / "InfinityLoaderDLL" / "a.cpp",
            'exposeToLua(L, prefixed("Native"), nativeLua);\nexposeToLua(L, prefixed("Extra"), extraLua);\n',
        )
        write(self.loader / "LuaBindingsCore" / "b.cpp", 'exposeToLua(L, prefixed("OtherLib"), otherLua);\n')
        generated = 'tolua_function(L, "DeepCopy", &tolua_function_EEex_DeepCopy);\ntolua_usertype(L, "CGameSprite");\n'
        write(self.loader / "EEex-v1" / "Generated" / "EEexLua_generated.cpp", generated)
        write(self.loader / "LuaBindings-PST" / "EEexLua_generated.cpp", 'tolua_usertype(L, "CGameSprite");\n')

    def test_inventory(self):
        data = native_surface.inventory(
            self.eeex, self.loader,
            registry("EEex_Native", "EEex_ScriptKeyword", "EEex_OnlyInComment", "EEex_Nowhere", lua=("EEex_Lua",)),
        )  # fmt: skip
        self.assertEqual(data["native_eeex_functions"], 3)
        self.assertEqual(data["native_eeex_functions_by_directory"], {"InfinityLoaderDLL": 2, "LuaBindingsCore": 1})
        self.assertEqual(data["native_eeex_functions_not_in_registry"], ["EEex_Extra", "EEex_OtherLib"])
        self.assertEqual(
            data["called_only_classes"],
            {"native (exposeToLua)": 1, "script keyword (IDS)": 1, "comment only": 1, "unresolved": 1},
        )
        self.assertEqual(data["called_only_unresolved"], ["EEex_Nowhere"])
        self.assertEqual(data["module_functions_called_by_upstream_lua"], 2)
        self.assertEqual(data["registry_names_starting_with_EEex_dot"], 0)
        self.assertEqual(data["tolua_trees"]["EEex-v1"]["module_functions"], 1)
        self.assertEqual(data["tolua_trees"]["EEex-v1"]["called_by_lua_but_not_bound"], ["Missing"])
        self.assertEqual(data["tolua_trees"]["LuaBindings-PST"]["module_functions"], 0)  # a tree without the module
        self.assertEqual(data["tolua_trees"]["LuaBindings-PST"]["usertypes"], 1)

    def test_cli_rejects_wrong_checkouts(self):
        self.assertEqual(native_surface.main(["--eeex", self.tmp.name, "--infinityloader", self.tmp.name]), 2)

    def test_cli_prints_json(self):
        reg = Path(self.tmp.name) / "registry.json"
        reg.write_text(json.dumps(registry("EEex_Native")), encoding="utf-8")
        from contextlib import redirect_stdout
        from io import StringIO

        out = StringIO()
        with redirect_stdout(out):
            code = native_surface.main(
                ["--eeex", str(self.eeex), "--infinityloader", str(self.loader), "--registry", str(reg), "--json"]
            )
        self.assertEqual(code, 0)
        self.assertEqual(json.loads(out.getvalue())["native_eeex_functions"], 3)


if __name__ == "__main__":
    unittest.main()
