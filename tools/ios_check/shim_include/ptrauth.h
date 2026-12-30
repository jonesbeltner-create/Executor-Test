#pragma once
#ifdef __cplusplus
extern "C" {
#endif
enum { ptrauth_key_asda = 0, ptrauth_key_function_pointer = 1 };
static inline void* ptrauth_strip(const void* pointer, int key) {
  (void)key;
  return (void*)pointer;
}
static inline void* ptrauth_sign_unauthenticated(void* pointer, int key, void* discriminator) {
  (void)key;
  (void)discriminator;
  return pointer;
}
#ifdef __cplusplus
}
#endif
