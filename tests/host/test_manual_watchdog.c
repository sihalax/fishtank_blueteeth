#include "test_manual_watchdog.h"

#include "core/manual_watchdog.h"
#include "unity.h"

/* 未启用时不触发超时 */
static void test_manual_watchdog_not_expired_when_disarmed(void)
{
    manual_watchdog_t wd;
    manual_watchdog_init(&wd, 10000U);
    TEST_ASSERT_FALSE(wd.armed);
    TEST_ASSERT_FALSE(manual_watchdog_expired(&wd, 0U));
    TEST_ASSERT_FALSE(manual_watchdog_expired(&wd, 50000U));
}

/* 边界之前不超时 */
static void test_manual_watchdog_not_expired_before_deadline(void)
{
    manual_watchdog_t wd;
    manual_watchdog_init(&wd, 10000U);
    manual_watchdog_kick(&wd, 1000U);
    TEST_ASSERT_TRUE(wd.armed);
    TEST_ASSERT_FALSE(manual_watchdog_expired(&wd, 10999U));
}

/* 到达超时边界立即触发 */
static void test_manual_watchdog_expires_at_deadline(void)
{
    manual_watchdog_t wd;
    manual_watchdog_init(&wd, 10000U);
    manual_watchdog_kick(&wd, 1000U);
    TEST_ASSERT_TRUE(manual_watchdog_expired(&wd, 11000U));
    TEST_ASSERT_TRUE(manual_watchdog_expired(&wd, 20000U));
}

/* 跨越 32 位毫秒计数器回绕点也能正确判断 */
static void test_manual_watchdog_is_wraparound_safe(void)
{
    manual_watchdog_t wd;
    manual_watchdog_init(&wd, 10000U);
    manual_watchdog_kick(&wd, 0xFFFFF000U);
    TEST_ASSERT_FALSE(manual_watchdog_expired(&wd, 0xFFFFF000U + 9999U));
    TEST_ASSERT_TRUE(manual_watchdog_expired(&wd, 0xFFFFF000U + 10000U));
}

/* 撤防后停止触发超时 */
static void test_manual_watchdog_disarm_stops_expiration(void)
{
    manual_watchdog_t wd;
    manual_watchdog_init(&wd, 10000U);
    manual_watchdog_kick(&wd, 100U);
    manual_watchdog_disarm(&wd);
    TEST_ASSERT_FALSE(wd.armed);
    TEST_ASSERT_FALSE(manual_watchdog_expired(&wd, 50000U));
}

void register_manual_watchdog_tests(void)
{
    RUN_TEST(test_manual_watchdog_not_expired_when_disarmed);
    RUN_TEST(test_manual_watchdog_not_expired_before_deadline);
    RUN_TEST(test_manual_watchdog_expires_at_deadline);
    RUN_TEST(test_manual_watchdog_is_wraparound_safe);
    RUN_TEST(test_manual_watchdog_disarm_stops_expiration);
}
