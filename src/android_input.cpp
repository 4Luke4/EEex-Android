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

}  // namespace eeex::android
