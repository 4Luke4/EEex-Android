// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// android_input.h - the few Android framework (Java) calls the desktop-input feature needs, made
// through JNI: "is a mouse attached?" and "hide / show the Android mouse pointer".
//
// WHY JNI AT ALL
//   The games are Java + native: the Android pointer is drawn by the system and is controlled by
//   the Java `View` of the game window (SDLSurface). The native SDL of the games has no way to hide
//   it (InfinityLoader-Android ADR-0006 fact 16, EEex-Android ADR-0004 fact 4), so we call the
//   framework ourselves. All calls are defensive: any failure leaves no pending Java exception and
//   is reported to the caller, never thrown.
#pragma once

#include <jni.h>

#include <cstddef>

namespace eeex::android {

/// Result of asking Android whether a mouse is attached.
struct MouseScan {
    bool ok = false;  ///< false if the scan itself failed (the other fields are then meaningless)
    bool mouse_present = false;  ///< at least one non-virtual device with the mouse source
    char first_name[64] = {};    ///< name of the first such device (for the log)
    int device_count = 0;        ///< how many input devices Android listed
};

/// Ask android.view.InputDevice for all devices and apply input::is_mouse_device to each. Works
/// from any thread that has a valid `env`.
MouseScan scan_for_mouse(JNIEnv* env) noexcept;

/// Hide (`hidden` = true) or restore the Android mouse pointer over the game's SurfaceView by
/// setting its PointerIcon (TYPE_NULL = invisible, null = default). `activity_class` is SDLActivity
/// (the class that owns the static `mSurface` field). Must run on the Android UI thread to be fully
/// safe; the system applies the new icon at the next pointer event. Returns false (nothing changed,
/// nothing pending) if the window does not exist yet, the API is missing (Android older than 7.0)
/// or any call failed.
bool set_pointer_hidden(JNIEnv* env, jclass activity_class, bool hidden) noexcept;

/// Outcome of looking for a file in the player's Data Folder.
enum class FolderRead {
    Ok,        ///< the file was found and read (`length` bytes in the buffer)
    NoFolder,  ///< the player has not chosen a Data Folder (or the game has not restored it yet)
    NotFound,  ///< a Data Folder is set but contains no file of that name
    Failed,    ///< a JNI/Java step failed (logged); treat like "not available"
};

/// Read the file `name` (a plain file name, no path) from the root of the Data Folder the player
/// chose under Options -> Data Folder. That folder is an Android Storage Access Framework (SAF)
/// tree, which native code cannot open by path; the game's Java object
/// `SDLActivity.mInfinityFileHelper` holds its tree URI (`userSaveFolderUri`) and a
/// ContentResolver, which are used here exactly like the game's own import code does. Reads at most
/// `capacity - 1` bytes and NUL-terminates. `activity` is the SDLActivity object
/// (SDL_AndroidGetActivity()). Never leaves a pending exception.
FolderRead read_data_folder_file(JNIEnv* env, jobject activity, const char* name, char* out,
                                 std::size_t capacity, std::size_t* length) noexcept;

}  // namespace eeex::android
