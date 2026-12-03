/* A check prints one line, ok or FAIL, and counts failures; TEST_MAIN runs the listed tests. */
#ifndef TEST_H
#define TEST_H
#include <stdio.h>
#include <stdlib.h>

extern int g_failures;

#define CHECK(name, ok, ...)                                                                                 \
  do {                                                                                                       \
    int ok_ = (ok);                                                                                          \
    printf("%s %s", ok_ ? "ok  " : "FAIL", name);                                                            \
    if (!ok_) {                                                                                              \
      printf(": ");                                                                                          \
      printf(__VA_ARGS__);                                                                                   \
      g_failures++;                                                                                          \
    }                                                                                                        \
    printf("\n");                                                                                            \
  } while (0)

typedef void (*TestFn)(void);

#define TEST_MAIN(...)                                                                                       \
  int g_failures;                                                                                            \
  int main(void) {                                                                                           \
    static const TestFn tests[] = {__VA_ARGS__};                                                             \
    int n = (int)(sizeof(tests) / sizeof(tests[0]));                                                         \
    for (int i = 0; i < n; i++) {                                                                            \
      tests[i]();                                                                                            \
    }                                                                                                        \
    printf("\n%d tests, %d failures\n", n, g_failures);                                                      \
    return g_failures ? 1 : 0;                                                                               \
  }
#endif
