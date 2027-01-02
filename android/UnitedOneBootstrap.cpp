// Android bootstrap for UnitedOne — the counterpart of ios/UnitedOneBootstrap.mm.
//
// Loaded into Roblox through a DT_NEEDED entry on libroblox.so. The constructor
// waits for the ART VM, resolves com.unitedone.UnitedOneBridge through the
// system class loader and calls onNativeLoaded(), which hands us the app's
// files directory and asks us to start the console server and the overlay UI.

#include <android/log.h>
#include <jni.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "UnitedOneJniVm.h"
#include "unitedone/c_api.h"

extern "C" void u1_android_set_data_dir(const char* dir);
extern "C" const char* u1_android_data_dir(void);

namespace {

constexpr int kDefaultPort = 38470;
constexpr const char* kDefaultToken = "unitedone";

u1_context* gContext = nullptr;
pthread_mutex_t gContextMutex = PTHREAD_MUTEX_INITIALIZER;

std::string logPath() {
  const std::string dir = u1_android_data_dir();
  if (dir.empty()) return "/data/local/tmp/unitedone.log";
  return dir + "/unitedone.log";
}

void bootstrapLog(const std::string& message) {
  const std::string line = message + "\n";
  FILE* file = std::fopen(logPath().c_str(), "ab");
  if (file) {
    std::fwrite(line.data(), 1, line.size(), file);
    std::fclose(file);
  }
  __android_log_print(ANDROID_LOG_INFO, "UnitedOne", "%s", message.c_str());
}

std::string readTextFile(const std::string& path) {
  FILE* file = std::fopen(path.c_str(), "rb");
  if (!file) return std::string();
  std::string out;
  char buffer[8192];
  size_t read = 0;
  while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0) out.append(buffer, read);
  std::fclose(file);
  return out;
}

// queue_on_teleport: the Lua side appends scripts to
// <data>/workspace/queue_on_teleport.lua; a timer runs and deletes the queued
// script when the DataModel place id changes (the library stays loaded across
// a teleport inside the same app process).
void* teleportQueueThread(void*) {
  int64_t lastPlace = 0;
  while (true) {
    sleep(2);
    u1_context* ctx = nullptr;
    pthread_mutex_lock(&gContextMutex);
    ctx = gContext;
    pthread_mutex_unlock(&gContextMutex);
    if (!ctx || !u1_is_attached(ctx)) continue;
    int ok = 0;
    const int64_t place = u1_place_id(ctx, &ok);
    if (!ok || place <= 0) continue;
    if (lastPlace == 0) {
      lastPlace = place;
      continue;
    }
    if (place == lastPlace) continue;
    lastPlace = place;
    const int needed = u1_read_file(ctx, "queue_on_teleport.lua", nullptr, 0);
    if (needed <= 0) continue;
    std::string source(static_cast<size_t>(needed), '\0');
    if (u1_read_file(ctx, "queue_on_teleport.lua", source.data(), needed) != 0) continue;
    source.resize(std::strlen(source.c_str()));
    if (source.empty()) continue;
    char message[512] = {};
    const int exec = u1_execute(ctx, source.c_str(), "queue_on_teleport", message,
                                static_cast<int>(sizeof(message)));
    if (exec == 0) {
      bootstrapLog("ran queued teleport script (place " + std::to_string(place) + ")");
    } else {
      bootstrapLog(std::string("queued teleport script failed: ") +
                   (message[0] ? message : u1_last_error(ctx)));
    }
    u1_delete_file(ctx, "queue_on_teleport.lua");
  }
  return nullptr;
}

}  // namespace

extern "C" u1_context* u1_android_context(void) {
  pthread_mutex_lock(&gContextMutex);
  u1_context* ctx = gContext;
  pthread_mutex_unlock(&gContextMutex);
  return ctx;
}

extern "C" int u1_android_start(int port, const char* token) {
  pthread_mutex_lock(&gContextMutex);
  const bool already = gContext != nullptr;
  pthread_mutex_unlock(&gContextMutex);
  if (already) return 0;

  u1_context* ctx = u1_create();
  if (!ctx) return -1;
  pthread_mutex_lock(&gContextMutex);
  gContext = ctx;
  pthread_mutex_unlock(&gContextMutex);

  const std::string dir = u1_android_data_dir();
  if (dir.empty()) {
    bootstrapLog("data directory is not set");
    return -1;
  }
  u1_set_log_file(ctx, logPath().c_str());
  const std::string workspace = dir + "/workspace";
  if (u1_set_workspace(ctx, workspace.c_str()) != 0) {
    bootstrapLog(std::string("workspace setup failed: ") + u1_last_error(ctx));
  }

  const std::string offsetsPath = dir + "/unitedone_offsets.json";
  const std::string offsetsJson = readTextFile(offsetsPath);
  if (!offsetsJson.empty()) {
    const int rc = u1_load_offsets_json(ctx, offsetsJson.c_str());
    bootstrapLog(rc == 0 ? "loaded offset set from " + offsetsPath
                         : std::string("offset set file rejected: ") + u1_last_error(ctx));
  } else {
    bootstrapLog("no offset set at " + offsetsPath + " (load one from the console)");
  }

  const int effectivePort = port > 0 ? port : kDefaultPort;
  const std::string tokenValue = (token && *token) ? std::string(token) : std::string(kDefaultToken);
  const int rc = u1_server_start(ctx, effectivePort, tokenValue.c_str());
  if (rc != 0) {
    bootstrapLog(std::string("failed to start test console: ") + u1_last_error(ctx));
    return rc;
  }
  bootstrapLog("test console listening on http://127.0.0.1:" +
               std::to_string(u1_server_port(ctx)) + " (token: " + tokenValue + ")");
  pthread_t thread;
  if (pthread_create(&thread, nullptr, teleportQueueThread, nullptr) == 0) pthread_detach(thread);
  return 0;
}

namespace {

struct BridgeLookup {
  JavaVM* vm = nullptr;
  JNIEnv* env = nullptr;
};

void logBootstrapFailure(const char* step, JNIEnv* env = nullptr) {
  std::string detail;
  if (env && env->ExceptionCheck()) {
    jthrowable ex = env->ExceptionOccurred();
    env->ExceptionClear();
    if (ex) {
      jclass cls = env->GetObjectClass(ex);
      jmethodID toString = cls ? env->GetMethodID(cls, "toString", "()Ljava/lang/String;") : nullptr;
      if (toString) {
        jstring text = static_cast<jstring>(env->CallObjectMethod(ex, toString));
        if (text && !env->ExceptionCheck()) {
          const char* utf = env->GetStringUTFChars(text, nullptr);
          if (utf) {
            detail = utf;
            env->ReleaseStringUTFChars(text, utf);
          }
        } else if (env->ExceptionCheck()) {
          env->ExceptionClear();
        }
      }
      env->DeleteLocalRef(ex);
    }
  }
  std::string line = std::string("bootstrap: ") + step;
  if (!detail.empty()) line += " (" + detail + ")";
  bootstrapLog(line);
  __android_log_print(ANDROID_LOG_ERROR, "UnitedOne", "%s", line.c_str());
}

bool attachEnv(BridgeLookup& out) {
  U1GetCreatedJavaVMsFn getVMs = u1_created_java_vms();
  if (!getVMs) {
    static bool logged = false;
    if (!logged) {
      logged = true;
      logBootstrapFailure("JNI_GetCreatedJavaVMs not resolved (libnativehelper/libart dlopen failed)");
    }
    return false;
  }
  JavaVM* vm = nullptr;
  jsize count = 0;
  if (getVMs(&vm, 1, &count) != JNI_OK || count < 1 || !vm) return false;
  out.vm = vm;
  if (vm->GetEnv(reinterpret_cast<void**>(&out.env), JNI_VERSION_1_6) == JNI_OK && out.env) {
    return true;
  }
  JavaVMAttachArgs args;
  args.version = JNI_VERSION_1_6;
  args.name = const_cast<char*>("unitedone-bootstrap");
  args.group = nullptr;
  if (vm->AttachCurrentThread(&out.env, &args) == JNI_OK && out.env != nullptr) return true;
  static bool attachLogged = false;
  if (!attachLogged) {
    attachLogged = true;
    logBootstrapFailure("AttachCurrentThread failed");
  }
  return false;
}

std::string describeObject(JNIEnv* env, jobject object) {
  if (!object) return "null";
  jclass cls = env->GetObjectClass(object);
  if (!cls) return "?";
  jmethodID toString = env->GetMethodID(cls, "toString", "()Ljava/lang/String;");
  if (!toString) {
    env->ExceptionClear();
    return "?";
  }
  jstring text = static_cast<jstring>(env->CallObjectMethod(object, toString));
  if (env->ExceptionCheck() || !text) {
    env->ExceptionClear();
    return "?";
  }
  const char* utf = env->GetStringUTFChars(text, nullptr);
  std::string value = utf ? utf : "?";
  if (utf) env->ReleaseStringUTFChars(text, utf);
  env->DeleteLocalRef(text);
  return value;
}

// Class.forName(name, true, loader); returns null and logs on failure.
jobject forNameWith(JNIEnv* env, const char* name, jobject loader, const char* strategy,
                    bool logFailure) {
  jclass classClass = env->FindClass("java/lang/Class");
  if (!classClass) {
    logBootstrapFailure("FindClass(java/lang/Class) failed", env);
    return nullptr;
  }
  jmethodID forName = env->GetStaticMethodID(
      classClass, "forName", "(Ljava/lang/String;ZLjava/lang/ClassLoader;)Ljava/lang/Class;");
  if (!forName) {
    logBootstrapFailure("Class.forName method id missing", env);
    return nullptr;
  }
  jstring jname = env->NewStringUTF(name);
  jobject cls = env->CallStaticObjectMethod(classClass, forName, jname, JNI_TRUE, loader);
  if (env->ExceptionCheck()) {
    jthrowable ex = env->ExceptionOccurred();
    env->ExceptionClear();
    jclass exCls = ex ? env->GetObjectClass(ex) : nullptr;
    jmethodID exToString = exCls ? env->GetMethodID(exCls, "toString", "()Ljava/lang/String;") : nullptr;
    std::string text = "?";
    if (exToString) {
      jstring jtext = static_cast<jstring>(env->CallObjectMethod(ex, exToString));
      if (jtext && !env->ExceptionCheck()) {
        const char* utf = env->GetStringUTFChars(jtext, nullptr);
        if (utf) text = utf;
        if (utf) env->ReleaseStringUTFChars(jtext, utf);
      } else {
        env->ExceptionClear();
      }
    }
    if (logFailure) {
      logBootstrapFailure((std::string("Class.forName(") + name + ") via " + strategy + " failed: " + text).c_str());
    }
    return nullptr;
  }
  if (!cls) {
    if (logFailure) {
      logBootstrapFailure((std::string("Class.forName(") + name + ") via " + strategy + " returned null").c_str());
    }
    return nullptr;
  }
  return cls;
}

jobject appClassLoader(JNIEnv* env) {
  jclass threadClass = env->FindClass("android/app/ActivityThread");
  if (!threadClass) {
    logBootstrapFailure("FindClass(android/app/ActivityThread) failed", env);
    return nullptr;
  }
  jmethodID current = env->GetStaticMethodID(threadClass, "currentActivityThread",
                                             "()Landroid/app/ActivityThread;");
  if (!current) {
    logBootstrapFailure("ActivityThread.currentActivityThread method id missing", env);
    return nullptr;
  }
  jobject thread = env->CallStaticObjectMethod(threadClass, current);
  if (env->ExceptionCheck() || !thread) {
    logBootstrapFailure("ActivityThread.currentActivityThread() failed", env);
    return nullptr;
  }
  jmethodID getApplication = env->GetMethodID(threadClass, "getApplication",
                                              "()Landroid/app/Application;");
  if (!getApplication) {
    logBootstrapFailure("ActivityThread.getApplication method id missing", env);
    return nullptr;
  }
  jobject application = env->CallObjectMethod(thread, getApplication);
  if (env->ExceptionCheck() || !application) {
    logBootstrapFailure("ActivityThread.getApplication() returned null", env);
    return nullptr;
  }
  jclass contextWrapper = env->FindClass("android/content/ContextWrapper");
  jmethodID getClassLoader =
      contextWrapper ? env->GetMethodID(contextWrapper, "getClassLoader", "()Ljava/lang/ClassLoader;")
                     : nullptr;
  if (!getClassLoader) {
    logBootstrapFailure("ContextWrapper.getClassLoader method id missing", env);
    return nullptr;
  }
  jobject loader = env->CallObjectMethod(application, getClassLoader);
  if (env->ExceptionCheck() || !loader) {
    logBootstrapFailure("Application.getClassLoader() failed", env);
    return nullptr;
  }
  return loader;
}

bool notifyJava() {
  BridgeLookup lookup;
  if (!attachEnv(lookup)) return false;
  JNIEnv* env = lookup.env;
  jclass loaderClass = env->FindClass("java/lang/ClassLoader");
  if (!loaderClass) {
    logBootstrapFailure("FindClass(java/lang/ClassLoader) failed", env);
    return false;
  }
  jmethodID systemLoader =
      env->GetStaticMethodID(loaderClass, "getSystemClassLoader", "()Ljava/lang/ClassLoader;");
  if (!systemLoader) {
    logBootstrapFailure("ClassLoader.getSystemClassLoader method id missing", env);
    return false;
  }
  jobject loader = env->CallStaticObjectMethod(loaderClass, systemLoader);
  if (env->ExceptionCheck()) {
    logBootstrapFailure("getSystemClassLoader() failed", env);
    loader = nullptr;
  }

  static bool probed = false;
  jobject bridge = nullptr;
  if (loader) {
    if (!probed) {
      probed = true;
      bootstrapLog("bootstrap: system class loader = " + describeObject(env, loader));
      jobject probe = forNameWith(env, "com.roblox.client.RobloxApplication", loader, "system loader", true);
      if (probe) bootstrapLog("bootstrap: RobloxApplication visible through the system loader");
    }
    static bool loggedSystem = false;
    bridge = forNameWith(env, "com.unitedone.UnitedOneBridge", loader, "system loader", !loggedSystem);
    loggedSystem = true;
  }
  if (!bridge) {
    jobject appLoader = appClassLoader(env);
    if (appLoader) {
      static bool loggedAppLoader = false;
      if (!loggedAppLoader) {
        loggedAppLoader = true;
        bootstrapLog("bootstrap: application class loader = " + describeObject(env, appLoader));
      }
      static bool loggedApp = false;
      bridge = forNameWith(env, "com.unitedone.UnitedOneBridge", appLoader, "application loader", !loggedApp);
      loggedApp = true;
    }
  }
  if (!bridge) return false;

  jmethodID onLoaded = env->GetStaticMethodID(static_cast<jclass>(bridge), "onNativeLoaded", "()V");
  if (!onLoaded) {
    logBootstrapFailure("UnitedOneBridge.onNativeLoaded method id missing", env);
    return false;
  }
  env->CallStaticVoidMethod(static_cast<jclass>(bridge), onLoaded);
  if (env->ExceptionCheck()) {
    logBootstrapFailure("UnitedOneBridge.onNativeLoaded threw", env);
    return false;
  }
  return true;
}

void* bootstrapThread(void*) {
  // Wait for the ART VM to be created (libroblox.so is loaded by
  // System.loadLibrary during app startup, so this is normally immediate).
  for (int i = 0; i < 200; ++i) {
    U1GetCreatedJavaVMsFn getVMs = u1_created_java_vms();
    JavaVM* vm = nullptr;
    jsize count = 0;
    if (getVMs && getVMs(&vm, 1, &count) == JNI_OK && count >= 1) break;
    usleep(50 * 1000);
  }
  for (int attempt = 0; attempt < 200; ++attempt) {
    if (notifyJava()) return nullptr;
    usleep(100 * 1000);
  }
  __android_log_print(ANDROID_LOG_ERROR, "UnitedOne", "could not reach com.unitedone.UnitedOneBridge");
  return nullptr;
}

}  // namespace

__attribute__((constructor)) static void UnitedOneAndroidInit(void) {
  pthread_t thread;
  if (pthread_create(&thread, nullptr, bootstrapThread, nullptr) == 0) pthread_detach(thread);
}
