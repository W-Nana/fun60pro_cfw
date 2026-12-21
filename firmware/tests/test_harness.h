#ifndef CFW_TEST_HARNESS_H
#define CFW_TEST_HARNESS_H

#include <stdio.h>
#include <stdlib.h>

/* 輕量、零第三方相依的 C 單元測試巨集 */
static int g_tests_run = 0;
static int g_tests_failed = 0;

#define CFW_ASSERT_TRUE(expr)                                                                      \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            fprintf(stderr, "  [FAIL] %s:%d: 條件不成立: %s\n", __FILE__, __LINE__, #expr);        \
            g_tests_failed++;                                                                      \
            return;                                                                                \
        }                                                                                          \
    } while (0)

#define CFW_ASSERT_EQ_UINT(expected, actual)                                                       \
    do {                                                                                           \
        unsigned long long _exp = (unsigned long long)(expected);                                  \
        unsigned long long _act = (unsigned long long)(actual);                                    \
        if (_exp != _act) {                                                                        \
            fprintf(stderr, "  [FAIL] %s:%d: 預期 %llu，實際 %llu (%s)\n", __FILE__, __LINE__,     \
                    _exp, _act, #actual);                                                          \
            g_tests_failed++;                                                                      \
            return;                                                                                \
        }                                                                                          \
    } while (0)

#define CFW_ASSERT_EQ_INT(expected, actual)                                                        \
    do {                                                                                           \
        long long _exp = (long long)(expected);                                                    \
        long long _act = (long long)(actual);                                                      \
        if (_exp != _act) {                                                                        \
            fprintf(stderr, "  [FAIL] %s:%d: 預期 %lld，實際 %lld (%s)\n", __FILE__, __LINE__,     \
                    _exp, _act, #actual);                                                          \
            g_tests_failed++;                                                                      \
            return;                                                                                \
        }                                                                                          \
    } while (0)

#define CFW_RUN_TEST(fn)                                                                           \
    do {                                                                                           \
        int _before = g_tests_failed;                                                              \
        g_tests_run++;                                                                             \
        fn();                                                                                      \
        if (g_tests_failed == _before) {                                                           \
            printf("  [PASS] %s\n", #fn);                                                          \
        }                                                                                          \
    } while (0)

#define CFW_TEST_SUMMARY()                                                                         \
    do {                                                                                           \
        printf("測試結果：共執行 %d 項，失敗 %d 項\n", g_tests_run, g_tests_failed);               \
        return (g_tests_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;                                \
    } while (0)

#endif /* CFW_TEST_HARNESS_H */
