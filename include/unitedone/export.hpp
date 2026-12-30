#pragma once

#if defined(_WIN32)
#if defined(UNITEDONE_BUILD_SHARED)
#define U1_API __declspec(dllexport)
#elif defined(UNITEDONE_USE_SHARED)
#define U1_API __declspec(dllimport)
#else
#define U1_API
#endif
#else
#if defined(UNITEDONE_BUILD_SHARED)
#define U1_API __attribute__((visibility("default")))
#else
#define U1_API
#endif
#endif
