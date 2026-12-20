# lua/ - Lua sources compiled into libEEex.so

- Every `*.lua` file here is embedded into the library at configure time (`cmake/embed_lua.cmake`) and run, in file-name
  order, in the engine's own Lua 5.2 state right after the bridge registered the natives (`src/lua_chunks.*`,
  ADR-0007). Nothing here is shipped as a separate file.
- `EEex_Area.lua` holds `EEex_Area_GetVisible` (ADR-0015): plain Lua over the userdata chain, upstream's code path exactly (no null checks); check it with `tools/lua/diff_area.lua`. `lua/meta/EEex_Types.lua` declares the userdata types for editors (not embedded).
- `EEex_GameObject.lua` holds `EEex_GameObject_Get`, `CastUserType`/`CastUT` (ADR-0017; check it with `tools/lua/diff_gameobject.lua`); `EEex_RunWithStack` lives in `EEex_Support.lua`. The same file holds `EEex_GameObject_GetUnderCursor`/`GetUnderCursorID`, and `EEex_UserDataGlobals.lua` the alias `EEex_EngineGlobal_CBaldurChitin` (a proxy, not a function: it is the one global here that is not in the registry; ADR-0018; check with `tools/lua/diff_gameobject_cursor.lua`).
- `EEex_Sprite.lua` holds the `EEex_Sprite_*` selection / party-size / portrait functions and the five load-time deprecated `EEex_GameObject_*Selected*` names (ADR-0019; check with `tools/lua/diff_sprite_selection.lua`). Which global each function calls is part of the contract (the file header lists it); the deprecated names must stay plain assignments below the functions.
- `EEex_Variable.lua` (the `CVariableHash` accessors; `Find`/`GetOrCreate` call the natives of `src/lua_gamestate.cpp` through the private table `EEex_Private_Variable`) and `EEex_GameState.lua` (global variables, input mode, pause, listeners; ADR-0020; check with `tools/lua/diff_gamestate.lua`). `EEex_Flags` lives in `EEex_Support.lua`. Only the Initialized listeners fire; the other four kinds register but nothing calls their `Hook_*` functions yet. Which global each function calls is part of the contract (the file header lists it). A column-0 `NAME = true|false|nil` is a literal, not an alias. Non-registry globals need a reason (ADR-0020 decision 9); a private native table is captured into a local and removed from the globals.
- `EEex_Key.lua` holds the `EEex_Key_*` functions (ADR-0022; check with `tools/lua/diff_key.lua`). `EEex_Key_Hook_AfterEventsPoll(event)` is called by the native `SDL_PollEvent` hook for every event (a true answer swallows it); listeners run through `EEex_Utility_TryIgnore`, held keys are kept in `EEex_Key_Private_PressedStack`, and `ipairs` on the live listener tables is deliberate (a listener added during a dispatch is visited). The state tables and the table `SDL_EventType` are non-registry globals kept on purpose (header; the stray-globals test allows only that one name). `GetPressedStack` calls `EEex_Utility_DeepCopy` where upstream calls `EEex.DeepCopy`.
- `EEex_Resource.lua` holds the 2DA functions of `EEex_Resource` (ADR-0023; check with `tools/lua/diff_resource.lua`). The instance methods (`array:getAtPoint(...)`) are bound with the local `bindMethod`, which skips a missing `C2DArray` type table so that one missing type cannot stop later chunks; the iterators call the instance methods, so a mod that replaces one is honoured. `EEex_Resource_Load2DA` is the one function that differs by design from upstream (no scratch structure: `array:Load(string)`). The IDS part at the end (ADR-0024; check with `tools/lua/diff_resource_ids.lua`) binds `CAIIdList` methods with `bindIdsMethod` and defines the `Construct1`/`LoadList2` aliases; `EEex_Resource_LoadIDS` is excluded from the differential test by design (same reason).
- `EEex_Utility.lua` holds the `EEex_Utility_*` functions; `EEex_Support.lua` holds two plain-Lua functions upstream keeps in its assembly file (`EEex_ErrorMessageHandler`, `EEex_Split`) because the Utility helpers call them by name. Load order does not matter (globals resolve at call time). Which global a helper calls is observable by mods: keep the table in ADR-0010 decision 1 true, never cache a global in a local.
- Define only the global names that `api/eeex_api.json` lists, with **exactly** its parameter lists; everything else is
  `local`. `tools/tests/test_api.py` (`LuaSourceRegistryTests`) checks names, parameters, aliases and the `implemented`
  status in both directions; `tests/test_lua_utility.cpp` checks that only `EEex_*` globals (and the one allowed `SDL_EventType`, ADR-0022 decision 5) are added.
- **Public functions are documented in LuaCATS** (the Lua Language Server format,
  <https://luals.github.io/wiki/annotations/>): a `---` description, then one `---@param name type description` per
  parameter (`...` for varargs) and `---@return type name` (see `EEex_Utility.lua`); an alias assignment gets a `---`
  description and `---@see`. The iterator and generator types are `---@alias` types at the top of the file.
  `tools/tests/test_api.py` (`LuaCatsStyleTests`) guards that the annotations exist and match the parameters;
  validate their syntax and types with `nix run nixpkgs#lua-language-server -- --check=lua --configpath=$PWD/.luarc.json`
  (ad hoc, not part of the dev shell; `.luarc.json` selects Lua 5.2). Regular `--` comments stay for file headers and
  implementation notes.
- `lua/meta/` holds `---@meta` declarations of the functions implemented in C++ (`EEex_Natives.lua`) for editors and
  the language server. It is **not embedded and never run** (only `lua/*.lua` is): add an entry whenever a function
  is added to `kNatives`.
- Style the checks rely on: `function NAME(params)` and `ALIAS = TARGET` at column 0, tabs for indentation.
- Lua 5.2 only, and only the engine's libraries: `_G`, `table`, `string`, `bit32`, `math`, `debug` (no `io`, `os`, `coroutine`,
  `package`, `require`). Text chunks only (binary chunks are refused).
- Behaviour comes from what upstream's **code** does (CONTRIBUTING §1): specify it in `tests/lua/*_spec.lua` in your own
  words, implement from that, then run `tools/lua/diff_utility.lua` (iterators), `tools/lua/diff_cptrlist.lua` (`IterateCPtrList`), `tools/lua/diff_freecptrlist.lua` (`FreeCPtrList`) or `tools/lua/diff_helpers.lua` (general-purpose helpers) against an upstream checkout (Lua oracles) or
  `tools/lua/diff_deepcopy.sh` (native oracles: the native parts of EEex are C++ in the InfinityLoader repository,
  `EEex-Core-Shared-Files/` and `InfinityLoaderDLL/`). Never copy or paraphrase
  upstream code or comments.
