// The Dawn SDK's Tint headers include "src/utils/compiler.h", which the SDK
// archive does not ship. These are the only macros of it they reference.
#ifndef SRC_UTILS_COMPILER_H_
#define SRC_UTILS_COMPILER_H_

#if defined(__clang__)
#define DAWN_LIKELY(x) __builtin_expect(!!(x), 1)
#define DAWN_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define DAWN_UNSAFE_BUFFERS(...)             \
  _Pragma("clang unsafe_buffer_usage begin") \
  __VA_ARGS__                                \
  _Pragma("clang unsafe_buffer_usage end")
#else
#define DAWN_LIKELY(x) (x)
#define DAWN_UNLIKELY(x) (x)
#define DAWN_UNSAFE_BUFFERS(...) __VA_ARGS__
#endif

#endif  // SRC_UTILS_COMPILER_H_
