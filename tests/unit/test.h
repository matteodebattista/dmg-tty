#ifndef DMG_TEST_H
#define DMG_TEST_H

/* Minimal dependency-free test harness: CHECK*, RUN, and an exit code. */

#include <stdio.h>

static int test_failures;
static int test_checks;

#define CHECK(cond)                                                          \
    do {                                                                     \
        test_checks++;                                                       \
        if (!(cond)) {                                                       \
            test_failures++;                                                 \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
        }                                                                    \
    } while (0)

#define CHECK_EQ(actual, expected)                                           \
    do {                                                                     \
        const long long a_ = (long long)(actual), e_ = (long long)(expected);\
        test_checks++;                                                       \
        if (a_ != e_) {                                                      \
            test_failures++;                                                 \
            printf("  FAIL %s:%d: %s == 0x%llX, expected 0x%llX\n",          \
                   __FILE__, __LINE__, #actual, a_, e_);                     \
        }                                                                    \
    } while (0)

#define RUN(fn)                                                              \
    do {                                                                     \
        printf("%s\n", #fn);                                                 \
        fn();                                                                \
    } while (0)

#define TEST_SUMMARY()                                                       \
    (printf("%d checks, %d failures\n", test_checks, test_failures),         \
     test_failures ? 1 : 0)

#endif
