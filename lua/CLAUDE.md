# lua/ - Lua sources compiled into libEEex.so

- Every `*.lua` file here is embedded into the library at configure time (`cmake/embed_lua.cmake`) and run, in file-name
  order, in the engine's own Lua 5.2 state right after the bridge registered the natives (`src/lua_chunks.*`,
  ADR-0007). Nothing here is shipped as a separate file.
- Define only the global names that `api/eeex_api.json` lists, with **exactly** its parameter lists; everything else is
  `local`. `tools/tests/test_api.py` (`LuaSourceRegistryTests`) checks names, parameters, aliases and the `implemented`
  status in both directions; `tests/test_lua_utility.cpp` checks that only `EEex_*` globals are added.
- Style the checks rely on: `function NAME(params)` and `ALIAS = TARGET` at column 0, tabs for indentation.
- Lua 5.2 only, and only the engine's libraries: `_G`, `table`, `string`, `bit32`, `math`, `debug` (no `io`, `os`, `coroutine`,
  `package`, `require`). Text chunks only (binary chunks are refused).
- Behaviour comes from what upstream's **code** does (CONTRIBUTING §1): specify it in `tests/lua/*_spec.lua` in your own
  words, implement from that, then run `tools/lua/diff_utility.lua` against an upstream checkout (Lua oracles) or
  `tools/lua/diff_deepcopy.sh` (native oracles: the native parts of EEex are C++ in the InfinityLoader repository,
  `EEex-Core-Shared-Files/` and `InfinityLoaderDLL/`). Never copy or paraphrase
  upstream code or comments.
