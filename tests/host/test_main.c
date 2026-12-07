#include "test_manual_watchdog.h"
#include "test_state_machine.h"
#include "unity.h"

int main(void)
{
    UNITY_BEGIN();
    register_state_machine_tests();
    register_manual_watchdog_tests();
    return UNITY_END();
}
