/**
 * @file vtest.h
 * @brief A deliberately tiny unit-test harness (one header, no dependencies).
 *
 * Usage:
 *   static void test_something(void) { CHECK(1 + 1 == 2); CHECK_NEAR(x, 0.5, 1e-6); }
 *   int main(void) { RUN(test_something); return vtest_summary(); }
 */
#ifndef VTEST_H
#define VTEST_H

#include <math.h>
#include <stdio.h>

static int vtest_failures = 0;
static int vtest_checks = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        vtest_checks++;                                                          \
        if (!(cond)) {                                                           \
            vtest_failures++;                                                    \
            fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                                        \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                    \
    do {                                                                         \
        vtest_checks++;                                                          \
        const double a_ = (double)(a), b_ = (double)(b);                         \
        if (!(fabs(a_ - b_) <= (double)(tol))) {                                 \
            vtest_failures++;                                                    \
            fprintf(stderr, "  FAIL %s:%d: %s = %.6g, expected %.6g (tol %.3g)\n", \
                    __FILE__, __LINE__, #a, a_, b_, (double)(tol));              \
        }                                                                        \
    } while (0)

#define RUN(fn)                                                                  \
    do {                                                                         \
        const int before_ = vtest_failures;                                      \
        fn();                                                                    \
        printf("%s %s\n", vtest_failures == before_ ? "[ OK ]" : "[FAIL]", #fn); \
    } while (0)

static inline int vtest_summary(void)
{
    printf("%d checks, %d failures\n", vtest_checks, vtest_failures);
    return vtest_failures == 0 ? 0 : 1;
}

#endif
