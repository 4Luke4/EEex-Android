// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// build_id.h - recognise WHICH build of the game library is loaded, cheaply and without any
// hard-coded address (ADR-0015 decision 1).
//
// WHY WE NEED IT
//   The byte offsets of engine structures differ between games (ADR-0013 fact 9): `CInfGame`
//   fields sit at different places in IWD:EE and in PST:EE. Using the wrong table would read
//   random memory, so the module must know exactly which build it runs in.
//
// HOW
//   Every ELF library built by the Android NDK carries a GNU "build id": a 20-byte hash the linker
//   stores in a NOTE record (ELF specification, "Note Section"; the GNU extension is type 3, name
//   "GNU"). It is part of the library's loaded image, so reading it costs a few memory reads, not
//   a pass over a 13 MB file. Two different libraries have different ids; the four 2.7.3.2 games
//   ship one byte-identical library and so share an id.
//
//   `parse_build_id` is pure (host-tested on synthetic note data); `library_build_id` walks the
//   loaded libraries with bionic's `dl_iterate_phdr` to find the notes of the game library.
#pragma once

#include <cstddef>
#include <cstdint>

namespace eeex::buildid {

/// Largest build id we format (the GNU linker emits 20 bytes; others up to 64 are legal).
inline constexpr std::size_t kMaxIdBytes = 64;

/// Finds the GNU build id in a block of ELF notes (`size` bytes at `notes`) and writes it as
/// lower-case hex plus a terminating NUL into `hex` (capacity `capacity`). Returns false when
/// there is no such note, the data is malformed, or `hex` is too small. Never reads outside
/// `[notes, notes + size)`.
bool parse_build_id(const unsigned char* notes, std::size_t size, char* hex,
                    std::size_t capacity) noexcept;

/// The build id of the loaded library whose path ends with `suffix` (e.g. "libBaldursGate.so"),
/// as lower-case hex. Returns false when the library is not loaded or has no build id.
bool library_build_id(const char* suffix, char* hex, std::size_t capacity) noexcept;

}  // namespace eeex::buildid
