// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// android_input.cpp - see android_input.h.
//
// JNI REFRESHER (why the code looks the way it does)
//   * JNIEnv is a table of functions; every call may leave a pending Java exception. While one is
//     pending, almost any further JNI call is undefined behaviour, so we check after every step
//     that can throw, log, clear it, and bail out.
//   * Each object we obtain is a "local reference", valid until the native frame returns. These
//     functions are called repeatedly from a long-running thread, so every reference is released
//     with DeleteLocalRef (the table of local references is small).
//   * Class and method names are Java binary names / JVM descriptors (e.g. "(I)Z" = takes an int,
//     returns a boolean).
#include "android_input.h"

#include <android/log.h>

#include <cstring>

#include "input_mode.h"

namespace eeex::android {

namespace {

constexpr const char* kTag = "EEex";

/// Releases a local reference when it goes out of scope.
class LocalRef {
public:
    LocalRef(JNIEnv* env, jobject object) noexcept : env_(env), object_(object) {}
    ~LocalRef() {
        if (object_ != nullptr) env_->DeleteLocalRef(object_);
    }
    LocalRef(const LocalRef&) = delete;
    LocalRef& operator=(const LocalRef&) = delete;
    LocalRef(LocalRef&& other) noexcept : env_(other.env_), object_(other.object_) {
        other.object_ = nullptr;
    }
    LocalRef& operator=(LocalRef&& other) noexcept {
        if (this != &other) {
            if (object_ != nullptr) env_->DeleteLocalRef(object_);
            env_ = other.env_;
            object_ = other.object_;
            other.object_ = nullptr;
        }
        return *this;
    }
    jobject get() const noexcept { return object_; }
    explicit operator bool() const noexcept { return object_ != nullptr; }

private:
    JNIEnv* env_;
    jobject object_;
};

/// True (and the exception cleared and logged) if a Java exception is pending.
bool failed(JNIEnv* env, const char* what) noexcept {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionClear();
    __android_log_print(ANDROID_LOG_WARN, kTag, "JNI: %s failed (a Java exception was cleared)",
                        what);
    return true;
}

}  // namespace

MouseScan scan_for_mouse(JNIEnv* env) noexcept {
    MouseScan scan;
    if (env == nullptr) return scan;
    LocalRef input_device(env, env->FindClass("android/view/InputDevice"));
    if (failed(env, "FindClass InputDevice") || !input_device) return scan;
    const auto cls = static_cast<jclass>(input_device.get());
    const jmethodID get_ids = env->GetStaticMethodID(cls, "getDeviceIds", "()[I");
    const jmethodID get_device =
        env->GetStaticMethodID(cls, "getDevice", "(I)Landroid/view/InputDevice;");
    const jmethodID get_sources = env->GetMethodID(cls, "getSources", "()I");
    const jmethodID is_virtual = env->GetMethodID(cls, "isVirtual", "()Z");
    const jmethodID get_name = env->GetMethodID(cls, "getName", "()Ljava/lang/String;");
    if (failed(env, "InputDevice method lookup") || get_ids == nullptr || get_device == nullptr ||
        get_sources == nullptr || is_virtual == nullptr || get_name == nullptr) {
        return scan;
    }
    // InputDevice.isExternal() is public since Android 10 (API 29). On older versions the lookup
    // fails with NoSuchMethodError; that is expected, so the exception is cleared silently and
    // every device counts as external.
    const jmethodID is_external = env->GetMethodID(cls, "isExternal", "()Z");
    if (env->ExceptionCheck()) env->ExceptionClear();
    LocalRef ids(env, env->CallStaticObjectMethod(cls, get_ids));
    if (failed(env, "InputDevice.getDeviceIds") || !ids) return scan;
    const auto id_array = static_cast<jintArray>(ids.get());
    const jsize count = env->GetArrayLength(id_array);
    scan.device_count = static_cast<int>(count);
    for (jsize i = 0; i < count; ++i) {
        jint id = 0;
        env->GetIntArrayRegion(id_array, i, 1, &id);
        if (failed(env, "GetIntArrayRegion")) return scan;
        LocalRef device(env, env->CallStaticObjectMethod(cls, get_device, id));
        if (failed(env, "InputDevice.getDevice") || !device)
            continue;  // the device vanished: skip it
        const jint sources = env->CallIntMethod(device.get(), get_sources);
        const bool virtual_device = env->CallBooleanMethod(device.get(), is_virtual) != JNI_FALSE;
        const bool external_device = is_external == nullptr ||
                                     env->CallBooleanMethod(device.get(), is_external) != JNI_FALSE;
        if (failed(env, "InputDevice.getSources/isVirtual/isExternal")) continue;
        if (!input::is_mouse_device(static_cast<int>(sources), virtual_device, external_device))
            continue;
        if (!scan.mouse_present) {
            scan.mouse_present = true;
            LocalRef name(env, env->CallObjectMethod(device.get(), get_name));
            if (!failed(env, "InputDevice.getName") && name) {
                const char* utf = env->GetStringUTFChars(static_cast<jstring>(name.get()), nullptr);
                if (utf != nullptr) {
                    std::strncpy(scan.first_name, utf, sizeof scan.first_name - 1);
                    env->ReleaseStringUTFChars(static_cast<jstring>(name.get()), utf);
                }
            }
        }
    }
    scan.ok = true;
    return scan;
}

bool set_pointer_hidden(JNIEnv* env, jclass activity_class, bool hidden) noexcept {
    if (env == nullptr || activity_class == nullptr) return false;

    // The game window: static field SDLActivity.mSurface (type SDLSurface, a SurfaceView).
    const jfieldID surface_field =
        env->GetStaticFieldID(activity_class, "mSurface", "Lorg/libsdl/app/SDLSurface;");
    if (failed(env, "SDLActivity.mSurface lookup") || surface_field == nullptr) return false;
    LocalRef surface(env, env->GetStaticObjectField(activity_class, surface_field));
    if (!surface)
        return false;  // the window does not exist yet; the caller retries on the next event

    // android.view.PointerIcon exists since Android 7.0 (API 24); the games' minSdk is 21, so a
    // missing class is a normal outcome (there is then no system pointer to hide in the first
    // place).
    LocalRef icon_class(env, env->FindClass("android/view/PointerIcon"));
    if (failed(env, "FindClass PointerIcon") || !icon_class) return false;
    const auto icon_cls = static_cast<jclass>(icon_class.get());
    LocalRef view_class(env, env->FindClass("android/view/View"));
    if (failed(env, "FindClass View") || !view_class) return false;
    const auto view_cls = static_cast<jclass>(view_class.get());
    const jmethodID set_icon =
        env->GetMethodID(view_cls, "setPointerIcon", "(Landroid/view/PointerIcon;)V");
    if (failed(env, "View.setPointerIcon lookup") || set_icon == nullptr) return false;

    // hidden: the system icon of type TYPE_NULL (an invisible pointer). shown: null restores the
    // default.
    if (hidden) {
        const jfieldID type_null = env->GetStaticFieldID(icon_cls, "TYPE_NULL", "I");
        const jmethodID get_context =
            env->GetMethodID(view_cls, "getContext", "()Landroid/content/Context;");
        const jmethodID get_system_icon = env->GetStaticMethodID(
            icon_cls, "getSystemIcon", "(Landroid/content/Context;I)Landroid/view/PointerIcon;");
        if (failed(env, "PointerIcon lookup") || type_null == nullptr || get_context == nullptr ||
            get_system_icon == nullptr) {
            return false;
        }
        const jint type = env->GetStaticIntField(icon_cls, type_null);
        LocalRef context(env, env->CallObjectMethod(surface.get(), get_context));
        if (failed(env, "View.getContext") || !context) return false;
        jobject made = env->CallStaticObjectMethod(icon_cls, get_system_icon, context.get(), type);
        if (failed(env, "PointerIcon.getSystemIcon") || made == nullptr) return false;
        env->CallVoidMethod(surface.get(), set_icon, made);
        env->DeleteLocalRef(made);
        return !failed(env, "View.setPointerIcon");
    }
    env->CallVoidMethod(surface.get(), set_icon, static_cast<jobject>(nullptr));
    return !failed(env, "View.setPointerIcon(null)");
}

FolderRead read_data_folder_file(JNIEnv* env, jobject activity, const char* name, char* out,
                                 std::size_t capacity, std::size_t* length) noexcept {
    *length = 0;
    if (capacity != 0) out[0] = '\0';
    if (env == nullptr || activity == nullptr || name == nullptr || capacity < 2)
        return FolderRead::Failed;

    // 1. The game's file helper object and, in it, the tree URI of the chosen folder and the
    // ContentResolver. These are
    //    private fields of the game's own classes (GetFieldID ignores Java access rules); they
    //    exist with these names in the 2.7.3.2 and 3.2.2.0 builds (EEex-Android ADR-0005).
    LocalRef activity_class(env, env->GetObjectClass(activity));
    if (!activity_class) return FolderRead::Failed;
    const jfieldID helper_field =
        env->GetFieldID(static_cast<jclass>(activity_class.get()), "mInfinityFileHelper",
                        "Lcom/beamdog/infinity/InfinityFileHelper;");
    if (failed(env, "SDLActivity.mInfinityFileHelper lookup") || helper_field == nullptr)
        return FolderRead::Failed;
    LocalRef helper(env, env->GetObjectField(activity, helper_field));
    if (!helper) return FolderRead::NoFolder;
    LocalRef helper_class(env, env->GetObjectClass(helper.get()));
    if (!helper_class) return FolderRead::Failed;
    const auto helper_cls = static_cast<jclass>(helper_class.get());
    const jfieldID uri_field =
        env->GetFieldID(helper_cls, "userSaveFolderUri", "Landroid/net/Uri;");
    const jfieldID resolver_field =
        env->GetFieldID(helper_cls, "contentResolver", "Landroid/content/ContentResolver;");
    if (failed(env, "InfinityFileHelper field lookup") || uri_field == nullptr ||
        resolver_field == nullptr) {
        return FolderRead::Failed;
    }
    LocalRef tree(env, env->GetObjectField(helper.get(), uri_field));
    if (!tree) return FolderRead::NoFolder;  // no Data Folder chosen (or not restored yet)
    LocalRef resolver(env, env->GetObjectField(helper.get(), resolver_field));
    if (!resolver) return FolderRead::Failed;

    // 2. List the children of the tree's root document and find `name` (DocumentsContract, public
    // API since Android 5.0).
    LocalRef contract_class(env, env->FindClass("android/provider/DocumentsContract"));
    LocalRef resolver_class(env, env->FindClass("android/content/ContentResolver"));
    LocalRef cursor_class(env, env->FindClass("android/database/Cursor"));
    LocalRef stream_class(env, env->FindClass("java/io/InputStream"));
    LocalRef string_class(env, env->FindClass("java/lang/String"));
    if (failed(env, "FindClass (SAF)") || !contract_class || !resolver_class || !cursor_class ||
        !stream_class || !string_class) {
        return FolderRead::Failed;
    }
    const auto contract = static_cast<jclass>(contract_class.get());
    const auto resolver_cls = static_cast<jclass>(resolver_class.get());
    const auto cursor_cls = static_cast<jclass>(cursor_class.get());
    const auto stream_cls = static_cast<jclass>(stream_class.get());
    const jmethodID tree_id_of = env->GetStaticMethodID(contract, "getTreeDocumentId",
                                                        "(Landroid/net/Uri;)Ljava/lang/String;");
    const jmethodID children_of =
        env->GetStaticMethodID(contract, "buildChildDocumentsUriUsingTree",
                               "(Landroid/net/Uri;Ljava/lang/String;)Landroid/net/Uri;");
    const jmethodID document_of =
        env->GetStaticMethodID(contract, "buildDocumentUriUsingTree",
                               "(Landroid/net/Uri;Ljava/lang/String;)Landroid/net/Uri;");
    const jmethodID query =
        env->GetMethodID(resolver_cls, "query",
                         "(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;"
                         "[Ljava/lang/String;Ljava/lang/String;)Landroid/database/Cursor;");
    const jmethodID open_stream = env->GetMethodID(resolver_cls, "openInputStream",
                                                   "(Landroid/net/Uri;)Ljava/io/InputStream;");
    const jmethodID move_next = env->GetMethodID(cursor_cls, "moveToNext", "()Z");
    const jmethodID get_string = env->GetMethodID(cursor_cls, "getString", "(I)Ljava/lang/String;");
    const jmethodID close_cursor = env->GetMethodID(cursor_cls, "close", "()V");
    const jmethodID read_stream = env->GetMethodID(stream_cls, "read", "([BII)I");
    const jmethodID close_stream = env->GetMethodID(stream_cls, "close", "()V");
    if (failed(env, "SAF method lookup") || tree_id_of == nullptr || children_of == nullptr ||
        document_of == nullptr || query == nullptr || open_stream == nullptr ||
        move_next == nullptr || get_string == nullptr || close_cursor == nullptr ||
        read_stream == nullptr || close_stream == nullptr) {
        return FolderRead::Failed;
    }

    LocalRef tree_id(env, env->CallStaticObjectMethod(contract, tree_id_of, tree.get()));
    if (failed(env, "DocumentsContract.getTreeDocumentId") || !tree_id) return FolderRead::Failed;
    LocalRef children(
        env, env->CallStaticObjectMethod(contract, children_of, tree.get(), tree_id.get()));
    if (failed(env, "DocumentsContract.buildChildDocumentsUriUsingTree") || !children)
        return FolderRead::Failed;

    // Projection {"document_id", "_display_name"} = Document.COLUMN_DOCUMENT_ID,
    // Document.COLUMN_DISPLAY_NAME.
    LocalRef projection(env,
                        env->NewObjectArray(2, static_cast<jclass>(string_class.get()), nullptr));
    LocalRef id_column(env, env->NewStringUTF("document_id"));
    LocalRef name_column(env, env->NewStringUTF("_display_name"));
    if (!projection || !id_column || !name_column) return FolderRead::Failed;
    env->SetObjectArrayElement(static_cast<jobjectArray>(projection.get()), 0, id_column.get());
    env->SetObjectArrayElement(static_cast<jobjectArray>(projection.get()), 1, name_column.get());
    LocalRef cursor(
        env, env->CallObjectMethod(resolver.get(), query, children.get(), projection.get(),
                                   static_cast<jobject>(nullptr), static_cast<jobject>(nullptr),
                                   static_cast<jobject>(nullptr)));
    if (failed(env, "ContentResolver.query") || !cursor) return FolderRead::Failed;

    LocalRef document_id(env, nullptr);
    bool found = false;
    bool step_failed = false;
    while (!found && env->CallBooleanMethod(cursor.get(), move_next) != JNI_FALSE) {
        LocalRef display(env, env->CallObjectMethod(cursor.get(), get_string, 1));
        if (failed(env, "Cursor.getString") || !display) {
            step_failed = true;
            break;
        }
        const char* utf = env->GetStringUTFChars(static_cast<jstring>(display.get()), nullptr);
        if (utf == nullptr) {
            step_failed = true;
            break;
        }
        const bool match = std::strcmp(utf, name) == 0;
        env->ReleaseStringUTFChars(static_cast<jstring>(display.get()), utf);
        if (match) {
            document_id = LocalRef(env, env->CallObjectMethod(cursor.get(), get_string, 0));
            found = !failed(env, "Cursor.getString(id)") && document_id;
        }
    }
    const bool iteration_failed = failed(env, "Cursor.moveToNext");
    env->CallVoidMethod(cursor.get(), close_cursor);
    failed(env, "Cursor.close");
    if (step_failed || iteration_failed) return FolderRead::Failed;
    if (!found) return FolderRead::NotFound;

    // 3. Open the document and read it (a configuration file is tiny; at most `capacity - 1` bytes
    // are kept).
    LocalRef document(
        env, env->CallStaticObjectMethod(contract, document_of, tree.get(), document_id.get()));
    if (failed(env, "DocumentsContract.buildDocumentUriUsingTree") || !document)
        return FolderRead::Failed;
    LocalRef stream(env, env->CallObjectMethod(resolver.get(), open_stream, document.get()));
    if (failed(env, "ContentResolver.openInputStream") || !stream) return FolderRead::Failed;
    constexpr jsize kChunk = 512;
    LocalRef chunk(env, env->NewByteArray(kChunk));
    if (!chunk) return FolderRead::Failed;
    std::size_t total = 0;
    bool read_failed = false;
    while (total + 1 < capacity) {
        const std::size_t want = capacity - 1 - total;
        const jint n = env->CallIntMethod(
            stream.get(), read_stream, static_cast<jbyteArray>(chunk.get()), 0,
            static_cast<jint>(want < static_cast<std::size_t>(kChunk) ? want : kChunk));
        if (failed(env, "InputStream.read")) {
            read_failed = true;
            break;
        }
        if (n <= 0) break;  // end of file
        env->GetByteArrayRegion(static_cast<jbyteArray>(chunk.get()), 0, n,
                                reinterpret_cast<jbyte*>(out + total));
        total += static_cast<std::size_t>(n);
    }
    env->CallVoidMethod(stream.get(), close_stream);
    failed(env, "InputStream.close");
    if (read_failed) return FolderRead::Failed;
    out[total] = '\0';
    *length = total;
    return FolderRead::Ok;
}

}  // namespace eeex::android
