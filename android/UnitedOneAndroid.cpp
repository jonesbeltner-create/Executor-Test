// Android platform layer for UnitedOne — the Android counterpart of
// ios/UnitedOne.mm. Implements the u1_platform_* hooks the shared executor
// calls (clipboard, HTTP, console log, message box, custom assets, Drawing,
// WebSocket) on top of JNI calls into com.unitedone.UnitedOneBridge plus plain
// POSIX file IO.

#include <android/log.h>
#include <jni.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "UnitedOneJniVm.h"
#include "unitedone/c_api.h"

extern "C" u1_context* u1_android_context(void);
extern "C" int u1_android_start(int port, const char* token);

namespace {

const char* kTag = "UnitedOne";

JavaVM* g_vm = nullptr;
pthread_mutex_t g_vmMutex = PTHREAD_MUTEX_INITIALIZER;
jclass g_bridge = nullptr;
pthread_mutex_t g_bridgeMutex = PTHREAD_MUTEX_INITIALIZER;

std::string g_dataDir;
pthread_mutex_t g_dirMutex = PTHREAD_MUTEX_INITIALIZER;

void logLine(const char* level, const char* text) {
  __android_log_print(ANDROID_LOG_INFO, kTag, "%s: %s", level, text ? text : "");
}

void ensureVm() {
  if (g_vm) return;
  pthread_mutex_lock(&g_vmMutex);
  if (!g_vm) {
    U1GetCreatedJavaVMsFn getVMs = u1_created_java_vms();
    JavaVM* vm = nullptr;
    jsize count = 0;
    if (getVMs && getVMs(&vm, 1, &count) == JNI_OK && count >= 1) g_vm = vm;
  }
  pthread_mutex_unlock(&g_vmMutex);
}

JNIEnv* jniEnv() {
  ensureVm();
  if (!g_vm) return nullptr;
  JNIEnv* env = nullptr;
  if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK && env) return env;
  JavaVMAttachArgs args;
  args.version = JNI_VERSION_1_6;
  args.name = const_cast<char*>("unitedone-native");
  args.group = nullptr;
  if (g_vm->AttachCurrentThread(&env, &args) == JNI_OK) return env;
  return nullptr;
}


// Resolves com.unitedone.UnitedOneBridge through the system class loader so it
// works from threads that are not running Java code.
jclass bridgeClass(JNIEnv* env) {
  if (!env) return nullptr;
  pthread_mutex_lock(&g_bridgeMutex);
  if (g_bridge) {
    pthread_mutex_unlock(&g_bridgeMutex);
    return g_bridge;
  }
  jclass classClass = env->FindClass("java/lang/Class");
  jclass loaderClass = env->FindClass("java/lang/ClassLoader");
  if (classClass && loaderClass) {
    jmethodID forName = env->GetStaticMethodID(
        classClass, "forName", "(Ljava/lang/String;ZLjava/lang/ClassLoader;)Ljava/lang/Class;");
    jmethodID systemLoader =
        env->GetStaticMethodID(loaderClass, "getSystemClassLoader", "()Ljava/lang/ClassLoader;");
    if (forName && systemLoader) {
      jobject loader = env->CallStaticObjectMethod(loaderClass, systemLoader);
      jstring name = env->NewStringUTF("com.unitedone.UnitedOneBridge");
      jobject found =
          env->CallStaticObjectMethod(classClass, forName, name, JNI_TRUE, loader);
      if (env->ExceptionCheck()) env->ExceptionClear();
      if (found) {
        g_bridge = static_cast<jclass>(env->NewGlobalRef(found));
        env->DeleteLocalRef(found);
      }
      env->DeleteLocalRef(name);
      if (loader) env->DeleteLocalRef(loader);
    }
  }
  if (env->ExceptionCheck()) env->ExceptionClear();
  pthread_mutex_unlock(&g_bridgeMutex);
  return g_bridge;
}


std::string dataDir() {
  pthread_mutex_lock(&g_dirMutex);
  std::string dir = g_dataDir;
  pthread_mutex_unlock(&g_dirMutex);
  if (dir.empty()) {
    const char* envDir = getenv("U1_DATA_DIR");
    if (envDir && *envDir) return envDir;
  }
  return dir;
}

void ensureDir(const std::string& path) {
  if (path.empty()) return;
  mkdir(path.c_str(), 0700);
}

std::string consoleLogPath() {
  std::string dir = dataDir();
  if (dir.empty()) return "/data/local/tmp/unitedone_console.log";
  ensureDir(dir);
  return dir + "/console.log";
}

void appendConsoleLog(const std::string& text) {
  const std::string path = consoleLogPath();
  FILE* file = std::fopen(path.c_str(), "ab");
  if (!file) return;
  std::fwrite(text.data(), 1, text.size(), file);
  std::fclose(file);
}

}  // namespace

extern "C" void u1_android_set_data_dir(const char* dir) {
  pthread_mutex_lock(&g_dirMutex);
  g_dataDir = dir ? dir : "";
  pthread_mutex_unlock(&g_dirMutex);
  if (!g_dataDir.empty()) {
    ensureDir(g_dataDir);
    ensureDir(g_dataDir + "/workspace");
    ensureDir(g_dataDir + "/content");
  }
}

extern "C" const char* u1_android_data_dir(void) {
  static thread_local std::string cached;
  cached = dataDir();
  return cached.c_str();
}

extern "C" void u1_android_log(const char* text) {
  if (!text) return;
  appendConsoleLog(text);
  logLine("log", text);
}

// --- u1_platform_* hooks (shared with the iOS build) -----------------------

extern "C" int u1_platform_clipboard_set(const char* text) {
  if (!text) return 0;
  JNIEnv* env = jniEnv();
  if (!env) return 0;
  jclass cls = bridgeClass(env);
  if (!cls) return 0;
  jmethodID id = env->GetStaticMethodID(cls, "setClipboard", "(Ljava/lang/String;)Z");
  if (!id) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    return 0;
  }
  jstring value = env->NewStringUTF(text);
  jboolean ok = env->CallStaticBooleanMethod(cls, id, value);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    ok = JNI_FALSE;
  }
  env->DeleteLocalRef(value);
  return ok == JNI_TRUE ? 1 : 0;
}

extern "C" char* u1_platform_clipboard_get(void) {
  JNIEnv* env = jniEnv();
  if (!env) return nullptr;
  jclass cls = bridgeClass(env);
  if (!cls) return nullptr;
  jmethodID id = env->GetStaticMethodID(cls, "getClipboard", "()Ljava/lang/String;");
  if (!id) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    return nullptr;
  }
  jstring value = static_cast<jstring>(env->CallStaticObjectMethod(cls, id));
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    return nullptr;
  }
  if (!value) return nullptr;
  const char* utf8 = env->GetStringUTFChars(value, nullptr);
  char* copy = utf8 ? strdup(utf8) : nullptr;
  if (utf8) env->ReleaseStringUTFChars(value, utf8);
  env->DeleteLocalRef(value);
  return copy;
}

extern "C" void u1_platform_clipboard_free(char* text) { free(text); }

extern "C" int u1_platform_is_active(void) {
  JNIEnv* env = jniEnv();
  if (!env) return 0;
  jclass cls = bridgeClass(env);
  if (!cls) return 0;
  jmethodID id = env->GetStaticMethodID(cls, "isAppActive", "()Z");
  if (!id) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    return 0;
  }
  jboolean active = env->CallStaticBooleanMethod(cls, id);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    return 0;
  }
  return active == JNI_TRUE ? 1 : 0;
}

extern "C" char* u1_platform_console_log(void) {
  std::string text;
  FILE* file = std::fopen(consoleLogPath().c_str(), "rb");
  if (file) {
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    const long start = size > 16384 ? size - 16384 : 0;
    std::fseek(file, start, SEEK_SET);
    text.resize(static_cast<size_t>(size - start));
    if (!text.empty()) {
      const size_t read = std::fread(&text[0], 1, text.size(), file);
      text.resize(read);
    }
    std::fclose(file);
  }
  return strdup(text.c_str());
}

extern "C" void u1_platform_console_write(int kind, const char* text) {
  const char* prefix = "";
  switch (kind) {
    case 1:
      prefix = "[info] ";
      break;
    case 2:
      prefix = "[warn] ";
      break;
    case 3:
      prefix = "[error] ";
      break;
    default:
      break;
  }
  std::string line(prefix);
  line += text ? text : "";
  line += "\n";
  appendConsoleLog(line);
  __android_log_print(ANDROID_LOG_INFO, kTag, "%s", line.c_str());
}

extern "C" void u1_platform_console_clear(void) {
  const std::string path = consoleLogPath();
  FILE* file = std::fopen(path.c_str(), "wb");
  if (file) std::fclose(file);
}

extern "C" void u1_platform_console_name(const char* name) {
  const std::string title = name ? name : "";
  std::string dir = dataDir();
  if (!dir.empty()) {
    const std::string titlePath = dir + "/console_title.txt";
    FILE* file = std::fopen(titlePath.c_str(), "wb");
    if (file) {
      std::fwrite(title.data(), 1, title.size(), file);
      std::fclose(file);
    }
  }
  appendConsoleLog("=== " + title + " ===\n");
}

extern "C" void u1_platform_messagebox(const char* text, const char* title) {
  JNIEnv* env = jniEnv();
  if (!env) return;
  jclass cls = bridgeClass(env);
  if (!cls) return;
  jmethodID id = env->GetStaticMethodID(cls, "showMessage", "(Ljava/lang/String;Ljava/lang/String;)V");
  if (!id) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    return;
  }
  jstring jtitle = env->NewStringUTF(title && *title ? title : "UnitedOne");
  jstring jtext = env->NewStringUTF(text ? text : "");
  env->CallStaticVoidMethod(cls, id, jtitle, jtext);
  if (env->ExceptionCheck()) env->ExceptionClear();
  env->DeleteLocalRef(jtitle);
  env->DeleteLocalRef(jtext);
}

extern "C" int u1_platform_http_request(const char* method, const char* url, const char* headers,
                                        const char* body, size_t bodyLength, int timeoutMs,
                                        int* outStatus, char** outHeaders, char** outBody,
                                        size_t* outBodyLength, char** outError) {
  if (outStatus) *outStatus = 0;
  if (outHeaders) *outHeaders = nullptr;
  if (outBody) *outBody = nullptr;
  if (outBodyLength) *outBodyLength = 0;
  if (outError) *outError = nullptr;
  if (!method || !url) {
    if (outError) *outError = strdup("invalid request");
    return -1;
  }
  JNIEnv* env = jniEnv();
  if (!env) {
    if (outError) *outError = strdup("JNI unavailable");
    return -1;
  }
  jclass cls = bridgeClass(env);
  if (!cls) {
    if (outError) *outError = strdup("bridge unavailable");
    return -1;
  }
  jmethodID id = env->GetStaticMethodID(
      cls, "httpRequest",
      "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;[BI)[Ljava/lang/String;");
  if (!id) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (outError) *outError = strdup("http bridge missing");
    return -1;
  }
  jstring jmethod = env->NewStringUTF(method);
  jstring jurl = env->NewStringUTF(url);
  jstring jheaders = env->NewStringUTF(headers ? headers : "");
  jbyteArray jbody = nullptr;
  if (body && bodyLength > 0) {
    jbody = env->NewByteArray(static_cast<jsize>(bodyLength));
    env->SetByteArrayRegion(jbody, 0, static_cast<jsize>(bodyLength),
                            reinterpret_cast<const jbyte*>(body));
  }
  jobjectArray result = static_cast<jobjectArray>(
      env->CallStaticObjectMethod(cls, id, jmethod, jurl, jheaders, jbody, static_cast<jint>(timeoutMs)));
  env->DeleteLocalRef(jmethod);
  env->DeleteLocalRef(jurl);
  env->DeleteLocalRef(jheaders);
  if (jbody) env->DeleteLocalRef(jbody);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    if (outError) *outError = strdup("http request failed");
    return -1;
  }
  if (!result) {
    if (outError) *outError = strdup("http request failed");
    return -1;
  }
  auto getPart = [&](jsize index) -> std::string {
    jstring part = static_cast<jstring>(env->GetObjectArrayElement(result, index));
    if (!part) return std::string();
    const char* utf8 = env->GetStringUTFChars(part, nullptr);
    std::string copy = utf8 ? utf8 : "";
    if (utf8) env->ReleaseStringUTFChars(part, utf8);
    env->DeleteLocalRef(part);
    return copy;
  };
  const std::string okFlag = getPart(0);
  const std::string status = getPart(1);
  const std::string responseHeaders = getPart(2);
  const std::string responseBodyBase64 = getPart(3);
  const std::string errorText = getPart(4);
  env->DeleteLocalRef(result);
  if (okFlag != "1") {
    if (outError) *outError = strdup(errorText.empty() ? "request failed" : errorText.c_str());
    return -1;
  }
  if (outStatus) *outStatus = std::atoi(status.c_str());
  if (outHeaders) *outHeaders = strdup(responseHeaders.c_str());
  if (outBody) {
    // Decode base64 (the Java side encodes binary bodies so JNI strings stay valid).
    const std::string& in = responseBodyBase64;
    static const int8_t kTable[256] = {
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,62,0,0,0,63,52,53,54,55,56,57,58,59,60,61,0,0,0,0,0,0,
        0,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,0,0,0,0,0,
        0,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
    std::vector<unsigned char> out;
    out.reserve(in.size() * 3 / 4 + 4);
    int value = 0;
    int bits = -8;
    for (unsigned char ch : in) {
      if (ch == '=') break;
      const int decoded = kTable[ch];
      value = (value << 6) + decoded;
      bits += 6;
      if (bits >= 0) {
        out.push_back(static_cast<unsigned char>((value >> bits) & 0xFF));
        bits -= 8;
      }
    }
    char* buffer = static_cast<char*>(malloc(out.empty() ? 1 : out.size()));
    if (!out.empty() && buffer) memcpy(buffer, out.data(), out.size());
    *outBody = buffer;
    if (outBodyLength) *outBodyLength = out.size();
  } else if (outBodyLength) {
    *outBodyLength = 0;
  }
  return 0;
}

extern "C" void u1_platform_http_free(char* text) { free(text); }

extern "C" int u1_platform_custom_asset(const char* relativePath, const char* data, size_t size,
                                        char** outUrl, char** outError) {
  if (outUrl) *outUrl = nullptr;
  if (outError) *outError = nullptr;
  if (!relativePath || !*relativePath) {
    if (outError) *outError = strdup("invalid path");
    return 0;
  }
  std::string dir = dataDir();
  if (dir.empty()) {
    if (outError) *outError = strdup("data dir unavailable");
    return 0;
  }
  std::string relative(relativePath);
  size_t slash = relative.find_last_of('/');
  std::string name = slash == std::string::npos ? relative : relative.substr(slash + 1);
  if (name.empty()) {
    if (outError) *outError = strdup("invalid file name");
    return 0;
  }
  const std::string contentDir = dir + "/content";
  ensureDir(contentDir);
  const std::string path = contentDir + "/" + name;
  FILE* file = std::fopen(path.c_str(), "wb");
  if (!file) {
    if (outError) *outError = strdup("could not write asset");
    return 0;
  }
  if (data && size > 0) std::fwrite(data, 1, size, file);
  std::fclose(file);
  if (outUrl) *outUrl = strdup(("file://" + path).c_str());
  return 1;
}

extern "C" void u1_platform_draw_create(int id, const char* type) {
  JNIEnv* env = jniEnv();
  if (!env) return;
  jclass cls = bridgeClass(env);
  if (!cls) return;
  jmethodID mid = env->GetStaticMethodID(cls, "drawCreate", "(ILjava/lang/String;)V");
  if (!mid) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    return;
  }
  jstring jtype = env->NewStringUTF(type ? type : "Square");
  env->CallStaticVoidMethod(cls, mid, static_cast<jint>(id), jtype);
  if (env->ExceptionCheck()) env->ExceptionClear();
  env->DeleteLocalRef(jtype);
}

extern "C" void u1_platform_draw_update(int id, const char* property, const char* value) {
  JNIEnv* env = jniEnv();
  if (!env) return;
  jclass cls = bridgeClass(env);
  if (!cls) return;
  jmethodID mid = env->GetStaticMethodID(cls, "drawUpdate", "(ILjava/lang/String;Ljava/lang/String;)V");
  if (!mid) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    return;
  }
  jstring jproperty = env->NewStringUTF(property ? property : "");
  jstring jvalue = env->NewStringUTF(value ? value : "");
  env->CallStaticVoidMethod(cls, mid, static_cast<jint>(id), jproperty, jvalue);
  if (env->ExceptionCheck()) env->ExceptionClear();
  env->DeleteLocalRef(jproperty);
  env->DeleteLocalRef(jvalue);
}

extern "C" void u1_platform_draw_destroy(int id) {
  JNIEnv* env = jniEnv();
  if (!env) return;
  jclass cls = bridgeClass(env);
  if (!cls) return;
  jmethodID mid = env->GetStaticMethodID(cls, "drawDestroy", "(I)V");
  if (!mid) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    return;
  }
  env->CallStaticVoidMethod(cls, mid, static_cast<jint>(id));
  if (env->ExceptionCheck()) env->ExceptionClear();
}

extern "C" int u1_platform_ws_open(const char* url, char** outError) {
  if (outError) *outError = nullptr;
  if (!url || !*url) {
    if (outError) *outError = strdup("invalid url");
    return 0;
  }
  JNIEnv* env = jniEnv();
  if (!env) {
    if (outError) *outError = strdup("JNI unavailable");
    return 0;
  }
  jclass cls = bridgeClass(env);
  if (!cls) {
    if (outError) *outError = strdup("bridge unavailable");
    return 0;
  }
  jmethodID mid = env->GetStaticMethodID(cls, "wsOpen", "(Ljava/lang/String;)I");
  if (!mid) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (outError) *outError = strdup("websocket bridge missing");
    return 0;
  }
  jstring jurl = env->NewStringUTF(url);
  jint id = env->CallStaticIntMethod(cls, mid, jurl);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    id = 0;
  }
  env->DeleteLocalRef(jurl);
  if (id <= 0 && outError) *outError = strdup("websocket connection failed");
  return id;
}

extern "C" int u1_platform_ws_send(int id, const char* data, size_t length) {
  JNIEnv* env = jniEnv();
  if (!env) return 0;
  jclass cls = bridgeClass(env);
  if (!cls) return 0;
  jmethodID mid = env->GetStaticMethodID(cls, "wsSend", "(I[B)Z");
  if (!mid) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    return 0;
  }
  jbyteArray payload = env->NewByteArray(static_cast<jsize>(length));
  if (length > 0) {
    env->SetByteArrayRegion(payload, 0, static_cast<jsize>(length),
                            reinterpret_cast<const jbyte*>(data));
  }
  jboolean ok = env->CallStaticBooleanMethod(cls, mid, static_cast<jint>(id), payload);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    ok = JNI_FALSE;
  }
  env->DeleteLocalRef(payload);
  return ok == JNI_TRUE ? 1 : 0;
}

extern "C" void u1_platform_ws_close(int id) {
  JNIEnv* env = jniEnv();
  if (!env) return;
  jclass cls = bridgeClass(env);
  if (!cls) return;
  jmethodID mid = env->GetStaticMethodID(cls, "wsClose", "(I)V");
  if (!mid) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    return;
  }
  env->CallStaticVoidMethod(cls, mid, static_cast<jint>(id));
  if (env->ExceptionCheck()) env->ExceptionClear();
}

extern "C" int u1_platform_ws_poll(int* outId, int* outKind, char** outPayload) {
  if (outId) *outId = 0;
  if (outKind) *outKind = 0;
  if (outPayload) *outPayload = nullptr;
  JNIEnv* env = jniEnv();
  if (!env) return 0;
  jclass cls = bridgeClass(env);
  if (!cls) return 0;
  jmethodID mid = env->GetStaticMethodID(cls, "wsPoll", "()[Ljava/lang/String;");
  if (!mid) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    return 0;
  }
  jobjectArray result = static_cast<jobjectArray>(env->CallStaticObjectMethod(cls, mid));
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    return 0;
  }
  if (!result) return 0;
  auto getPart = [&](jsize index) -> std::string {
    jstring part = static_cast<jstring>(env->GetObjectArrayElement(result, index));
    if (!part) return std::string();
    const char* utf8 = env->GetStringUTFChars(part, nullptr);
    std::string copy = utf8 ? utf8 : "";
    if (utf8) env->ReleaseStringUTFChars(part, utf8);
    env->DeleteLocalRef(part);
    return copy;
  };
  const std::string idText = getPart(0);
  const std::string kindText = getPart(1);
  const std::string payload = getPart(2);
  env->DeleteLocalRef(result);
  if (outId) *outId = std::atoi(idText.c_str());
  if (outKind) *outKind = std::atoi(kindText.c_str());
  if (outPayload) *outPayload = strdup(payload.c_str());
  return 1;
}

// --- JNI methods called by com.unitedone.UnitedOneBridge -------------------

extern "C" {

JNIEXPORT void JNICALL Java_com_unitedone_UnitedOneBridge_nativeSetDataDir(JNIEnv* env, jclass,
                                                                          jstring dir) {
  if (!dir) return;
  const char* utf8 = env->GetStringUTFChars(dir, nullptr);
  u1_android_set_data_dir(utf8);
  if (utf8) env->ReleaseStringUTFChars(dir, utf8);
}

JNIEXPORT jint JNICALL Java_com_unitedone_UnitedOneBridge_nativeStart(JNIEnv* env, jclass, jint port,
                                                                     jstring token) {
  const char* utf8 = token ? env->GetStringUTFChars(token, nullptr) : nullptr;
  const int rc = u1_android_start(port, utf8);
  if (utf8) env->ReleaseStringUTFChars(token, utf8);
  return rc;
}

JNIEXPORT jint JNICALL Java_com_unitedone_UnitedOneBridge_nativeIsAttached(JNIEnv*, jclass) {
  u1_context* ctx = u1_android_context();
  return ctx && u1_is_attached(ctx) ? 1 : 0;
}

JNIEXPORT jlong JNICALL Java_com_unitedone_UnitedOneBridge_nativePlaceId(JNIEnv*, jclass) {
  u1_context* ctx = u1_android_context();
  if (!ctx || !u1_is_attached(ctx)) return 0;
  int ok = 0;
  const int64_t place = u1_place_id(ctx, &ok);
  return ok ? place : 0;
}

JNIEXPORT jint JNICALL Java_com_unitedone_UnitedOneBridge_nativeOffsetCount(JNIEnv*, jclass) {
  u1_context* ctx = u1_android_context();
  return ctx ? u1_offset_count(ctx) : 0;
}

JNIEXPORT jint JNICALL Java_com_unitedone_UnitedOneBridge_nativeGetIdentity(JNIEnv*, jclass) {
  u1_context* ctx = u1_android_context();
  return ctx ? u1_get_identity(ctx) : 0;
}

JNIEXPORT void JNICALL Java_com_unitedone_UnitedOneBridge_nativeSetIdentity(JNIEnv*, jclass,
                                                                           jint identity) {
  u1_context* ctx = u1_android_context();
  if (ctx) u1_set_identity(ctx, identity);
}

JNIEXPORT jstring JNICALL Java_com_unitedone_UnitedOneBridge_nativeAttach(JNIEnv* env, jclass) {
  u1_context* ctx = u1_android_context();
  if (!ctx) return env->NewStringUTF("context unavailable");
  if (u1_is_attached(ctx)) return nullptr;
  const int rc = u1_attach_self(ctx);
  if (rc != 0) {
    const char* message = u1_last_error(ctx);
    return env->NewStringUTF(message && *message ? message : "attach failed");
  }
  const int opcodes = u1_opcode_map_load(ctx);
  if (opcodes != 0) {
    const char* message = u1_last_error(ctx);
    return env->NewStringUTF(message && *message ? message : "opcode tables unavailable");
  }
  return nullptr;
}

JNIEXPORT jstring JNICALL Java_com_unitedone_UnitedOneBridge_nativeExecute(JNIEnv* env, jclass,
                                                                         jstring source,
                                                                         jstring chunk) {
  u1_context* ctx = u1_android_context();
  if (!ctx || !u1_is_attached(ctx)) return env->NewStringUTF("not attached");
  int ok = 0;
  const int64_t place = u1_place_id(ctx, &ok);
  if (!ok || place <= 0) return env->NewStringUTF("Join a game first — scripts run inside a game.");
  const char* src = source ? env->GetStringUTFChars(source, nullptr) : nullptr;
  const char* name = chunk ? env->GetStringUTFChars(chunk, nullptr) : nullptr;
  std::vector<char> message(4096, '\0');
  const int rc = u1_execute(ctx, src ? src : "", name && *name ? name : "=unitedone",
                            message.data(), static_cast<int>(message.size()));
  if (source) env->ReleaseStringUTFChars(source, src);
  if (chunk) env->ReleaseStringUTFChars(chunk, name);
  if (rc == 0) {
    if (message[0]) return env->NewStringUTF(message.data());
    return nullptr;
  }
  if (message[0]) return env->NewStringUTF(message.data());
  const char* error = u1_last_error(ctx);
  return env->NewStringUTF(error && *error ? error : "execution failed");
}

JNIEXPORT jstring JNICALL Java_com_unitedone_UnitedOneBridge_nativeReadFile(JNIEnv* env, jclass,
                                                                          jstring path) {
  u1_context* ctx = u1_android_context();
  if (!ctx || !path) return nullptr;
  const char* name = env->GetStringUTFChars(path, nullptr);
  char buffer[4096] = {0};
  int rc = u1_read_file(ctx, name, buffer, static_cast<int>(sizeof(buffer)));
  jstring result = nullptr;
  if (rc == 0) {
    result = env->NewStringUTF(buffer);
  } else if (rc > 0) {
    std::vector<char> dynamic(static_cast<size_t>(rc), '\0');
    rc = u1_read_file(ctx, name, dynamic.data(), rc);
    if (rc == 0) result = env->NewStringUTF(dynamic.data());
  }
  if (name) env->ReleaseStringUTFChars(path, name);
  return result;
}

JNIEXPORT jstring JNICALL Java_com_unitedone_UnitedOneBridge_nativeWriteFile(JNIEnv* env, jclass,
                                                                           jstring path,
                                                                           jstring data) {
  u1_context* ctx = u1_android_context();
  if (!ctx || !path || !data) return env->NewStringUTF("invalid arguments");
  const char* name = env->GetStringUTFChars(path, nullptr);
  const char* text = env->GetStringUTFChars(data, nullptr);
  const int rc = u1_write_file(ctx, name, text ? text : "", 0);
  env->ReleaseStringUTFChars(path, name);
  env->ReleaseStringUTFChars(data, text);
  if (rc == 0) return nullptr;
  const char* error = u1_last_error(ctx);
  return env->NewStringUTF(error && *error ? error : "write failed");
}

JNIEXPORT jstring JNICALL Java_com_unitedone_UnitedOneBridge_nativeListFiles(JNIEnv* env, jclass,
                                                                           jstring path) {
  u1_context* ctx = u1_android_context();
  if (!ctx) return nullptr;
  const char* name = path ? env->GetStringUTFChars(path, nullptr) : nullptr;
  char buffer[4096] = {0};
  int rc = u1_list_files(ctx, name ? name : "", buffer, static_cast<int>(sizeof(buffer)));
  jstring result = nullptr;
  if (rc == 0) {
    result = env->NewStringUTF(buffer);
  } else if (rc > 0) {
    std::vector<char> dynamic(static_cast<size_t>(rc), '\0');
    rc = u1_list_files(ctx, name ? name : "", dynamic.data(), rc);
    if (rc == 0) result = env->NewStringUTF(dynamic.data());
  }
  if (name) env->ReleaseStringUTFChars(path, name);
  return result;
}

JNIEXPORT jstring JNICALL Java_com_unitedone_UnitedOneBridge_nativeLastError(JNIEnv* env, jclass) {
  u1_context* ctx = u1_android_context();
  const char* error = ctx ? u1_last_error(ctx) : nullptr;
  return env->NewStringUTF(error && *error ? error : "");
}

}  // extern "C"
