// KitVR Quest client: OpenXR session that shows the streamed desktop on a quad layer.
//
// Video path: the server's HEVC stream is decoded by MediaCodec directly into the Surface of an
// XR_KHR_android_surface_swapchain, and that swapchain is submitted as a quad layer. We never
// render video ourselves, so there is no GL draw call and no extra copy.
// A tiny EGL context exists only because OpenXR needs a graphics binding to create a session.

#include <android/log.h>
#include <android/native_window_jni.h>
#include <android_native_app_glue.h>
#include <jni.h>

#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <cstring>
#include <array>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <string>
#include <vector>

#include "body_tracker.h"
#include "desktop_surface.h"
#include "hub/hub.h"
#include "hub/scene.h"
#include "hub/settings.h"
#include "log.h"
#include "session.h"
#include "hand_input.h"
#include "wait_scene.h"

#define CHECK(call)                                                           \
    do {                                                                      \
        XrResult res_ = (call);                                               \
        if (XR_FAILED(res_)) {                                                \
            LOGE("%s failed: %d (line %d)", #call, static_cast<int>(res_), __LINE__); \
            return false;                                                     \
        }                                                                     \
    } while (0)

#define CHECK_BOOL(call)                                                      \
    do {                                                                      \
        if (!(call)) {                                                        \
            LOGE("%s failed (line %d)", #call, __LINE__);                   \
            return false;                                                     \
        }                                                                     \
    } while (0)

namespace {

constexpr float kQuadDistanceM = 2.0f;

// Rotates a vector by a quaternion, so the video quad can be placed along the eye's
// actual view direction instead of assuming the head faces -Z.
XrVector3f rotateVector(const XrQuaternionf& q, const XrVector3f& v) {
    const XrVector3f u{q.x, q.y, q.z};
    const XrVector3f t{2.0f * (u.y * v.z - u.z * v.y),
                       2.0f * (u.z * v.x - u.x * v.z),
                       2.0f * (u.x * v.y - u.y * v.x)};
    return {v.x + q.w * t.x + (u.y * t.z - u.z * t.y),
            v.y + q.w * t.y + (u.z * t.x - u.x * t.z),
            v.z + q.w * t.z + (u.x * t.y - u.y * t.x)};
}
constexpr const char* kDefaultHost = "192.168.1.100";
constexpr const char* kHostFile = "/sdcard/Android/data/com.crystalkitsune.kitvr/files/host.txt";
constexpr const char* kMetaFullBodyExtensionName = "XR_META_body_tracking_full_body";
constexpr uint32_t kMetaFullBodyJointSetValue = 1000274000;
constexpr uint32_t kMetaFullBodyJointCount = 84;
constexpr XrStructureType kMetaFullBodySystemPropertiesType =
    static_cast<XrStructureType>(1000274000);

struct SystemPropertiesFullBodyMETACompat {
    XrStructureType type;
    void* next;
    XrBool32 supportsFullBodyTracking;
};

struct HandActions {
    XrAction pose = XR_NULL_HANDLE;
    XrAction aim = XR_NULL_HANDLE;
    XrAction trigger = XR_NULL_HANDLE;
    XrAction squeeze = XR_NULL_HANDLE;
    XrAction thumbstick = XR_NULL_HANDLE;
    XrAction thumbstickClick = XR_NULL_HANDLE;
    XrAction primary = XR_NULL_HANDLE;
    XrAction secondary = XR_NULL_HANDLE;
    XrAction menu = XR_NULL_HANDLE;
};

struct AppState {
    android_app* app = nullptr;

    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    XrSpace localSpace = XR_NULL_HANDLE;
    XrSpace viewSpace = XR_NULL_HANDLE;
    XrSpace trackingSpace = XR_NULL_HANDLE;
    XrActionSet actionSet = XR_NULL_HANDLE;
    std::array<XrPath, 2> handPaths{XR_NULL_PATH, XR_NULL_PATH};
    std::array<HandActions, 2> handActions{};
    std::array<XrSpace, 2> handSpaces{XR_NULL_HANDLE, XR_NULL_HANDLE};
    std::array<XrSpace, 2> aimSpaces{XR_NULL_HANDLE, XR_NULL_HANDLE};
    bool hasHandActions = false;
    bool hasHandTracking = false;
    PFN_xrCreateHandTrackerEXT createHandTracker = nullptr;
    PFN_xrDestroyHandTrackerEXT destroyHandTracker = nullptr;
    PFN_xrLocateHandJointsEXT locateHandJoints = nullptr;
    std::array<XrHandTrackerEXT, 2> handTrackers{XR_NULL_HANDLE, XR_NULL_HANDLE};
    bool hasBodyTracking = false;
    bool hasMetaFullBodyExtension = false;
    uint32_t bodyJointCount = 0;
    PFN_xrCreateBodyTrackerFB createBodyTracker = nullptr;
    PFN_xrDestroyBodyTrackerFB destroyBodyTracker = nullptr;
    PFN_xrLocateBodyJointsFB locateBodyJoints = nullptr;
    XrBodyTrackerFB bodyTracker = XR_NULL_HANDLE;
    std::array<XrBodyJointLocationFB, kMetaFullBodyJointCount> bodyJoints{};
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    bool sessionBegun = false;
    bool exitRequested = false;

    PFN_xrCreateSwapchainAndroidSurfaceKHR createSurfaceSwapchain = nullptr;
    bool hasFbSurfaceCreate = false;
    bool curvedDesktopRequested = false;
    bool hasCylinderLayer = false;
    bool hasPassthrough = false;
    bool wantsPassthrough = false;
    XrPassthroughFB passthrough = XR_NULL_HANDLE;
    XrPassthroughLayerFB passthroughLayer = XR_NULL_HANDLE;
    PFN_xrCreatePassthroughFB createPassthrough = nullptr;
    PFN_xrDestroyPassthroughFB destroyPassthrough = nullptr;
    PFN_xrCreatePassthroughLayerFB createPassthroughLayer = nullptr;
    PFN_xrDestroyPassthroughLayerFB destroyPassthroughLayer = nullptr;
    bool hubEnabled = false;
    bool hubStreamActive = false;
    bool hubDayCycle = true;
    time_t hubClockMinute = -1;
    float hubDaylight = 1.0f;
    bool theaterMode = false;
    bool hubBackDown = false;
    bool hubReturnPending = false;
    bool hubSuppressHeldInput = false;
    int hubReleaseHand = -1;
    bool hubRayValid = false;
    kitvr::hub::Ray hubRay{};
    kitvr::hub::Vec3 hubOffset{};
    kitvr::hub::Settings hubSettings{};
    XrTime hubLastFrameTime = 0;
    kitvr::hub::ModeManager hubModes{kitvr::hub::Registry::instance()};
    kitvr::hub::Scene hubScene;

    EGLDisplay eglDisplay = EGL_NO_DISPLAY;
    EGLConfig eglConfig = nullptr;
    EGLContext eglContext = EGL_NO_CONTEXT;
    EGLSurface eglSurface = EGL_NO_SURFACE;

    XrSwapchain videoSwapchain = XR_NULL_HANDLE;
    ANativeWindow* videoWindow = nullptr;

    bool haveCfg = false;
    kitvr::StreamConfig cfg;
    uint32_t cfgEpoch = 0;
    uint32_t videoEpoch = 0;

    bool micRequested = false;
    bool waitMusicFaded = false;
    bool headTrackingValid = false;
    uint64_t lastPermCheckUs = 0;
    uint64_t lastViewConfigUs = 0;
    uint64_t lastVideoTryUs = 0;

    kitvr::Session net;
    WaitScene waitScene;
};

// ---------------------------------------------------------------- host lookup

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
    return s.substr(i);
}

std::string stringExtraFromIntent(android_app* app, const char* name) {
    JNIEnv* env = nullptr;
    if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return "";
    jobject activity = app->activity->clazz;
    jclass activityClass = env->GetObjectClass(activity);
    jmethodID getIntent = env->GetMethodID(activityClass, "getIntent", "()Landroid/content/Intent;");
    jobject intent = getIntent ? env->CallObjectMethod(activity, getIntent) : nullptr;
    std::string out;
    if (intent) {
        jclass intentClass = env->GetObjectClass(intent);
        jmethodID getStringExtra = env->GetMethodID(intentClass, "getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;");
        jstring key = env->NewStringUTF(name);
        jstring val = getStringExtra ? static_cast<jstring>(env->CallObjectMethod(intent, getStringExtra, key)) : nullptr;
        if (val) {
            const char* c = env->GetStringUTFChars(val, nullptr);
            if (c) {
                out = c;
                env->ReleaseStringUTFChars(val, c);
            }
            env->DeleteLocalRef(val);
        }
        if (key) env->DeleteLocalRef(key);
        env->DeleteLocalRef(intentClass);
        env->DeleteLocalRef(intent);
    }
    if (activityClass) env->DeleteLocalRef(activityClass);
    if (env->ExceptionCheck()) env->ExceptionClear();
    return trim(out);
}

std::string hostFromIntent(android_app* app) {
    return stringExtraFromIntent(app, "host");
}

std::string pairingKeyFromIntent(android_app* app) {
    return stringExtraFromIntent(app, "pairing_key");
}

std::string hostFromFile() {
    std::ifstream f(kHostFile);
    std::string s;
    if (f) std::getline(f, s);
    return trim(s);
}

std::string resolveHost(android_app* app) {
    std::string h = hostFromIntent(app);
    if (h.empty()) h = hostFromFile();
    if (h.empty()) {
        LOGW("no server host given (intent extra 'host' or %s), using %s", kHostFile, kDefaultHost);
        h = kDefaultHost;
    }
    return h;
}

void fadeWaitingMusic(android_app* app) {
    JNIEnv* env = nullptr;
    if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
    jobject activity = app->activity->clazz;
    jclass activityClass = env->GetObjectClass(activity);
    jmethodID fade = env->GetMethodID(activityClass, "fadeWaitingMusic", "()V");
    if (fade) env->CallVoidMethod(activity, fade);
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(activityClass);
}

void showCurvedDesktopUnavailable(android_app* app) {
    JNIEnv* env = nullptr;
    if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) {
        LOGE("Could not notify the user that curved desktop is unavailable");
        return;
    }
    jclass cls = env->GetObjectClass(app->activity->clazz);
    jmethodID method = cls ? env->GetMethodID(cls, "showCurvedDesktopUnavailable", "()V") : nullptr;
    if (method) env->CallVoidMethod(app->activity->clazz, method);
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
    if (!method) LOGE("Could not find curved desktop notification method");
    if (cls) env->DeleteLocalRef(cls);
}

void callHubAction(android_app* app, const char* name) {
    JNIEnv* env = nullptr;
    if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) {
        LOGE("Cannot attach to invoke Hub action %s", name);
        return;
    }
    jclass cls = env->GetObjectClass(app->activity->clazz);
    jmethodID method = cls ? env->GetMethodID(cls, name, "()V") : nullptr;
    if (method) env->CallVoidMethod(app->activity->clazz, method);
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
    if (!method) LOGE("Missing Hub action %s", name);
    if (cls) env->DeleteLocalRef(cls);
}

void saveHubSettings(android_app* app, const kitvr::hub::Settings& settings) {
    JNIEnv* env = nullptr;
    if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) {
        LOGE("Cannot attach to persist Hub settings");
        return;
    }
    jclass cls = env->GetObjectClass(app->activity->clazz);
    jmethodID method = cls ? env->GetMethodID(cls, "applyHubSettings", "(ZZZI)V") : nullptr;
    if (method) env->CallVoidMethod(app->activity->clazz, method, static_cast<jboolean>(settings.dayCycle),
                                    static_cast<jboolean>(settings.bootDesktop),
                                    static_cast<jboolean>(settings.muted), static_cast<jint>(settings.volume));
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
    if (!method) LOGE("Missing Hub settings persistence method");
    if (cls) env->DeleteLocalRef(cls);
}

// ---------------------------------------------------------------- microphone permission

constexpr const char* kMicPermission = "android.permission.RECORD_AUDIO";

bool hasMicPermission(android_app* app) {
    JNIEnv* env = nullptr;
    if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return false;
    jobject activity = app->activity->clazz;
    jclass cls = env->GetObjectClass(activity);
    jmethodID check = env->GetMethodID(cls, "checkSelfPermission", "(Ljava/lang/String;)I");
    if (!check) return false;
    jstring perm = env->NewStringUTF(kMicPermission);
    jint result = env->CallIntMethod(activity, check, perm);
    env->DeleteLocalRef(perm);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }
    return result == 0;  // PackageManager.PERMISSION_GRANTED
}

void requestMicPermission(android_app* app) {
    JNIEnv* env = nullptr;
    if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
    jobject activity = app->activity->clazz;
    jclass cls = env->GetObjectClass(activity);
    jmethodID request = env->GetMethodID(cls, "requestPermissions", "([Ljava/lang/String;I)V");
    if (!request) return;
    jclass stringClass = env->FindClass("java/lang/String");
    jobjectArray perms = env->NewObjectArray(1, stringClass, env->NewStringUTF(kMicPermission));
    env->CallVoidMethod(activity, request, perms, 1);
    if (env->ExceptionCheck()) env->ExceptionClear();
    LOGI("requested microphone permission");
}

// ---------------------------------------------------------------- OpenXR setup

bool initLoader(AppState& S) {
    PFN_xrInitializeLoaderKHR initializeLoader = nullptr;
    CHECK(xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR",
                                reinterpret_cast<PFN_xrVoidFunction*>(&initializeLoader)));
    XrLoaderInitInfoAndroidKHR li{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    li.applicationVM = S.app->activity->vm;
    li.applicationContext = S.app->activity->clazz;
    CHECK(initializeLoader(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&li)));
    return true;
}

bool createInstance(AppState& S) {
    uint32_t n = 0;
    CHECK(xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr));
    std::vector<XrExtensionProperties> props(n, XrExtensionProperties{XR_TYPE_EXTENSION_PROPERTIES});
    CHECK(xrEnumerateInstanceExtensionProperties(nullptr, n, &n, props.data()));
    auto has = [&](const char* name) {
        for (const auto& p : props) {
            if (std::strcmp(p.extensionName, name) == 0) return true;
        }
        return false;
    };

    std::vector<const char*> exts;
    for (const char* required : {XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME,
                                 XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
                                 XR_KHR_ANDROID_SURFACE_SWAPCHAIN_EXTENSION_NAME}) {
        if (!has(required)) {
            LOGE("required OpenXR extension missing: %s", required);
            return false;
        }
        exts.push_back(required);
    }
    if (has(XR_FB_ANDROID_SURFACE_SWAPCHAIN_CREATE_EXTENSION_NAME)) {
        exts.push_back(XR_FB_ANDROID_SURFACE_SWAPCHAIN_CREATE_EXTENSION_NAME);
        S.hasFbSurfaceCreate = true;
    }
    if ((S.curvedDesktopRequested || S.hubEnabled) && has(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME)) {
        exts.push_back(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
        S.hasCylinderLayer = true;
    }
    if (S.hubEnabled && has(XR_FB_PASSTHROUGH_EXTENSION_NAME)) {
        exts.push_back(XR_FB_PASSTHROUGH_EXTENSION_NAME);
        S.hasPassthrough = true;
    }
    const bool handTrackingAvailable = has(XR_EXT_HAND_TRACKING_EXTENSION_NAME);
    S.hasHandTracking = handTrackingAvailable;
    if (handTrackingAvailable) exts.push_back(XR_EXT_HAND_TRACKING_EXTENSION_NAME);
    const bool bodyTrackingAvailable = has(XR_FB_BODY_TRACKING_EXTENSION_NAME);
    if (bodyTrackingAvailable) exts.push_back(XR_FB_BODY_TRACKING_EXTENSION_NAME);
    else LOGI("body tracking is not available on this OpenXR runtime");
    S.hasMetaFullBodyExtension = bodyTrackingAvailable && has(kMetaFullBodyExtensionName);
    if (S.hasMetaFullBodyExtension) exts.push_back(kMetaFullBodyExtensionName);

    XrInstanceCreateInfoAndroidKHR androidInfo{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    androidInfo.applicationVM = S.app->activity->vm;
    androidInfo.applicationActivity = S.app->activity->clazz;

    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    ci.next = &androidInfo;
    std::strncpy(ci.applicationInfo.applicationName, "KitVR", XR_MAX_APPLICATION_NAME_SIZE - 1);
    ci.applicationInfo.applicationVersion = 1;
    std::strncpy(ci.applicationInfo.engineName, "KitVR", XR_MAX_ENGINE_NAME_SIZE - 1);
    ci.applicationInfo.engineVersion = 1;
    ci.applicationInfo.apiVersion = XR_CURRENT_API_VERSION;
    ci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ci.enabledExtensionNames = exts.data();
    CHECK(xrCreateInstance(&ci, &S.instance));

    if (handTrackingAvailable) {
        if (XR_FAILED(xrGetInstanceProcAddr(S.instance, "xrCreateHandTrackerEXT",
                                            reinterpret_cast<PFN_xrVoidFunction*>(&S.createHandTracker))) ||
            XR_FAILED(xrGetInstanceProcAddr(S.instance, "xrDestroyHandTrackerEXT",
                                            reinterpret_cast<PFN_xrVoidFunction*>(&S.destroyHandTracker))) ||
            XR_FAILED(xrGetInstanceProcAddr(S.instance, "xrLocateHandJointsEXT",
                                            reinterpret_cast<PFN_xrVoidFunction*>(&S.locateHandJoints)))) {
            S.hasHandTracking = false;
            LOGW("hand tracking extension functions unavailable");
        } else {
            S.hasHandTracking = true;
        }
    }

    if (handTrackingAvailable) {
        if (!S.hasHandTracking) {
            LOGW("hand tracking will use controller inputs when available");
        }
    }

    if (bodyTrackingAvailable) {
        const XrResult createResult = xrGetInstanceProcAddr(
            S.instance, "xrCreateBodyTrackerFB",
            reinterpret_cast<PFN_xrVoidFunction*>(&S.createBodyTracker));
        const XrResult destroyResult = xrGetInstanceProcAddr(
            S.instance, "xrDestroyBodyTrackerFB",
            reinterpret_cast<PFN_xrVoidFunction*>(&S.destroyBodyTracker));
        const XrResult locateResult = xrGetInstanceProcAddr(
            S.instance, "xrLocateBodyJointsFB",
            reinterpret_cast<PFN_xrVoidFunction*>(&S.locateBodyJoints));
        S.hasBodyTracking = XR_SUCCEEDED(createResult) && XR_SUCCEEDED(destroyResult) &&
                            XR_SUCCEEDED(locateResult);
        if (!S.hasBodyTracking) {
            S.createBodyTracker = nullptr;
            S.destroyBodyTracker = nullptr;
            S.locateBodyJoints = nullptr;
            LOGW("body tracking extension functions unavailable");
        }
    }

    XrSystemGetInfo si{XR_TYPE_SYSTEM_GET_INFO};
    si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    CHECK(xrGetSystem(S.instance, &si, &S.systemId));
    if (S.hasPassthrough) {
        XrSystemPassthroughPropertiesFB passthroughProperties{XR_TYPE_SYSTEM_PASSTHROUGH_PROPERTIES_FB};
        XrSystemProperties systemProperties{XR_TYPE_SYSTEM_PROPERTIES};
        systemProperties.next = &passthroughProperties;
        if (XR_FAILED(xrGetSystemProperties(S.instance, S.systemId, &systemProperties)) ||
            !passthroughProperties.supportsPassthrough ||
            XR_FAILED(xrGetInstanceProcAddr(S.instance, "xrCreatePassthroughFB",
                      reinterpret_cast<PFN_xrVoidFunction*>(&S.createPassthrough))) ||
            XR_FAILED(xrGetInstanceProcAddr(S.instance, "xrDestroyPassthroughFB",
                      reinterpret_cast<PFN_xrVoidFunction*>(&S.destroyPassthrough))) ||
            XR_FAILED(xrGetInstanceProcAddr(S.instance, "xrCreatePassthroughLayerFB",
                      reinterpret_cast<PFN_xrVoidFunction*>(&S.createPassthroughLayer))) ||
            XR_FAILED(xrGetInstanceProcAddr(S.instance, "xrDestroyPassthroughLayerFB",
                      reinterpret_cast<PFN_xrVoidFunction*>(&S.destroyPassthroughLayer)))) {
            S.hasPassthrough = false;
            LOGW("Passthrough is not available on this headset");
        }
    }

    CHECK(xrGetInstanceProcAddr(S.instance, "xrCreateSwapchainAndroidSurfaceKHR",
                                reinterpret_cast<PFN_xrVoidFunction*>(&S.createSurfaceSwapchain)));
    return true;
}

bool initEgl(AppState& S) {
    S.eglDisplay = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (S.eglDisplay == EGL_NO_DISPLAY || !eglInitialize(S.eglDisplay, nullptr, nullptr)) {
        LOGE("eglInitialize failed");
        return false;
    }
    const EGLint cfgAttrs[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                               EGL_DEPTH_SIZE, 0, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
                               EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
    EGLint num = 0;
    if (!eglChooseConfig(S.eglDisplay, cfgAttrs, &S.eglConfig, 1, &num) || num < 1) {
        LOGE("no suitable EGL config");
        return false;
    }
    const EGLint ctxAttrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    S.eglContext = eglCreateContext(S.eglDisplay, S.eglConfig, EGL_NO_CONTEXT, ctxAttrs);
    const EGLint pbAttrs[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    S.eglSurface = eglCreatePbufferSurface(S.eglDisplay, S.eglConfig, pbAttrs);
    if (S.eglContext == EGL_NO_CONTEXT || S.eglSurface == EGL_NO_SURFACE ||
        !eglMakeCurrent(S.eglDisplay, S.eglSurface, S.eglSurface, S.eglContext)) {
        LOGE("EGL context setup failed");
        return false;
    }
    return true;
}

bool createSession(AppState& S) {
    PFN_xrGetOpenGLESGraphicsRequirementsKHR getReq = nullptr;
    CHECK(xrGetInstanceProcAddr(S.instance, "xrGetOpenGLESGraphicsRequirementsKHR",
                                reinterpret_cast<PFN_xrVoidFunction*>(&getReq)));
    XrGraphicsRequirementsOpenGLESKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    CHECK(getReq(S.instance, S.systemId, &req));

    XrGraphicsBindingOpenGLESAndroidKHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    binding.display = S.eglDisplay;
    binding.config = S.eglConfig;
    binding.context = S.eglContext;

    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &binding;
    sci.systemId = S.systemId;
    CHECK(xrCreateSession(S.instance, &sci, &S.session));

    XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rs.poseInReferenceSpace.orientation.w = 1.0f;
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    CHECK(xrCreateReferenceSpace(S.session, &rs, &S.localSpace));
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    CHECK(xrCreateReferenceSpace(S.session, &rs, &S.viewSpace));
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
    XrResult stageResult = xrCreateReferenceSpace(S.session, &rs, &S.trackingSpace);
    if (stageResult == XR_ERROR_REFERENCE_SPACE_UNSUPPORTED) {
        LOGW("Stage space unavailable; tracking will use the eye-level local space");
        S.trackingSpace = S.localSpace;
    } else if (XR_FAILED(stageResult)) {
        LOGE("Could not create stage tracking space: %d", static_cast<int>(stageResult));
        return false;
    } else {
        LOGI("Tracking uses floor-relative stage space");
    }
    return true;
}

bool createBodyTracker(AppState& S) {
    if (!S.hasBodyTracking) return true;

    XrSystemBodyTrackingPropertiesFB bodyProperties{XR_TYPE_SYSTEM_BODY_TRACKING_PROPERTIES_FB};
    SystemPropertiesFullBodyMETACompat fullBodyProperties{};
    if (S.hasMetaFullBodyExtension) {
        fullBodyProperties.type = kMetaFullBodySystemPropertiesType;
        bodyProperties.next = &fullBodyProperties;
    }
    XrSystemProperties systemProperties{XR_TYPE_SYSTEM_PROPERTIES};
    systemProperties.next = &bodyProperties;
    if (XR_FAILED(xrGetSystemProperties(S.instance, S.systemId, &systemProperties)) ||
        !bodyProperties.supportsBodyTracking) {
        S.hasBodyTracking = false;
        LOGW("body tracking is not supported by this headset");
        return true;
    }

    const auto mode = kitvr::createBodyTrackerWithFallback(
        S.hasMetaFullBodyExtension && fullBodyProperties.supportsFullBodyTracking,
        [&](bool fullBody) {
            XrBodyTrackerCreateInfoFB info{XR_TYPE_BODY_TRACKER_CREATE_INFO_FB};
            info.bodyJointSet = fullBody ? static_cast<XrBodyJointSetFB>(kMetaFullBodyJointSetValue)
                                         : XR_BODY_JOINT_SET_DEFAULT_FB;
            XrBodyTrackerFB tracker = XR_NULL_HANDLE;
            const XrResult result = S.createBodyTracker(S.session, &info, &tracker);
            if (XR_FAILED(result)) {
                LOGW("could not create %s body tracker: %d",
                     fullBody ? "full" : "upper", static_cast<int>(result));
                return false;
            }
            S.bodyTracker = tracker;
            return true;
        });
    if (mode == kitvr::BodyTrackerMode::Unavailable) {
        S.bodyJointCount = 0;
        S.hasBodyTracking = false;
        LOGW("continuing without body tracking");
        return true;
    }
    S.bodyJointCount = mode == kitvr::BodyTrackerMode::FullBody
                           ? kMetaFullBodyJointCount : XR_BODY_JOINT_COUNT_FB;
    LOGI("body tracking enabled with %u joints", S.bodyJointCount);
    return true;
}

bool createHandTrackers(AppState& S) {
    if (!S.hasHandTracking) return true;
    for (size_t i = 0; i < S.handTrackers.size(); ++i) {
        XrHandTrackerCreateInfoEXT info{XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
        info.hand = i == 0 ? XR_HAND_LEFT_EXT : XR_HAND_RIGHT_EXT;
        info.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
        if (XR_FAILED(S.createHandTracker(S.session, &info, &S.handTrackers[i]))) {
            LOGW("could not create hand tracker %u; controller inputs remain available",
                 static_cast<unsigned>(i));
            for (XrHandTrackerEXT& tracker : S.handTrackers) {
                if (tracker != XR_NULL_HANDLE) S.destroyHandTracker(tracker);
                tracker = XR_NULL_HANDLE;
            }
            S.hasHandTracking = false;
            return true;
        }
    }
    LOGI("OpenXR hand tracking enabled");
    return true;
}

bool createHandAction(AppState& S, size_t handIndex, const char* actionName,
                      const char* localizedName,
                      XrActionType type, XrAction& action) {
    XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
    std::strncpy(info.actionName, actionName, XR_MAX_ACTION_NAME_SIZE - 1);
    std::string handLocalizedName = std::string(handIndex == 0 ? "Left " : "Right ") + localizedName;
    std::strncpy(info.localizedActionName, handLocalizedName.c_str(),
                 XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
    info.actionType = type;
    info.countSubactionPaths = 1;
    info.subactionPaths = &S.handPaths[handIndex];
    CHECK(xrCreateAction(S.actionSet, &info, &action));
    return true;
}

bool addBinding(AppState& S, XrAction action, const char* path,
                std::vector<XrActionSuggestedBinding>& bindings) {
    XrPath xrPath = XR_NULL_PATH;
    CHECK(xrStringToPath(S.instance, path, &xrPath));
    bindings.push_back({action, xrPath});
    return true;
}

bool createActions(AppState& S) {
    XrActionSetCreateInfo setInfo{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strncpy(setInfo.actionSetName, "kitvr_controls", XR_MAX_ACTION_SET_NAME_SIZE - 1);
    std::strncpy(setInfo.localizedActionSetName, "KitVR Controls",
                 XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE - 1);
    CHECK(xrCreateActionSet(S.instance, &setInfo, &S.actionSet));
    CHECK(xrStringToPath(S.instance, "/user/hand/left", &S.handPaths[0]));
    CHECK(xrStringToPath(S.instance, "/user/hand/right", &S.handPaths[1]));

    std::vector<XrActionSuggestedBinding> bindings;
    for (size_t i = 0; i < S.handActions.size(); ++i) {
        const char* hand = i == 0 ? "left" : "right";
        const char* base = i == 0 ? "/user/hand/left" : "/user/hand/right";
        auto& actions = S.handActions[i];
        std::string actionName = std::string(hand) + "_grip_pose";
        CHECK_BOOL(createHandAction(S, i, actionName.c_str(), "Grip pose",
                              XR_ACTION_TYPE_POSE_INPUT, actions.pose));
        actionName = std::string(hand) + "_aim_pose";
        CHECK_BOOL(createHandAction(S, i, actionName.c_str(), "Aim pose",
                              XR_ACTION_TYPE_POSE_INPUT, actions.aim));
        actionName = std::string(hand) + "_trigger_value";
        CHECK_BOOL(createHandAction(S, i, actionName.c_str(), "Trigger",
                              XR_ACTION_TYPE_FLOAT_INPUT, actions.trigger));
        actionName = std::string(hand) + "_squeeze";
        CHECK_BOOL(createHandAction(S, i, actionName.c_str(), "Grip",
                              XR_ACTION_TYPE_FLOAT_INPUT, actions.squeeze));
        actionName = std::string(hand) + "_thumbstick";
        CHECK_BOOL(createHandAction(S, i, actionName.c_str(), "Thumbstick",
                              XR_ACTION_TYPE_VECTOR2F_INPUT, actions.thumbstick));
        actionName = std::string(hand) + "_thumbstick_click";
        CHECK_BOOL(createHandAction(S, i, actionName.c_str(), "Thumbstick click",
                              XR_ACTION_TYPE_BOOLEAN_INPUT, actions.thumbstickClick));
        actionName = std::string(hand) + "_primary";
        CHECK_BOOL(createHandAction(S, i, actionName.c_str(), "Primary button",
                              XR_ACTION_TYPE_BOOLEAN_INPUT, actions.primary));
        actionName = std::string(hand) + "_secondary";
        CHECK_BOOL(createHandAction(S, i, actionName.c_str(), "Secondary button",
                              XR_ACTION_TYPE_BOOLEAN_INPUT, actions.secondary));
        actionName = std::string(hand) + "_menu";
        CHECK_BOOL(createHandAction(S, i, actionName.c_str(), "Menu button",
                              XR_ACTION_TYPE_BOOLEAN_INPUT, actions.menu));

        CHECK_BOOL(addBinding(S, actions.pose, (std::string(base) + "/input/grip/pose").c_str(), bindings));
        CHECK_BOOL(addBinding(S, actions.aim, (std::string(base) + "/input/aim/pose").c_str(), bindings));
        CHECK_BOOL(addBinding(S, actions.trigger, (std::string(base) + "/input/trigger/value").c_str(), bindings));
        CHECK_BOOL(addBinding(S, actions.squeeze, (std::string(base) + "/input/squeeze/value").c_str(), bindings));
        CHECK_BOOL(addBinding(S, actions.thumbstick, (std::string(base) + "/input/thumbstick").c_str(), bindings));
        CHECK_BOOL(addBinding(S, actions.thumbstickClick, (std::string(base) + "/input/thumbstick/click").c_str(), bindings));
        const char* primary = i == 0 ? "/input/x/click" : "/input/a/click";
        const char* secondary = i == 0 ? "/input/y/click" : "/input/b/click";
        CHECK_BOOL(addBinding(S, actions.primary, (std::string(base) + primary).c_str(), bindings));
        CHECK_BOOL(addBinding(S, actions.secondary, (std::string(base) + secondary).c_str(), bindings));
        if (i == 0) {
            CHECK_BOOL(addBinding(S, actions.menu, (std::string(base) + "/input/menu/click").c_str(), bindings));
        }
    }

    XrPath profile = XR_NULL_PATH;
    CHECK(xrStringToPath(S.instance, "/interaction_profiles/oculus/touch_controller", &profile));
    XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggested.interactionProfile = profile;
    suggested.countSuggestedBindings = static_cast<uint32_t>(bindings.size());
    suggested.suggestedBindings = bindings.data();
    CHECK(xrSuggestInteractionProfileBindings(S.instance, &suggested));

    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets = 1;
    attach.actionSets = &S.actionSet;
    CHECK(xrAttachSessionActionSets(S.session, &attach));

    for (size_t i = 0; i < S.handActions.size(); ++i) {
        XrActionSpaceCreateInfo spaceInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        spaceInfo.action = S.handActions[i].pose;
        spaceInfo.subactionPath = S.handPaths[i];
        spaceInfo.poseInActionSpace.orientation.w = 1.0f;
        CHECK(xrCreateActionSpace(S.session, &spaceInfo, &S.handSpaces[i]));
        spaceInfo.action = S.handActions[i].aim;
        CHECK(xrCreateActionSpace(S.session, &spaceInfo, &S.aimSpaces[i]));
    }
    S.hasHandActions = true;
    return true;
}

bool actionBoolean(AppState& S, XrAction action, XrPath hand) {
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = action;
    info.subactionPath = hand;
    XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
    return XR_SUCCEEDED(xrGetActionStateBoolean(S.session, &info, &state)) &&
           state.isActive && state.currentState;
}

kitvr::TrackingHand readControllerHand(AppState& S, size_t index, XrTime displayTime, XrSpace baseSpace) {
    kitvr::TrackingHand hand{};
    const XrPath path = S.handPaths[index];
    const auto& actions = S.handActions[index];

    XrActionStateGetInfo getInfo{XR_TYPE_ACTION_STATE_GET_INFO};
    getInfo.action = actions.pose;
    getInfo.subactionPath = path;
    XrActionStatePose poseState{XR_TYPE_ACTION_STATE_POSE};
    if (XR_SUCCEEDED(xrGetActionStatePose(S.session, &getInfo, &poseState)) && poseState.isActive) {
        XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
        const XrSpaceLocationFlags required = XR_SPACE_LOCATION_POSITION_VALID_BIT |
                                              XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        if (XR_SUCCEEDED(xrLocateSpace(S.handSpaces[index], baseSpace, displayTime, &location)) &&
            (location.locationFlags & required) == required) {
            hand.active = true;
            hand.pose[0] = location.pose.position.x;
            hand.pose[1] = location.pose.position.y;
            hand.pose[2] = location.pose.position.z;
            hand.pose[3] = location.pose.orientation.x;
            hand.pose[4] = location.pose.orientation.y;
            hand.pose[5] = location.pose.orientation.z;
            hand.pose[6] = location.pose.orientation.w;
        }
    }
    if (hand.active) {
        getInfo.action = actions.aim;
        XrActionStatePose aimState{XR_TYPE_ACTION_STATE_POSE};
        XrSpaceLocation relativeAim{XR_TYPE_SPACE_LOCATION};
        const XrSpaceLocationFlags required = XR_SPACE_LOCATION_POSITION_VALID_BIT |
                                              XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        if (XR_SUCCEEDED(xrGetActionStatePose(S.session, &getInfo, &aimState)) && aimState.isActive &&
            XR_SUCCEEDED(xrLocateSpace(S.aimSpaces[index], S.handSpaces[index], displayTime, &relativeAim)) &&
            (relativeAim.locationFlags & required) == required) {
            hand.aimActive = true;
            hand.aimOffset[0] = relativeAim.pose.position.x;
            hand.aimOffset[1] = relativeAim.pose.position.y;
            hand.aimOffset[2] = relativeAim.pose.position.z;
            hand.aimOffset[3] = relativeAim.pose.orientation.x;
            hand.aimOffset[4] = relativeAim.pose.orientation.y;
            hand.aimOffset[5] = relativeAim.pose.orientation.z;
            hand.aimOffset[6] = relativeAim.pose.orientation.w;
        }
    }

    XrActionStateFloat floatState{XR_TYPE_ACTION_STATE_FLOAT};
    getInfo.action = actions.trigger;
    if (XR_SUCCEEDED(xrGetActionStateFloat(S.session, &getInfo, &floatState)) && floatState.isActive) {
        hand.trigger = std::clamp(floatState.currentState, 0.0f, 1.0f);
    }
    getInfo.action = actions.squeeze;
    if (XR_SUCCEEDED(xrGetActionStateFloat(S.session, &getInfo, &floatState)) && floatState.isActive) {
        hand.grip = std::clamp(floatState.currentState, 0.0f, 1.0f);
    }
    XrActionStateVector2f vectorState{XR_TYPE_ACTION_STATE_VECTOR2F};
    getInfo.action = actions.thumbstick;
    if (XR_SUCCEEDED(xrGetActionStateVector2f(S.session, &getInfo, &vectorState)) && vectorState.isActive) {
        hand.stickX = vectorState.currentState.x;
        hand.stickY = vectorState.currentState.y;
    }
    if (hand.trigger > 0.5f) hand.buttons |= 1u << 0;
    if (hand.grip > 0.5f) hand.buttons |= 1u << 1;
    if (actionBoolean(S, actions.primary, path)) hand.buttons |= 1u << 2;
    if (actionBoolean(S, actions.secondary, path)) hand.buttons |= 1u << 3;
    if (actionBoolean(S, actions.menu, path)) hand.buttons |= 1u << 4;
    if (actionBoolean(S, actions.thumbstickClick, path)) hand.buttons |= 1u << 5;

    return hand;
}

kitvr::TrackingHand readTrackedHand(AppState& S, size_t index, XrTime displayTime, XrSpace baseSpace) {
    kitvr::TrackingHand hand{};
    if (S.hasHandTracking && S.handTrackers[index] != XR_NULL_HANDLE) {
        std::array<XrHandJointLocationEXT, XR_HAND_JOINT_COUNT_EXT> joints{};
        XrHandJointLocationsEXT locations{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
        locations.jointCount = static_cast<uint32_t>(joints.size());
        locations.jointLocations = joints.data();
        XrHandJointsLocateInfoEXT locate{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
        locate.baseSpace = baseSpace;
        locate.time = displayTime;
        if (XR_SUCCEEDED(S.locateHandJoints(S.handTrackers[index], &locate, &locations)) &&
            locations.isActive) {
            constexpr XrHandJointEXT sourceJoints[] = {
                XR_HAND_JOINT_PALM_EXT, XR_HAND_JOINT_THUMB_TIP_EXT,
                XR_HAND_JOINT_INDEX_TIP_EXT, XR_HAND_JOINT_MIDDLE_TIP_EXT,
                XR_HAND_JOINT_RING_TIP_EXT, XR_HAND_JOINT_LITTLE_TIP_EXT,
            };
            static_assert(std::size(sourceJoints) == kitvr::HandJointCount);
            std::array<kitvr::HandJoint, kitvr::HandJointCount> sample{};
            for (size_t i = 0; i < sample.size(); ++i) {
                const auto& joint = joints[sourceJoints[i]];
                sample[i].positionValid = (joint.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0;
                sample[i].orientationValid = (joint.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0;
                sample[i].position = {joint.pose.position.x, joint.pose.position.y, joint.pose.position.z};
                sample[i].orientation = {joint.pose.orientation.x, joint.pose.orientation.y,
                                         joint.pose.orientation.z, joint.pose.orientation.w};
            }
            hand = kitvr::trackedHandFromJoints(sample);
        }
    }
    return hand;
}

bool readBodyTracking(AppState& S, XrTime displayTime, float joints[kitvr::kBodyTrackingJointCount][7],
                      uint16_t& activeMask) {
    activeMask = 0;
    if (!S.hasBodyTracking || S.bodyTracker == XR_NULL_HANDLE || S.bodyJointCount == 0) return false;

    XrBodyJointsLocateInfoFB locate{XR_TYPE_BODY_JOINTS_LOCATE_INFO_FB};
    locate.baseSpace = S.trackingSpace;
    locate.time = displayTime;
    XrBodyJointLocationsFB locations{XR_TYPE_BODY_JOINT_LOCATIONS_FB};
    locations.jointCount = S.bodyJointCount;
    locations.jointLocations = S.bodyJoints.data();
    if (XR_FAILED(S.locateBodyJoints(S.bodyTracker, &locate, &locations)) || !locations.isActive) {
        return false;
    }

    constexpr uint32_t sourceJoints[kitvr::kBodyTrackingJointCount] = {
        XR_BODY_JOINT_HIPS_FB,
        XR_BODY_JOINT_CHEST_FB,
        71,  // XR_FULL_BODY_JOINT_LEFT_LOWER_LEG_META
        78,  // XR_FULL_BODY_JOINT_RIGHT_LOWER_LEG_META
        73,  // XR_FULL_BODY_JOINT_LEFT_FOOT_ANKLE_META
        80,  // XR_FULL_BODY_JOINT_RIGHT_FOOT_ANKLE_META
    };
    const XrSpaceLocationFlags required = XR_SPACE_LOCATION_POSITION_VALID_BIT |
                                          XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    for (size_t i = 0; i < kitvr::kBodyTrackingJointCount; ++i) {
        const uint32_t source = sourceJoints[i];
        if (source >= locations.jointCount) continue;
        const auto& location = locations.jointLocations[source];
        if ((location.locationFlags & required) != required) continue;
        const float values[7] = {
            location.pose.position.x, location.pose.position.y, location.pose.position.z,
            location.pose.orientation.x, location.pose.orientation.y,
            location.pose.orientation.z, location.pose.orientation.w,
        };
        bool finite = true;
        for (size_t j = 0; j < 7; ++j) finite &= std::isfinite(values[j]);
        const float norm = std::sqrt(values[3] * values[3] + values[4] * values[4] +
                                     values[5] * values[5] + values[6] * values[6]);
        if (!finite || norm <= 1e-6f) continue;
        for (size_t j = 0; j < 3; ++j) joints[i][j] = values[j];
        for (size_t j = 3; j < 7; ++j) joints[i][j] = values[j] / norm;
        activeMask |= static_cast<uint16_t>(1u << i);
    }
    return activeMask != 0;
}

// ---------------------------------------------------------------- video lifecycle

bool setupVideo(AppState& S) {
    XrSwapchainCreateInfo sc{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    sc.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    sc.width = S.cfg.width;
    sc.height = S.cfg.height;
    // format, sampleCount, faceCount, arraySize and mipCount must stay 0 for surface swapchains.

    XrAndroidSurfaceSwapchainCreateInfoFB fb{XR_TYPE_ANDROID_SURFACE_SWAPCHAIN_CREATE_INFO_FB};
    fb.createFlags = 0;
    if (S.hasFbSurfaceCreate) sc.next = &fb;

    jobject surface = nullptr;
    CHECK(S.createSurfaceSwapchain(S.session, &sc, &S.videoSwapchain, &surface));

    JNIEnv* env = nullptr;
    if (S.app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) {
        LOGE("cannot attach thread to obtain video surface");
        xrDestroySwapchain(S.videoSwapchain);
        S.videoSwapchain = XR_NULL_HANDLE;
        return false;
    }
    S.videoWindow = ANativeWindow_fromSurface(env, surface);
    if (surface && env->GetObjectRefType(surface) == JNILocalRefType) env->DeleteLocalRef(surface);
    if (!S.videoWindow) {
        LOGE("ANativeWindow_fromSurface failed");
        xrDestroySwapchain(S.videoSwapchain);
        S.videoSwapchain = XR_NULL_HANDLE;
        return false;
    }
    if (!S.net.startMedia(S.cfg, S.videoWindow)) {
        ANativeWindow_release(S.videoWindow);
        S.videoWindow = nullptr;
        xrDestroySwapchain(S.videoSwapchain);
        S.videoSwapchain = XR_NULL_HANDLE;
        return false;
    }
    LOGI("video ready: %ux%u", S.cfg.width, S.cfg.height);
    return true;
}

// Must run before xrEndSession: nothing may write to the surface once the session stops.
void teardownVideo(AppState& S) {
    S.net.stopMedia();
    S.headTrackingValid = false;
    if (S.videoSwapchain != XR_NULL_HANDLE) {
        xrDestroySwapchain(S.videoSwapchain);
        S.videoSwapchain = XR_NULL_HANDLE;
    }
    if (S.videoWindow) {
        ANativeWindow_release(S.videoWindow);
        S.videoWindow = nullptr;
    }
}

void destroyPassthrough(AppState& S) {
    if (S.passthroughLayer != XR_NULL_HANDLE) {
        const XrResult result = S.destroyPassthroughLayer(S.passthroughLayer);
        if (XR_FAILED(result)) LOGW("Cannot destroy passthrough layer: %d", static_cast<int>(result));
        S.passthroughLayer = XR_NULL_HANDLE;
    }
    if (S.passthrough != XR_NULL_HANDLE) {
        const XrResult result = S.destroyPassthrough(S.passthrough);
        if (XR_FAILED(result)) LOGW("Cannot destroy passthrough: %d", static_cast<int>(result));
        S.passthrough = XR_NULL_HANDLE;
    }
}

bool startPassthrough(AppState& S) {
    if (!S.hasPassthrough) return false;
    if (S.passthroughLayer != XR_NULL_HANDLE) return true;
    XrPassthroughCreateInfoFB info{XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
    info.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
    XrResult result = S.createPassthrough(S.session, &info, &S.passthrough);
    if (XR_FAILED(result)) {
        LOGW("Cannot start passthrough: %d", static_cast<int>(result));
        return false;
    }
    XrPassthroughLayerCreateInfoFB layerInfo{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
    layerInfo.passthrough = S.passthrough;
    layerInfo.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
    layerInfo.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB;
    result = S.createPassthroughLayer(S.session, &layerInfo, &S.passthroughLayer);
    if (XR_FAILED(result)) {
        LOGW("Cannot create passthrough layer: %d", static_cast<int>(result));
        destroyPassthrough(S);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- events and frames

const char* sessionStateName(XrSessionState state) {
    switch (state) {
        case XR_SESSION_STATE_IDLE: return "IDLE";
        case XR_SESSION_STATE_READY: return "READY";
        case XR_SESSION_STATE_SYNCHRONIZED: return "SYNCHRONIZED";
        case XR_SESSION_STATE_VISIBLE: return "VISIBLE";
        case XR_SESSION_STATE_FOCUSED: return "FOCUSED";
        case XR_SESSION_STATE_STOPPING: return "STOPPING";
        case XR_SESSION_STATE_LOSS_PENDING: return "LOSS_PENDING";
        case XR_SESSION_STATE_EXITING: return "EXITING";
        default: return "UNKNOWN";
    }
}

void onSessionState(AppState& S, XrSessionState newState) {
    S.state = newState;
    LOGI("OpenXR session state: %s (%d)", sessionStateName(newState),
         static_cast<int>(newState));
    switch (newState) {
        case XR_SESSION_STATE_READY: {
            XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
            bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            const XrResult result = xrBeginSession(S.session, &bi);
            if (XR_SUCCEEDED(result)) {
                S.sessionBegun = true;
                LOGI("OpenXR session begun; waiting for visible headset frames");
            } else {
                LOGE("xrBeginSession failed: %d", static_cast<int>(result));
            }
            break;
        }
        case XR_SESSION_STATE_STOPPING:
            teardownVideo(S);
            destroyPassthrough(S);
            xrEndSession(S.session);
            S.sessionBegun = false;
            break;
        case XR_SESSION_STATE_EXITING:
        case XR_SESSION_STATE_LOSS_PENDING:
            S.exitRequested = true;
            break;
        default:
            break;
    }
}

void pollXrEvents(AppState& S) {
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(S.instance, &ev) == XR_SUCCESS) {
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            onSessionState(S, reinterpret_cast<XrEventDataSessionStateChanged*>(&ev)->state);
        } else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
            S.exitRequested = true;
        }
        ev = XrEventDataBuffer{XR_TYPE_EVENT_DATA_BUFFER};
    }
}

void maintainVideo(AppState& S) {
    if (S.hubEnabled && !S.hubStreamActive) {
        if (S.videoSwapchain != XR_NULL_HANDLE || S.net.mediaRunning()) teardownVideo(S);
        S.haveCfg = false;
        S.lastVideoTryUs = 0;
        return;
    }
    const uint32_t epoch = S.net.controlEpoch();
    if (!S.net.controlReady() ||
        (S.videoSwapchain != XR_NULL_HANDLE && S.videoEpoch != epoch)) {
        if (S.videoSwapchain != XR_NULL_HANDLE) teardownVideo(S);
        S.haveCfg = false;
        S.lastVideoTryUs = 0;
        return;
    }

    if (S.haveCfg && S.cfgEpoch != epoch) S.haveCfg = false;
    kitvr::StreamConfig c;
    uint32_t cfgEpoch = 0;
    if (S.net.takeConfig(c, cfgEpoch)) {
        if (!S.net.controlReady() || cfgEpoch != S.net.controlEpoch()) return;
        bool changed = !S.haveCfg || c.codec != S.cfg.codec || c.width != S.cfg.width ||
                       c.height != S.cfg.height || c.fps != S.cfg.fps ||
                       c.stereoSbs != S.cfg.stereoSbs;
        if (changed) {
            if (S.videoSwapchain != XR_NULL_HANDLE) {
                teardownVideo(S);
                S.haveCfg = false;
                S.lastVideoTryUs = 0;
                return;
            }
            S.cfg = c;
            S.haveCfg = true;
            S.lastVideoTryUs = 0;
        }
        S.cfgEpoch = cfgEpoch;
    }
    bool visible = S.state == XR_SESSION_STATE_VISIBLE || S.state == XR_SESSION_STATE_FOCUSED;
    if (S.sessionBegun && visible && S.haveCfg && S.net.controlReady() &&
        S.cfgEpoch == S.net.controlEpoch() && S.videoSwapchain == XR_NULL_HANDLE) {
        const uint64_t now = kitvr::nowUs();
        if (S.lastVideoTryUs == 0 || now - S.lastVideoTryUs >= 1000000) {
            S.lastVideoTryUs = now;
            if (!setupVideo(S)) {
                LOGW("video setup failed; retrying");
            } else {
                S.videoEpoch = S.cfgEpoch;
                if (!S.net.controlReady() || S.videoEpoch != S.net.controlEpoch()) {
                    teardownVideo(S);
                    S.haveCfg = false;
                }
            }
        }
    }
}

void maintainAudio(AppState& S) {
    S.net.tick();
    if (!S.net.mediaRunning() || !S.net.wantsMic()) return;
    uint64_t now = kitvr::nowUs();
    if (now - S.lastPermCheckUs < 1000000) return;
    S.lastPermCheckUs = now;
    if (hasMicPermission(S.app)) {
        S.net.setMicPermission(true);
    } else if (!S.micRequested) {
        requestMicPermission(S.app);
        S.micRequested = true;
    }
}

struct HubModeHost final : kitvr::hub::ModeHost {
    explicit HubModeHost(AppState& state) : state(state) {}
    void stream(bool theater) override {
        state.hubStreamActive = true;
        state.theaterMode = theater;
        if (theater && !state.hasCylinderLayer) showCurvedDesktopUnavailable(state.app);
    }
    void settings() override {}
    void scanner() override {
        callHubAction(state.app, "showScannerUnavailable");
        state.hubReturnPending = true;
    }
    void quit() override {
        state.wantsPassthrough = true;
        if (!startPassthrough(state)) {
            state.wantsPassthrough = false;
            callHubAction(state.app, "showPassthroughUnavailableAndQuit");
        }
    }
    AppState& state;
};

void updateHub(AppState& S, XrTime time, bool actionsSynchronized) {
    if (!S.hubEnabled) return;
    const bool inHub = std::strcmp(S.hubModes.mode(), "hub") == 0;
    const bool inSettings = std::strcmp(S.hubModes.mode(), "settings") == 0;
    const XrSpace inputSpace = inSettings ? S.viewSpace : S.localSpace;
    const auto hand = [&](std::size_t index) {
        return kitvr::readPreferredHand(actionsSynchronized,
            [&] { return readControllerHand(S, index, time, inputSpace); },
            [&] { return readTrackedHand(S, index, time, inputSpace); });
    };
    const auto left = hand(0);
    const auto right = hand(1);
    const float dt = S.hubLastFrameTime && time > S.hubLastFrameTime
        ? std::min(0.1f, static_cast<float>(time - S.hubLastFrameTime) / 1e9f) : 0.0f;
    S.hubLastFrameTime = time;
    if (inHub && !S.hubModes.transitioning()) {
        XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
        const auto flags = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        if (XR_SUCCEEDED(xrLocateSpace(S.viewSpace, S.localSpace, time, &head)) &&
            (head.locationFlags & flags) == flags) {
            const kitvr::hub::Vec3 position{head.pose.position.x / kitvr::hub::roomScale,
                                            head.pose.position.y,
                                            head.pose.position.z / kitvr::hub::roomScale};
            if (actionsSynchronized && left.active) {
                const auto forward = rotateVector(head.pose.orientation, {0, 0, -1});
                kitvr::hub::move(S.hubOffset, position, {forward.x, forward.y, forward.z},
                                 left.stickX, left.stickY, dt);
            }
            const float floor = kitvr::hub::floorHeight(position.x + S.hubOffset.x,
                                                         position.z + S.hubOffset.z);
            S.hubOffset.y += std::clamp(floor - S.hubOffset.y, -dt, dt);
        }
    }
    const bool back = (right.active && (right.buttons & (1u << 3))) ||
                      (left.active && right.active && left.trigger > 0.75f && right.trigger > 0.75f);
    if (!inHub && back && !S.hubBackDown) S.hubModes.request("hub");
    S.hubBackDown = back;

    kitvr::hub::Ray ray{};
    const auto* pointing = right.active ? &right : (left.active ? &left : nullptr);
    if (pointing && (inHub || inSettings)) {
        const XrQuaternionf grip{pointing->pose[3], pointing->pose[4], pointing->pose[5], pointing->pose[6]};
        XrQuaternionf aim = grip;
        XrVector3f origin{pointing->pose[0], pointing->pose[1], pointing->pose[2]};
        if (pointing->aimActive) {
            const auto offset = rotateVector(grip, {pointing->aimOffset[0], pointing->aimOffset[1], pointing->aimOffset[2]});
            origin = {origin.x + offset.x, origin.y + offset.y, origin.z + offset.z};
            const auto& q = pointing->aimOffset;
            aim = {grip.w*q[3] + grip.x*q[6] + grip.y*q[5] - grip.z*q[4],
                   grip.w*q[4] - grip.x*q[5] + grip.y*q[6] + grip.z*q[3],
                   grip.w*q[5] + grip.x*q[4] - grip.y*q[3] + grip.z*q[6],
                   grip.w*q[6] - grip.x*q[3] - grip.y*q[4] - grip.z*q[5]};
        }
        const auto direction = rotateVector(aim, {0, 0, -1});
        ray = {{origin.x, origin.y, origin.z}, {direction.x, direction.y, direction.z}};
        if (inHub) {
            ray.origin.x = ray.origin.x / kitvr::hub::roomScale + S.hubOffset.x;
            ray.origin.y += S.hubOffset.y;
            ray.origin.z = ray.origin.z / kitvr::hub::roomScale + S.hubOffset.z;
            ray.direction.x /= kitvr::hub::roomScale;
            ray.direction.z /= kitvr::hub::roomScale;
        }
    }
    S.hubRay = ray;
    S.hubRayValid = pointing && (inHub || inSettings);
    const bool wasTransitioning = S.hubModes.transitioning();
    S.hubModes.point(S.hubRayValid && inHub ? &S.hubRay : nullptr,
                     pointing && pointing->trigger > 0.5f);
    if (!wasTransitioning && S.hubModes.transitioning() && pointing)
        S.hubReleaseHand = pointing == &right ? 1 : 0;
    const auto action = S.hubSettings.point(inSettings && !S.hubModes.transitioning() && S.hubRayValid
                                                 ? &S.hubRay : nullptr,
                                             pointing && pointing->trigger > 0.5f);
    if (action == kitvr::hub::SettingAction::Changed) {
        S.hubDayCycle = S.hubSettings.dayCycle;
        saveHubSettings(S.app, S.hubSettings);
    } else if (action == kitvr::hub::SettingAction::Pairing) {
        callHubAction(S.app, "openHubSettings");
    } else if (action == kitvr::hub::SettingAction::Back) {
        S.hubModes.request("hub");
    }
    const char* previous = S.hubModes.mode();
    S.hubModes.update(dt);
    if (std::strcmp(previous, S.hubModes.mode()) != 0) {
        LOGI("Hub mode changed: %s -> %s", previous, S.hubModes.mode());
        if (std::strcmp(previous, "hub") == 0) S.hubSuppressHeldInput = true;
        if (std::strcmp(S.hubModes.mode(), "hub") == 0) {
            S.hubStreamActive = false;
            S.wantsPassthrough = false;
            destroyPassthrough(S);
        }
        callHubAction(S.app, (std::strcmp(S.hubModes.mode(), "hub") == 0 ||
                              std::strcmp(S.hubModes.mode(), "settings") == 0)
                                 ? "startHubAmbient" : "stopHubAmbient");
        if (auto* mode = kitvr::hub::Registry::instance().find(S.hubModes.mode())) {
            HubModeHost host(S);
            mode->enter(host);
        }
    }
    if (S.hubReturnPending && !S.hubModes.transitioning()) {
        S.hubModes.request("hub");
        S.hubReturnPending = false;
    }
}

void renderFrame(AppState& S) {
    XrFrameWaitInfo wi{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    if (XR_FAILED(xrWaitFrame(S.session, &wi, &fs))) return;
    XrFrameBeginInfo bi{XR_TYPE_FRAME_BEGIN_INFO};
    if (XR_FAILED(xrBeginFrame(S.session, &bi))) return;

    bool actionsSynchronized = false;
    if (fs.shouldRender && S.hasHandActions) {
        XrActiveActionSet activeSet{};
        activeSet.actionSet = S.actionSet;
        XrActionsSyncInfo syncInfo{XR_TYPE_ACTIONS_SYNC_INFO};
        syncInfo.countActiveActionSets = 1;
        syncInfo.activeActionSets = &activeSet;
        actionsSynchronized = xrSyncActions(S.session, &syncInfo) == XR_SUCCESS;
    }
    if (fs.shouldRender) updateHub(S, fs.predictedDisplayTime, actionsSynchronized);
    if (fs.shouldRender && S.net.mediaRunning()) {
        float head[7] = {0, 0, 0, 0, 0, 0, 1};
        XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
        const XrSpaceLocationFlags need = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        const bool headValid =
            XR_SUCCEEDED(xrLocateSpace(S.viewSpace, S.trackingSpace, fs.predictedDisplayTime, &loc)) &&
            (loc.locationFlags & need) == need;
        if (headValid) {
            head[0] = loc.pose.position.x;
            head[1] = loc.pose.position.y;
            head[2] = loc.pose.position.z;
            head[3] = loc.pose.orientation.x;
            head[4] = loc.pose.orientation.y;
            head[5] = loc.pose.orientation.z;
            head[6] = loc.pose.orientation.w;
        }
        if (headValid != S.headTrackingValid) {
            if (headValid) LOGI("head tracking available");
            else LOGW("head tracking lost; suspending tracking updates");
            S.headTrackingValid = headValid;
        }
        const auto readHand = [&](size_t index) {
            return kitvr::readPreferredHand(actionsSynchronized,
                [&] { return readControllerHand(S, index, fs.predictedDisplayTime, S.trackingSpace); },
                [&] { return readTrackedHand(S, index, fs.predictedDisplayTime, S.trackingSpace); });
        };
        const auto currentLeft = readHand(0);
        const auto currentRight = readHand(1);
        const auto& selectingHand = S.hubReleaseHand == 0 ? currentLeft : currentRight;
        if (S.hubSuppressHeldInput && selectingHand.active && selectingHand.trigger < 0.25f)
            S.hubSuppressHeldInput = false;
        const bool hubCapturesInput = S.hubEnabled &&
            (std::strcmp(S.hubModes.mode(), "hub") == 0 ||
             std::strcmp(S.hubModes.mode(), "settings") == 0 || S.hubModes.transitioning());
        const auto left = hubCapturesInput || S.hubSuppressHeldInput ? kitvr::TrackingHand{} : currentLeft;
        const auto right = hubCapturesInput || S.hubSuppressHeldInput ? kitvr::TrackingHand{} : currentRight;
        if (headValid) S.net.sendTracking(kitvr::nowUs(), head, left, right);
        const uint64_t now = kitvr::nowUs();
        if (now - S.lastViewConfigUs >= 1000000) {
            XrViewLocateInfo viewInfo{XR_TYPE_VIEW_LOCATE_INFO};
            viewInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            viewInfo.displayTime = fs.predictedDisplayTime;
            viewInfo.space = S.viewSpace;
            XrViewState viewState{XR_TYPE_VIEW_STATE};
            XrView views[2]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
            uint32_t count = 0;
            const auto viewFlags = XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT;
            if (XR_SUCCEEDED(xrLocateViews(S.session, &viewInfo, &viewState, 2, &count, views)) &&
                count == 2 && (viewState.viewStateFlags & viewFlags) == viewFlags) {
                kitvr::EyeViewConfig eyes[2]{};
                for (size_t i = 0; i < 2; ++i) {
                    const auto& view = views[i];
                    eyes[i] = {{std::tan(view.fov.angleLeft), std::tan(view.fov.angleRight),
                                -std::tan(view.fov.angleUp), -std::tan(view.fov.angleDown)},
                               {view.pose.position.x, view.pose.position.y, view.pose.position.z,
                                view.pose.orientation.x, view.pose.orientation.y,
                                view.pose.orientation.z, view.pose.orientation.w}};
                }
                S.net.sendViewConfig(eyes);
                S.lastViewConfigUs = now;
            }
        }
        if (S.hasBodyTracking) {
            float bodyJoints[kitvr::kBodyTrackingJointCount][7]{};
            for (auto& joint : bodyJoints) joint[6] = 1.0f;
            uint16_t activeBodyJoints = 0;
            if (readBodyTracking(S, fs.predictedDisplayTime, bodyJoints, activeBodyJoints)) {
                S.net.sendBodyTracking(kitvr::nowUs(), activeBodyJoints, bodyJoints);
            }
        }
    }

    XrCompositionLayerQuad leftQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerQuad rightQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerCylinderKHR cylinder{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
    XrCompositionLayerPassthroughFB passthrough{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
    const XrCompositionLayerBaseHeader* layers[4] = {nullptr, nullptr, nullptr, nullptr};
    uint32_t layerCount = 0;
    bool theaterBackground = false;
    const bool settingsMode = S.hubEnabled && std::strcmp(S.hubModes.mode(), "settings") == 0;
    if (fs.shouldRender && S.wantsPassthrough) {
        if (S.passthroughLayer == XR_NULL_HANDLE && !startPassthrough(S)) {
            S.wantsPassthrough = false;
            callHubAction(S.app, "showPassthroughUnavailableAndQuit");
        } else {
            passthrough.layerHandle = S.passthroughLayer;
            layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&passthrough);
        }
    } else if (fs.shouldRender && S.hubEnabled &&
        (std::strcmp(S.hubModes.mode(), "hub") == 0 || settingsMode)) {
        float day = 1.0f;
        if (S.hubDayCycle) {
            const time_t now = time(nullptr);
            if (now != static_cast<time_t>(-1) && now / 60 != S.hubClockMinute) {
                struct tm local{};
                if (localtime_r(&now, &local)) {
                    S.hubDaylight = kitvr::hub::daylight(local.tm_hour, local.tm_min);
                    S.hubClockMinute = now / 60;
                }
            }
            day = S.hubDaylight;
        }
        const auto* hub = S.hubScene.render(S.session, settingsMode ? S.viewSpace : S.localSpace,
                                           fs.predictedDisplayTime, S.hubModes, day,
                                           S.hubRayValid ? &S.hubRay : nullptr, false, false,
                                           settingsMode ? &S.hubSettings : nullptr,
                                           settingsMode ? kitvr::hub::Vec3{} : S.hubOffset);
        if (hub) layers[layerCount++] = hub;
        else if (S.hubScene.failed()) {
            S.hubEnabled = false;
            callHubAction(S.app, "showHubUnavailable");
        }
    } else if (fs.shouldRender &&
        (!S.net.controlReady() || S.videoEpoch != S.net.controlEpoch() ||
         !S.net.mediaRunning() || !S.net.videoHasRenderedFrame())) {
        const auto phase = S.net.controlReady()
                               ? WaitScene::Phase::StartingStream
                               : WaitScene::Phase::Connecting;
        const auto* waiting = S.waitScene.render(
            S.session, S.viewSpace, fs.predictedDisplayTime, phase, 0.0f);
        if (waiting) layers[layerCount++] = waiting;
    } else if (fs.shouldRender && S.videoSwapchain != XR_NULL_HANDLE && S.cfg.height > 0) {
        const bool stereoSbs = S.cfg.stereoSbs && S.cfg.width >= 2 && S.cfg.width % 2 == 0;
        if (S.hubEnabled && S.theaterMode && !stereoSbs) {
            const auto* room = S.hubScene.render(S.session, S.localSpace, fs.predictedDisplayTime,
                                                 S.hubModes, 1.0f, nullptr, false, true);
            if (room) {
                layers[layerCount++] = room;
                theaterBackground = true;
            } else if (S.hubScene.failed()) {
                S.hubEnabled = false;
                callHubAction(S.app, "showHubUnavailable");
            }
        }
        kitvr::DesktopSurface surface{};
        const bool curved = S.theaterMode
            ? kitvr::theaterSurface(S.hasCylinderLayer, stereoSbs, S.cfg.width, S.cfg.height, surface)
            : kitvr::curvedDesktopSurface(S.curvedDesktopRequested, S.hasCylinderLayer,
                                          stereoSbs, S.cfg.width, S.cfg.height, surface);
        if (curved) {
            cylinder.space = S.localSpace;
            cylinder.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            cylinder.subImage.swapchain = S.videoSwapchain;
            cylinder.subImage.imageRect.extent = {static_cast<int32_t>(S.cfg.width),
                                                   static_cast<int32_t>(S.cfg.height)};
            cylinder.pose.orientation.w = 1.0f;
            cylinder.radius = surface.radius;
            cylinder.centralAngle = surface.centralAngle;
            cylinder.aspectRatio = surface.aspectRatio;
            layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&cylinder);
        } else {
            const uint32_t eyeWidth = stereoSbs ? S.cfg.width / 2 : S.cfg.width;
            // Size the stereo quads from the eye frusta. This is head-locked presentation, not
            // pose-matched reprojection of the captured SteamVR frame.
            XrViewLocateInfo quadViewInfo{XR_TYPE_VIEW_LOCATE_INFO};
            quadViewInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            quadViewInfo.displayTime = fs.predictedDisplayTime;
            quadViewInfo.space = S.viewSpace;
            XrViewState quadViewState{XR_TYPE_VIEW_STATE};
            XrView eyeViews[2]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
            uint32_t eyeCount = 0;
            const auto quadViewFlags =
                XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT;
            const bool haveEyes =
                XR_SUCCEEDED(xrLocateViews(S.session, &quadViewInfo, &quadViewState, 2, &eyeCount,
                                           eyeViews)) && eyeCount == 2 &&
                (quadViewState.viewStateFlags & quadViewFlags) == quadViewFlags;
            if (!haveEyes) {
                for (auto& view : eyeViews) {
                    view.fov = {-0.85f, 0.85f, 0.85f, -0.85f};
                    view.pose.orientation.w = 1.0f;
                }
            }
            auto configureQuad = [&](XrCompositionLayerQuad& quad, XrEyeVisibility eye,
                                     uint32_t imageX, const XrView& view) {
                const float tanLeft = std::tan(view.fov.angleLeft);
                const float tanRight = std::tan(view.fov.angleRight);
                const float tanUp = std::tan(view.fov.angleUp);
                const float tanDown = std::tan(view.fov.angleDown);
                const XrQuaternionf orientation = view.pose.orientation;
                const XrVector3f offset = rotateVector(
                    orientation,
                    {kQuadDistanceM * 0.5f * (tanRight + tanLeft),
                     kQuadDistanceM * 0.5f * (tanUp + tanDown), -kQuadDistanceM});
                quad.layerFlags = 0;
                quad.space = stereoSbs ? S.viewSpace : S.localSpace;
                quad.eyeVisibility = eye;
                quad.subImage.swapchain = S.videoSwapchain;
                quad.subImage.imageRect.offset = {static_cast<int32_t>(imageX), 0};
                quad.subImage.imageRect.extent = {static_cast<int32_t>(eyeWidth),
                                                   static_cast<int32_t>(S.cfg.height)};
                quad.subImage.imageArrayIndex = 0;
                quad.pose.orientation = orientation;
                quad.pose.position = {view.pose.position.x + offset.x,
                                      view.pose.position.y + offset.y,
                                      view.pose.position.z + offset.z};
                quad.size = {kQuadDistanceM * (tanRight - tanLeft),
                             kQuadDistanceM * (tanUp - tanDown)};
            };
            if (stereoSbs) {
                configureQuad(leftQuad, XR_EYE_VISIBILITY_LEFT, 0, eyeViews[0]);
                configureQuad(rightQuad, XR_EYE_VISIBILITY_RIGHT, eyeWidth, eyeViews[1]);
                layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&leftQuad);
                layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&rightQuad);
            } else {
                if (S.theaterMode) {
                    leftQuad.space = S.localSpace;
                    leftQuad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    leftQuad.subImage.swapchain = S.videoSwapchain;
                    leftQuad.subImage.imageRect.extent = {static_cast<int32_t>(S.cfg.width),
                                                           static_cast<int32_t>(S.cfg.height)};
                    leftQuad.pose.orientation.w = 1.0f;
                    leftQuad.pose.position = {0, 0, -2.8f};
                    leftQuad.size = {3.36f, 3.36f * S.cfg.height / S.cfg.width};
                } else {
                    configureQuad(leftQuad, XR_EYE_VISIBILITY_BOTH, 0, eyeViews[0]);
                }
                layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&leftQuad);
            }
        }
    }

    if (fs.shouldRender && S.hubEnabled && !settingsMode && !theaterBackground && S.hubModes.fade() > 0.0f &&
        std::strcmp(S.hubModes.mode(), "hub") != 0) {
        const auto* fade = S.hubScene.render(S.session, S.localSpace, fs.predictedDisplayTime,
                                             S.hubModes, 1.0f, nullptr, true);
        if (fade) layers[layerCount++] = fade;
        else if (S.hubScene.failed()) {
            S.hubEnabled = false;
            callHubAction(S.app, "showHubUnavailable");
        }
    }

    XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
    ei.displayTime = fs.predictedDisplayTime;
    ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    ei.layerCount = layerCount;
    ei.layers = layers;
    const XrResult endResult = xrEndFrame(S.session, &ei);
    if (XR_FAILED(endResult)) {
        LOGE("xrEndFrame failed: %d", static_cast<int>(endResult));
        for (uint32_t i = 0; i < layerCount; ++i) {
            if (layers[i] == reinterpret_cast<const XrCompositionLayerBaseHeader*>(&passthrough)) {
                S.wantsPassthrough = false;
                destroyPassthrough(S);
                callHubAction(S.app, "showPassthroughUnavailableAndQuit");
            }
            if (layers[i] == reinterpret_cast<const XrCompositionLayerBaseHeader*>(&cylinder)) {
                S.hasCylinderLayer = false;
                showCurvedDesktopUnavailable(S.app);
                break;
            }
        }
    }
}

void cleanup(AppState& S) {
    S.net.shutdown();
    teardownVideo(S);
    destroyPassthrough(S);
    S.hubScene.destroy();
    S.waitScene.destroy();
    if (S.bodyTracker != XR_NULL_HANDLE && S.destroyBodyTracker) {
        S.destroyBodyTracker(S.bodyTracker);
        S.bodyTracker = XR_NULL_HANDLE;
    }
    for (XrHandTrackerEXT& tracker : S.handTrackers) {
        if (tracker != XR_NULL_HANDLE && S.destroyHandTracker) S.destroyHandTracker(tracker);
        tracker = XR_NULL_HANDLE;
    }
    for (XrSpace& space : S.handSpaces) {
        if (space != XR_NULL_HANDLE) xrDestroySpace(space);
        space = XR_NULL_HANDLE;
    }
    for (XrSpace& space : S.aimSpaces) {
        if (space != XR_NULL_HANDLE) xrDestroySpace(space);
        space = XR_NULL_HANDLE;
    }
    if (S.viewSpace != XR_NULL_HANDLE) xrDestroySpace(S.viewSpace);
    if (S.trackingSpace != XR_NULL_HANDLE && S.trackingSpace != S.localSpace)
        xrDestroySpace(S.trackingSpace);
    if (S.localSpace != XR_NULL_HANDLE) xrDestroySpace(S.localSpace);
    if (S.session != XR_NULL_HANDLE) xrDestroySession(S.session);
    if (S.actionSet != XR_NULL_HANDLE) xrDestroyActionSet(S.actionSet);
    if (S.instance != XR_NULL_HANDLE) xrDestroyInstance(S.instance);
    if (S.eglDisplay != EGL_NO_DISPLAY) {
        eglMakeCurrent(S.eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (S.eglSurface != EGL_NO_SURFACE) eglDestroySurface(S.eglDisplay, S.eglSurface);
        if (S.eglContext != EGL_NO_CONTEXT) eglDestroyContext(S.eglDisplay, S.eglContext);
        eglTerminate(S.eglDisplay);
    }
}

}  // namespace

void android_main(android_app* app) {
    JNIEnv* env = nullptr;
    app->activity->vm->AttachCurrentThread(&env, nullptr);

    AppState S;
    S.app = app;
    S.curvedDesktopRequested = stringExtraFromIntent(app, "curved_desktop") == "1";
    const bool bootDesktop = stringExtraFromIntent(app, "boot_desktop") == "1";
    S.hubEnabled = true;
    S.hubStreamActive = bootDesktop;
    if (bootDesktop && S.hubModes.request("desktop")) S.hubModes.update(0.5f);
    S.hubDayCycle = stringExtraFromIntent(app, "hub_day_cycle") != "0";
    S.hubSettings.dayCycle = S.hubDayCycle;
    S.hubSettings.bootDesktop = bootDesktop;
    S.hubSettings.muted = stringExtraFromIntent(app, "hub_ambient_mute_native") == "1";
    const std::string volume = stringExtraFromIntent(app, "hub_ambient_volume_native");
    if (!volume.empty()) {
        char* end = nullptr;
        const long parsed = std::strtol(volume.c_str(), &end, 10);
        if (end != volume.c_str() && *end == '\0')
            S.hubSettings.volume = static_cast<int>(std::clamp(parsed, 0L, 100L));
        else LOGW("Invalid Hub ambience volume; using default");
    }
    const std::string host = resolveHost(app);
    LOGI("KitVR starting, server host %s", host.c_str());

    if (!initLoader(S) || !createInstance(S) || !initEgl(S) || !createSession(S)) {
        LOGE("OpenXR initialization failed");
        cleanup(S);
        ANativeActivity_finish(app->activity);
        return;
    }
    if (S.curvedDesktopRequested && !S.hasCylinderLayer) {
        LOGW("Curved desktop is unavailable; using the flat screen");
        showCurvedDesktopUnavailable(app);
    }
    if (S.hubEnabled && !S.hubScene.initialize(S.instance, S.systemId, S.session,
                                               S.app->activity->externalDataPath)) {
        LOGE("Hub initialization failed; continuing with desktop mode");
        S.hubEnabled = false;
        callHubAction(app, "showHubUnavailable");
    }
    if (!S.waitScene.initialize(S.instance, S.systemId, S.session)) {
        LOGW("waiting scene unavailable; continuing without it");
    }
    if (!createHandTrackers(S)) {
        LOGW("hand tracking setup failed; continuing without it");
    }
    if (!createBodyTracker(S)) {
        LOGW("body tracking setup failed; continuing without it");
    }
    if (!createActions(S)) LOGW("controller actions unavailable; continuing with head tracking");
    const std::string pairingKey = pairingKeyFromIntent(app);
    if (pairingKey.size() != 64) {
        LOGE("a 64-character pairing key is required; enter the key shown by KitVR Desktop");
    } else {
        S.net.startControl(host, pairingKey, app->activity->vm, app->activity->clazz);
    }

    while (!app->destroyRequested && !S.exitRequested) {
        int events = 0;
        android_poll_source* source = nullptr;
        int timeoutMs = S.sessionBegun ? 0 : 100;
        while (ALooper_pollOnce(timeoutMs, nullptr, &events, reinterpret_cast<void**>(&source)) >= 0) {
            if (source) source->process(app, source);
            timeoutMs = 0;
        }

        pollXrEvents(S);
        maintainVideo(S);
        maintainAudio(S);
        if (!S.waitMusicFaded && S.net.videoHasRenderedFrame()) {
            fadeWaitingMusic(app);
            S.waitMusicFaded = true;
        }
        if (S.sessionBegun) renderFrame(S);
    }

    cleanup(S);
    if (!app->destroyRequested) ANativeActivity_finish(app->activity);
}
