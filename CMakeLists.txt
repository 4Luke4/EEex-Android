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

if(NOT ANDROID)
    message(FATAL_ERROR "EEex-Android only builds for Android. Use tools/build_android.sh.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

configure_file(cmake/version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/version.h" @ONLY)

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
add_library(eeex SHARED src/eeex_module.cpp)
set_target_properties(eeex PROPERTIES OUTPUT_NAME "EEex")
target_include_directories(eeex PRIVATE include "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_options(eeex PRIVATE -fno-exceptions -fno-rtti -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror)
target_link_libraries(eeex PRIVATE infinityloader_import_stub log)
target_link_options(eeex PRIVATE
    -Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384
    -Wl,--no-undefined -Wl,--build-id=sha1)
install(TARGETS eeex LIBRARY DESTINATION "lib/${ANDROID_ABI}")
