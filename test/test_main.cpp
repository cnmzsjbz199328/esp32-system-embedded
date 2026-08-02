#include <unity.h>
#include "core/constants.h"

void setUp(void) {}
void tearDown(void) {}

void test_constants(void) {
    TEST_ASSERT_EQUAL_FLOAT(3.14159265, (float)core::PI);
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_constants);
    return UNITY_END();
}
