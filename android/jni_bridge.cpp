#include <jni.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "unitedone/c_api.h"

namespace {

u1_context* contextFrom(jlong handle) {
  return reinterpret_cast<u1_context*>(static_cast<intptr_t>(handle));
}

std::string toStd(JNIEnv* env, jstring value) {
  if (!value) return {};
  const char* chars = env->GetStringUTFChars(value, nullptr);
  std::string out = chars ? chars : "";
  if (chars) env->ReleaseStringUTFChars(value, chars);
  return out;
}

jstring toJstring(JNIEnv* env, const std::string& value) {
  return env->NewStringUTF(value.c_str());
}

jstring errorOrNull(JNIEnv* env, u1_context* ctx) {
  const char* message = u1_last_error(ctx);
  if (!message || !*message) return nullptr;
  return toJstring(env, message);
}

}  // namespace

extern "C" {

JNIEXPORT jlong JNICALL Java_com_unitedone_core_UnitedOneNative_nativeCreate(JNIEnv*, jclass) {
  return static_cast<jlong>(reinterpret_cast<intptr_t>(u1_create()));
}

JNIEXPORT void JNICALL Java_com_unitedone_core_UnitedOneNative_nativeDestroy(JNIEnv*, jclass,
                                                                            jlong handle) {
  u1_destroy(contextFrom(handle));
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeLoadOffsetsJson(
    JNIEnv* env, jclass, jlong handle, jstring json) {
  u1_context* ctx = contextFrom(handle);
  const int rc = u1_load_offsets_json(ctx, toStd(env, json).c_str());
  return rc == 0 ? nullptr : errorOrNull(env, ctx);
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeOffsetsJson(
    JNIEnv* env, jclass, jlong handle) {
  const char* json = u1_offsets_json(contextFrom(handle));
  return json ? toJstring(env, json) : nullptr;
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeAttachPid(
    JNIEnv* env, jclass, jlong handle, jint pid) {
  u1_context* ctx = contextFrom(handle);
  const int rc = u1_attach_pid(ctx, pid);
  return rc == 0 ? nullptr : errorOrNull(env, ctx);
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeAttachSelf(
    JNIEnv* env, jclass, jlong handle) {
  u1_context* ctx = contextFrom(handle);
  const int rc = u1_attach_self(ctx);
  return rc == 0 ? nullptr : errorOrNull(env, ctx);
}

JNIEXPORT jboolean JNICALL Java_com_unitedone_core_UnitedOneNative_nativeIsAttached(
    JNIEnv*, jclass, jlong handle) {
  return u1_is_attached(contextFrom(handle)) != 0 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jlong JNICALL Java_com_unitedone_core_UnitedOneNative_nativeMainBase(JNIEnv*, jclass,
                                                                              jlong handle) {
  return static_cast<jlong>(u1_main_base(contextFrom(handle)));
}

JNIEXPORT jlong JNICALL Java_com_unitedone_core_UnitedOneNative_nativeDataModel(JNIEnv*, jclass,
                                                                               jlong handle) {
  return static_cast<jlong>(u1_datamodel(contextFrom(handle)));
}

JNIEXPORT jlong JNICALL Java_com_unitedone_core_UnitedOneNative_nativeScriptContext(
    JNIEnv*, jclass, jlong handle) {
  return static_cast<jlong>(u1_script_context(contextFrom(handle)));
}

JNIEXPORT jlong JNICALL Java_com_unitedone_core_UnitedOneNative_nativePlaceId(JNIEnv*, jclass,
                                                                             jlong handle) {
  return static_cast<jlong>(u1_place_id(contextFrom(handle), nullptr));
}

JNIEXPORT jboolean JNICALL Java_com_unitedone_core_UnitedOneNative_nativeGameLoaded(
    JNIEnv*, jclass, jlong handle) {
  return u1_game_loaded(contextFrom(handle), nullptr) != 0 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeInstanceName(
    JNIEnv* env, jclass, jlong handle, jlong instance) {
  u1_context* ctx = contextFrom(handle);
  char buffer[512] = {0};
  int rc = u1_instance_name(ctx, static_cast<uint64_t>(instance), buffer,
                            static_cast<int>(sizeof(buffer)));
  if (rc == 0) return toJstring(env, buffer);
  if (rc > 0) {
    std::vector<char> dynamic(static_cast<size_t>(rc), '\0');
    rc = u1_instance_name(ctx, static_cast<uint64_t>(instance), dynamic.data(), rc);
    if (rc == 0) return toJstring(env, dynamic.data());
  }
  return nullptr;
}

JNIEXPORT jlong JNICALL Java_com_unitedone_core_UnitedOneNative_nativeInstanceParent(
    JNIEnv*, jclass, jlong handle, jlong instance) {
  return static_cast<jlong>(u1_instance_parent(contextFrom(handle),
                                               static_cast<uint64_t>(instance)));
}

JNIEXPORT jlongArray JNICALL Java_com_unitedone_core_UnitedOneNative_nativeInstanceChildren(
    JNIEnv* env, jclass, jlong handle, jlong instance) {
  u1_context* ctx = contextFrom(handle);
  const int count = u1_instance_children(ctx, static_cast<uint64_t>(instance), nullptr, 0);
  if (count <= 0) return env->NewLongArray(0);
  std::vector<uint64_t> children(static_cast<size_t>(count));
  const int written =
      u1_instance_children(ctx, static_cast<uint64_t>(instance), children.data(), count);
  jlongArray array = env->NewLongArray(written > 0 ? written : 0);
  if (array && written > 0) {
    std::vector<jlong> values(static_cast<size_t>(written));
    for (int i = 0; i < written; ++i) values[static_cast<size_t>(i)] = static_cast<jlong>(children[static_cast<size_t>(i)]);
    env->SetLongArrayRegion(array, 0, written, values.data());
  }
  return array;
}

JNIEXPORT jlong JNICALL Java_com_unitedone_core_UnitedOneNative_nativeFindFirstChild(
    JNIEnv* env, jclass, jlong handle, jlong instance, jstring name, jboolean recursive) {
  return static_cast<jlong>(u1_find_first_child(contextFrom(handle),
                                                static_cast<uint64_t>(instance),
                                                toStd(env, name).c_str(),
                                                recursive ? 1 : 0));
}

JNIEXPORT jint JNICALL Java_com_unitedone_core_UnitedOneNative_nativeTaskJobCount(JNIEnv*, jclass,
                                                                                  jlong handle) {
  return static_cast<jint>(u1_task_job_count(contextFrom(handle)));
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeTaskJobName(
    JNIEnv* env, jclass, jlong handle, jint index) {
  char buffer[256] = {0};
  const int rc = u1_task_job_name(contextFrom(handle), index, buffer,
                                  static_cast<int>(sizeof(buffer)));
  return rc == 0 ? toJstring(env, buffer) : nullptr;
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeExecute(
    JNIEnv* env, jclass, jlong handle, jstring source, jstring chunkName) {
  u1_context* ctx = contextFrom(handle);
  char message[1024] = {0};
  const int rc = u1_execute(ctx, toStd(env, source).c_str(), toStd(env, chunkName).c_str(),
                            message, static_cast<int>(sizeof(message)));
  if (rc == 0) return nullptr;
  if (message[0]) return toJstring(env, message);
  return errorOrNull(env, ctx);
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeSetIdentity(
    JNIEnv* env, jclass, jlong handle, jint identity) {
  u1_context* ctx = contextFrom(handle);
  const int rc = u1_set_identity(ctx, identity);
  return rc == 0 ? nullptr : errorOrNull(env, ctx);
}

JNIEXPORT jint JNICALL Java_com_unitedone_core_UnitedOneNative_nativeGetIdentity(JNIEnv*, jclass,
                                                                                 jlong handle) {
  return static_cast<jint>(u1_get_identity(contextFrom(handle)));
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeSetWorkspace(
    JNIEnv* env, jclass, jlong handle, jstring directory) {
  u1_context* ctx = contextFrom(handle);
  const int rc = u1_set_workspace(ctx, toStd(env, directory).c_str());
  return rc == 0 ? nullptr : errorOrNull(env, ctx);
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeReadFile(
    JNIEnv* env, jclass, jlong handle, jstring path) {
  u1_context* ctx = contextFrom(handle);
  const std::string nativePath = toStd(env, path);
  char buffer[4096] = {0};
  int rc = u1_read_file(ctx, nativePath.c_str(), buffer, static_cast<int>(sizeof(buffer)));
  if (rc == 0) return toJstring(env, buffer);
  if (rc > 0) {
    std::vector<char> dynamic(static_cast<size_t>(rc), '\0');
    rc = u1_read_file(ctx, nativePath.c_str(), dynamic.data(), rc);
    if (rc == 0) return toJstring(env, dynamic.data());
  }
  return nullptr;
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeWriteFile(
    JNIEnv* env, jclass, jlong handle, jstring path, jstring data, jboolean append) {
  u1_context* ctx = contextFrom(handle);
  const int rc = u1_write_file(ctx, toStd(env, path).c_str(), toStd(env, data).c_str(),
                               append ? 1 : 0);
  return rc == 0 ? nullptr : errorOrNull(env, ctx);
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeDeleteFile(
    JNIEnv* env, jclass, jlong handle, jstring path) {
  u1_context* ctx = contextFrom(handle);
  const int rc = u1_delete_file(ctx, toStd(env, path).c_str());
  return rc == 0 ? nullptr : errorOrNull(env, ctx);
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeMakeFolder(
    JNIEnv* env, jclass, jlong handle, jstring path) {
  u1_context* ctx = contextFrom(handle);
  const int rc = u1_make_folder(ctx, toStd(env, path).c_str());
  return rc == 0 ? nullptr : errorOrNull(env, ctx);
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeDeleteFolder(
    JNIEnv* env, jclass, jlong handle, jstring path) {
  u1_context* ctx = contextFrom(handle);
  const int rc = u1_delete_folder(ctx, toStd(env, path).c_str());
  return rc == 0 ? nullptr : errorOrNull(env, ctx);
}

JNIEXPORT jint JNICALL Java_com_unitedone_core_UnitedOneNative_nativeFileExists(
    JNIEnv* env, jclass, jlong handle, jstring path) {
  int isFolder = 0;
  const int rc = u1_file_exists(contextFrom(handle), toStd(env, path).c_str(), &isFolder);
  if (rc == 1 && isFolder) return 2;
  return rc;
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeListFiles(
    JNIEnv* env, jclass, jlong handle, jstring path) {
  u1_context* ctx = contextFrom(handle);
  const std::string nativePath = toStd(env, path);
  char buffer[4096] = {0};
  int rc = u1_list_files(ctx, nativePath.c_str(), buffer, static_cast<int>(sizeof(buffer)));
  if (rc == 0) return toJstring(env, buffer);
  if (rc > 0) {
    std::vector<char> dynamic(static_cast<size_t>(rc), '\0');
    rc = u1_list_files(ctx, nativePath.c_str(), dynamic.data(), rc);
    if (rc == 0) return toJstring(env, dynamic.data());
  }
  return nullptr;
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeSetClipboard(
    JNIEnv* env, jclass, jlong handle, jstring text) {
  u1_context* ctx = contextFrom(handle);
  const int rc = u1_set_clipboard(ctx, toStd(env, text).c_str());
  return rc == 0 ? nullptr : errorOrNull(env, ctx);
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeGetClipboard(
    JNIEnv* env, jclass, jlong handle) {
  char buffer[4096] = {0};
  const int rc = u1_get_clipboard(contextFrom(handle), buffer, static_cast<int>(sizeof(buffer)));
  return rc == 0 ? toJstring(env, buffer) : nullptr;
}

JNIEXPORT jstring JNICALL Java_com_unitedone_core_UnitedOneNative_nativeHttpRequest(
    JNIEnv* env, jclass, jlong handle, jstring method, jstring url, jstring headersJson,
    jstring body) {
  u1_context* ctx = contextFrom(handle);
  const std::string nativeMethod = toStd(env, method);
  const std::string nativeUrl = toStd(env, url);
  const std::string nativeHeaders = toStd(env, headersJson);
  const std::string nativeBody = toStd(env, body);
  char buffer[4096] = {0};
  int rc = u1_http_request(ctx, nativeMethod.c_str(), nativeUrl.c_str(),
                           nativeHeaders.empty() ? nullptr : nativeHeaders.c_str(),
                           nativeBody.empty() ? nullptr : nativeBody.c_str(), buffer,
                           static_cast<int>(sizeof(buffer)));
  if (rc == 0) return toJstring(env, buffer);
  if (rc > 0) {
    std::vector<char> dynamic(static_cast<size_t>(rc), '\0');
    rc = u1_http_request(ctx, nativeMethod.c_str(), nativeUrl.c_str(),
                         nativeHeaders.empty() ? nullptr : nativeHeaders.c_str(),
                         nativeBody.empty() ? nullptr : nativeBody.c_str(), dynamic.data(), rc);
    if (rc == 0) return toJstring(env, dynamic.data());
  }
  return nullptr;
}

}  // extern "C"
