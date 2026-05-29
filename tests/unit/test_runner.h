#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int _test_pass = 0, _test_fail = 0;

#define ASSERT_EQ(a, b) do { \
    if ((a) == (b)) { _test_pass++; } \
    else { fprintf(stderr, "FAIL %s:%d: expected %lld got %lld\n", \
           __FILE__, __LINE__, (long long)(b), (long long)(a)); _test_fail++; } \
} while(0)

#define ASSERT_NE(a, b) do { \
    if ((a) != (b)) { _test_pass++; } \
    else { fprintf(stderr, "FAIL %s:%d: expected != %lld\n", \
           __FILE__, __LINE__, (long long)(b)); _test_fail++; } \
} while(0)

#define TEST_SUMMARY() do { \
    printf("Results: %d passed, %d failed\n", _test_pass, _test_fail); \
    return _test_fail > 0 ? 1 : 0; \
} while(0)
