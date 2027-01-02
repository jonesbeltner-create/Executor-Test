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

bool attachEnv(BridgeLookup& out) {
  U1GetCreatedJavaVMsFn getVMs = u1_created_java_vms();
  if (!getVMs) return false;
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
  return vm->AttachCurrentThread(&out.env, &args) == JNI_OK && out.env != nullptr;
}

bool notifyJava() {
  BridgeLookup lookup;
  if (!attachEnv(lookup)) return false;
  JNIEnv* env = lookup.env;
  jclass classClass = env->FindClass("java/lang/Class");
  jclass loaderClass = env->FindClass("java/lang/ClassLoader");
  if (!classClass || !loaderClass) return false;
  jmethodID forName = env->GetStaticMethodID(
      classClass, "forName", "(Ljava/lang/String;ZLjava/lang/ClassLoader;)Ljava/lang/Class;");
  jmethodID systemLoader =
      env->GetStaticMethodID(loaderClass, "getSystemClassLoader", "()Ljava/lang/ClassLoader;");
  if (!forName || !systemLoader) return false;
  jobject loader = env->CallStaticObjectMethod(loaderClass, systemLoader);
  jstring name = env->NewStringUTF("com.unitedone.UnitedOneBridge");
  jobject bridge =
      env->CallStaticObjectMethod(classClass, forName, name, JNI_TRUE, loader);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    return false;
  }
  if (!bridge) return false;
  jmethodID onLoaded = env->GetStaticMethodID(static_cast<jclass>(bridge), "onNativeLoaded", "()V");
  if (!onLoaded) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    return false;
  }
  env->CallStaticVoidMethod(static_cast<jclass>(bridge), onLoaded);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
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
