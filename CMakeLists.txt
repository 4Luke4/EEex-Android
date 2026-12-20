# SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
#
# EEex-Android native module (libEEex.so).
#
# libEEex.so is loaded into the game process (the patcher adds it as a dependency of
# the game's libBaldursGate.so) and registers itself with InfinityLoader-Android
# through its C ABI (include/infinityloader/loader.h).
#
#   cmake -S . -B build/android/arm64-v8a -G Ninja \
#         -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_ROOT/build/cmake/android.toolchain.cmake \
#         -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-21
cmake_minimum_required(VERSION 3.22)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" EEEX_VERSION LIMIT_COUNT 1)
if(NOT EEEX_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+(-[0-9A-Za-z.-]+)?$")
    message(FATAL_ERROR "VERSION file does not contain a SemVer string: '${EEEX_VERSION}'")
endif()
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" EEEX_VERSION_CORE "${EEEX_VERSION}")
project(EEexAndroid VERSION ${EEEX_VERSION_CORE} LANGUAGES C CXX)

# The module itself only builds for Android (tools/build_android.sh). The engine-independent logic
# (src/tlk_paths.*) additionally has host unit tests: tools/run_host_tests.sh sets EEEX_BUILD_TESTS.
option(EEEX_BUILD_TESTS "Build the host unit tests (no Android module)" OFF)
if(NOT ANDROID AND NOT EEEX_BUILD_TESTS)
    message(FATAL_ERROR "EEex-Android only builds for Android. Use tools/build_android.sh "
                        "(or -DEEEX_BUILD_TESTS=ON for the host unit tests).")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

configure_file(cmake/version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/version.h" @ONLY)

# ---- Engine-independent logic (host + Android) ------------------------------------
# The Lua sources (lua/*.lua) are embedded into the library as byte arrays.
include(cmake/embed_lua.cmake)
eeex_embed_lua("${CMAKE_CURRENT_SOURCE_DIR}/lua" "${CMAKE_CURRENT_BINARY_DIR}/generated/lua_chunks_data.cpp")

add_library(eeex_core STATIC src/tlk_paths.cpp src/input_mode.cpp src/lua_natives.cpp
            src/lua_userdata.cpp src/lua_gamestate.cpp src/lua_resource.cpp src/lua_engine_hooks.cpp src/lua_key.cpp src/build_id.cpp src/lua_chunks.cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/lua_chunks_data.cpp")
target_include_directories(eeex_core PUBLIC src)
target_compile_options(eeex_core PRIVATE -fno-exceptions -fno-rtti -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror)

if(EEEX_BUILD_TESTS)
    enable_testing()
    add_executable(test_tlk_paths tests/test_tlk_paths.cpp)
    target_link_libraries(test_tlk_paths PRIVATE eeex_core)
    target_compile_options(test_tlk_paths PRIVATE -Wall -Wextra -Werror)
    add_test(NAME tlk_paths COMMAND test_tlk_paths)
    add_executable(test_input_mode tests/test_input_mode.cpp)
    target_link_libraries(test_input_mode PRIVATE eeex_core)
    target_compile_options(test_input_mode PRIVATE -Wall -Wextra -Werror)
    target_compile_definitions(test_input_mode PRIVATE EEEX_CONF_TEMPLATE="${CMAKE_CURRENT_SOURCE_DIR}/docs/eeex.conf")
    add_test(NAME input_mode COMMAND test_input_mode)

    # The Lua bridge test links a REAL Lua 5.2 (nixpkgs lua5_2 in the dev shell; the engine embeds
    # 5.2.4). The shipped module never links Lua: it calls the engine's own (src/lua_api.h).
    find_path(EEEX_LUA_INCLUDE lua.h HINTS "$ENV{EEEX_LUA52_ROOT}/include" REQUIRED NO_DEFAULT_PATH)
    find_library(EEEX_LUA_LIBRARY NAMES lua lua5.2 HINTS "$ENV{EEEX_LUA52_ROOT}/lib" REQUIRED NO_DEFAULT_PATH)
    add_executable(test_lua_natives tests/test_lua_natives.cpp)
    target_include_directories(test_lua_natives PRIVATE "${EEEX_LUA_INCLUDE}")
    target_link_libraries(test_lua_natives PRIVATE eeex_core "${EEEX_LUA_LIBRARY}")
    target_compile_options(test_lua_natives PRIVATE -Wall -Wextra -Werror)
    add_test(NAME lua_natives COMMAND test_lua_natives)
    add_executable(test_lua_userdata tests/test_lua_userdata.cpp)
    target_include_directories(test_lua_userdata PRIVATE "${EEEX_LUA_INCLUDE}")
    target_link_libraries(test_lua_userdata PRIVATE eeex_core "${EEEX_LUA_LIBRARY}")
    target_compile_options(test_lua_userdata PRIVATE -Wall -Wextra -Werror)
    add_test(NAME lua_userdata COMMAND test_lua_userdata)
    add_executable(test_lua_area tests/test_lua_area.cpp)
    target_include_directories(test_lua_area PRIVATE "${EEEX_LUA_INCLUDE}")
    target_link_libraries(test_lua_area PRIVATE eeex_core "${EEEX_LUA_LIBRARY}")
    target_compile_options(test_lua_area PRIVATE -Wall -Wextra -Werror)
    target_compile_definitions(test_lua_area PRIVATE EEEX_AREA_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Area.lua")
    add_test(NAME lua_area COMMAND test_lua_area)
    add_executable(test_lua_gameobject tests/test_lua_gameobject.cpp)
    target_include_directories(test_lua_gameobject PRIVATE "${EEEX_LUA_INCLUDE}")
    target_link_libraries(test_lua_gameobject PRIVATE eeex_core "${EEEX_LUA_LIBRARY}")
    target_compile_options(test_lua_gameobject PRIVATE -Wall -Wextra -Werror)
    target_compile_definitions(test_lua_gameobject PRIVATE
        EEEX_SUPPORT_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Support.lua"
        EEEX_GAMEOBJECT_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_GameObject.lua"
        EEEX_USERDATA_GLOBALS_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_UserDataGlobals.lua")
    add_test(NAME lua_gameobject COMMAND test_lua_gameobject)
    add_executable(test_lua_sprite tests/test_lua_sprite.cpp)
    target_include_directories(test_lua_sprite PRIVATE "${EEEX_LUA_INCLUDE}")
    target_link_libraries(test_lua_sprite PRIVATE eeex_core "${EEEX_LUA_LIBRARY}")
    target_compile_options(test_lua_sprite PRIVATE -Wall -Wextra -Werror)
    target_compile_definitions(test_lua_sprite PRIVATE
        EEEX_SUPPORT_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Support.lua"
        EEEX_GAMEOBJECT_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_GameObject.lua"
        EEEX_USERDATA_GLOBALS_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_UserDataGlobals.lua"
        EEEX_SPRITE_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Sprite.lua")
    add_test(NAME lua_sprite COMMAND test_lua_sprite)
    add_executable(test_lua_gamestate tests/test_lua_gamestate.cpp)
    target_include_directories(test_lua_gamestate PRIVATE "${EEEX_LUA_INCLUDE}")
    target_link_libraries(test_lua_gamestate PRIVATE eeex_core "${EEEX_LUA_LIBRARY}")
    target_compile_options(test_lua_gamestate PRIVATE -Wall -Wextra -Werror)
    target_compile_definitions(test_lua_gamestate PRIVATE
        EEEX_UTILITY_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Utility.lua"
        EEEX_SUPPORT_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Support.lua"
        EEEX_VARIABLE_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Variable.lua"
        EEEX_GAMESTATE_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_GameState.lua")
    add_test(NAME lua_gamestate COMMAND test_lua_gamestate)
    add_executable(test_lua_resource tests/test_lua_resource.cpp)
    target_include_directories(test_lua_resource PRIVATE "${EEEX_LUA_INCLUDE}")
    target_link_libraries(test_lua_resource PRIVATE eeex_core "${EEEX_LUA_LIBRARY}")
    target_compile_options(test_lua_resource PRIVATE -Wall -Wextra -Werror)
    target_compile_definitions(test_lua_resource PRIVATE
        EEEX_UTILITY_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Utility.lua"
        EEEX_SUPPORT_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Support.lua"
        EEEX_RESOURCE_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Resource.lua")
    add_test(NAME lua_resource COMMAND test_lua_resource)
    add_executable(test_lua_ids tests/test_lua_ids.cpp)
    target_include_directories(test_lua_ids PRIVATE "${EEEX_LUA_INCLUDE}")
    target_link_libraries(test_lua_ids PRIVATE eeex_core "${EEEX_LUA_LIBRARY}")
    target_compile_options(test_lua_ids PRIVATE -Wall -Wextra -Werror)
    target_compile_definitions(test_lua_ids PRIVATE
        EEEX_UTILITY_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Utility.lua"
        EEEX_SUPPORT_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Support.lua"
        EEEX_RESOURCE_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Resource.lua")
    add_test(NAME lua_ids COMMAND test_lua_ids)
    add_executable(test_lua_engine_hooks tests/test_lua_engine_hooks.cpp)
    target_include_directories(test_lua_engine_hooks PRIVATE "${EEEX_LUA_INCLUDE}")
    target_link_libraries(test_lua_engine_hooks PRIVATE eeex_core "${EEEX_LUA_LIBRARY}")
    target_compile_options(test_lua_engine_hooks PRIVATE -Wall -Wextra -Werror)
    target_compile_definitions(test_lua_engine_hooks PRIVATE
        EEEX_UTILITY_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Utility.lua"
        EEEX_GAMESTATE_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_GameState.lua")
    add_test(NAME lua_engine_hooks COMMAND test_lua_engine_hooks)
    add_executable(test_lua_key tests/test_lua_key.cpp)
    target_include_directories(test_lua_key PRIVATE "${EEEX_LUA_INCLUDE}")
    target_link_libraries(test_lua_key PRIVATE eeex_core "${EEEX_LUA_LIBRARY}")
    target_compile_options(test_lua_key PRIVATE -Wall -Wextra -Werror)
    target_compile_definitions(test_lua_key PRIVATE
        EEEX_UTILITY_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Utility.lua"
        EEEX_SUPPORT_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Support.lua"
        EEEX_KEY_LUA="${CMAKE_CURRENT_SOURCE_DIR}/lua/EEex_Key.lua")
    add_test(NAME lua_key COMMAND test_lua_key)
    add_executable(test_build_id tests/test_build_id.cpp)
    target_link_libraries(test_build_id PRIVATE eeex_core)
    target_compile_options(test_build_id PRIVATE -Wall -Wextra -Werror)
    add_test(NAME build_id COMMAND test_build_id)
    add_executable(test_lua_ptr tests/test_lua_ptr.cpp)
    target_link_libraries(test_lua_ptr PRIVATE eeex_core)
    target_compile_options(test_lua_ptr PRIVATE -Wall -Wextra -Werror)
    add_test(NAME lua_ptr COMMAND test_lua_ptr)
    add_executable(test_lua_utility tests/test_lua_utility.cpp)
    target_include_directories(test_lua_utility PRIVATE "${EEEX_LUA_INCLUDE}")
    target_link_libraries(test_lua_utility PRIVATE eeex_core "${EEEX_LUA_LIBRARY}")
    target_compile_options(test_lua_utility PRIVATE -Wall -Wextra -Werror)
    target_compile_definitions(test_lua_utility PRIVATE EEEX_LUA_SPEC="${CMAKE_CURRENT_SOURCE_DIR}/tests/lua/utility_spec.lua")
    add_test(NAME lua_utility COMMAND test_lua_utility)
    set_tests_properties(lua_natives lua_utility lua_userdata lua_area lua_gameobject PROPERTIES TIMEOUT 60)  # a hung Lua loop must fail fast
endif()

if(NOT ANDROID)
    return()  # host test build: nothing below is buildable off-device
endif()

# ---- Import stub for libInfinityLoader.so -----------------------------------
# libEEex.so calls il_register_module(), which lives in InfinityLoader-Android's
# library. We do not build that library here, but the linker needs a library with
# the right SONAME that defines the symbol so it can record
# "DT_NEEDED libInfinityLoader.so" in libEEex.so. This stub provides exactly that and
# is NEVER installed or shipped: at run time the real library is used. Because the
# dynamic linker initialises dependencies first, the loader's constructor always runs
# before ours.
add_library(infinityloader_import_stub SHARED src/loader_import_stub.c)
set_target_properties(infinityloader_import_stub PROPERTIES OUTPUT_NAME "InfinityLoader")
target_include_directories(infinityloader_import_stub PRIVATE include)
target_compile_options(infinityloader_import_stub PRIVATE -fvisibility=default)

# ---- The module ---------------------------------------------------------------
add_library(eeex SHARED src/eeex_module.cpp src/tlk_override.cpp src/desktop_input.cpp src/android_input.cpp src/lua_probe.cpp src/lua_hooks.cpp)
set_target_properties(eeex PROPERTIES OUTPUT_NAME "EEex")
target_include_directories(eeex PRIVATE include "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_options(eeex PRIVATE -fno-exceptions -fno-rtti -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror)
target_link_libraries(eeex PRIVATE eeex_core infinityloader_import_stub log)
target_link_options(eeex PRIVATE
    -Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384
    -Wl,--no-undefined -Wl,--build-id=sha1)
install(TARGETS eeex LIBRARY DESTINATION "lib/${ANDROID_ABI}")
