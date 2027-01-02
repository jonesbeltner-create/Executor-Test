// Shared resolver for JNI_GetCreatedJavaVMs.
//
// The symbol lives in the ART runtime (libnativehelper.so), which is not part
// of the NDK link set. Calling it directly leaves an undefined symbol in
// libUnitedOne.so and the dynamic linker refuses to load the library, so it is
// resolved lazily through the public nativehelper stub instead.

#pragma once

#include <dlfcn.h>
#include <jni.h>

using U1GetCreatedJavaVMsFn = jint (*)(JavaVM**, jsize, jsize*);

inline U1GetCreatedJavaVMsFn u1_created_java_vms() {
  static U1GetCreatedJavaVMsFn fn = []() -> U1GetCreatedJavaVMsFn {
    const char* candidates[] = {"libnativehelper.so", "libart.so", "libnativebridge.so"};
    for (const char* name : candidates) {
      void* handle = dlopen(name, RTLD_NOW | RTLD_GLOBAL);
      if (!handle) continue;
      void* symbol = dlsym(handle, "JNI_GetCreatedJavaVMs");
      if (symbol) return reinterpret_cast<U1GetCreatedJavaVMsFn>(symbol);
    }
    return reinterpret_cast<U1GetCreatedJavaVMsFn>(dlsym(RTLD_DEFAULT, "JNI_GetCreatedJavaVMs"));
  }();
  return fn;
}
