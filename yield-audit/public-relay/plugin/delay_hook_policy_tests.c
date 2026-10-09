#include "delay_hook_policy.h"

#include <assert.h>
#include <stdio.h>

typedef struct FakeBackend {
    int original_result;
    int yield_result;
    VitaYieldDisposition yield_disposition;
    int original_calls;
    int yield_calls;
    unsigned original_argument;
} FakeBackend;

static int fake_original(unsigned usec, void *context)
{
    FakeBackend *fake = context;
    ++fake->original_calls;
    fake->original_argument = usec;
    return fake->original_result;
}

static int fake_yield(VitaYieldDisposition *disposition, void *context)
{
    FakeBackend *fake = context;
    ++fake->yield_calls;
    *disposition = fake->yield_disposition;
    return fake->yield_result;
}

static void test_non_one_continues(void)
{
    FakeBackend fake = {.original_result = 73};
    assert(vyrHookDelay(200, 0, fake_original, fake_yield, &fake) == 73);
    assert(fake.original_calls == 1);
    assert(fake.original_argument == 200);
    assert(fake.yield_calls == 0);
}

static void test_recursion_continues(void)
{
    FakeBackend fake = {.original_result = 19};
    assert(vyrHookDelay(1, 1, fake_original, fake_yield, &fake) == 19);
    assert(fake.original_calls == 1);
    assert(fake.original_argument == 1);
    assert(fake.yield_calls == 0);
}

static void test_success_uses_relay(void)
{
    FakeBackend fake = {
        .yield_result = VYR_OK,
        .yield_disposition = VYR_COMPLETED,
    };
    assert(vyrHookDelay(1, 0, fake_original, fake_yield, &fake) == VYR_OK);
    assert(fake.original_calls == 0);
    assert(fake.yield_calls == 1);
}

static void test_not_started_failure_continues(void)
{
    FakeBackend fake = {
        .original_result = 31,
        .yield_result = -9000,
        .yield_disposition = VYR_NOT_STARTED,
    };
    assert(vyrHookDelay(1, 0, fake_original, fake_yield, &fake) == 31);
    assert(fake.original_calls == 1);
    assert(fake.original_argument == 1);
    assert(fake.yield_calls == 1);
}

static void test_completed_failure_does_not_double_block(void)
{
    FakeBackend fake = {
        .yield_result = -9000,
        .yield_disposition = VYR_COMPLETED,
    };
    assert(vyrHookDelay(1, 0, fake_original, fake_yield, &fake) == -9000);
    assert(fake.original_calls == 0);
    assert(fake.yield_calls == 1);
}

static void test_indeterminate_failure_does_not_double_block(void)
{
    FakeBackend fake = {
        .yield_result = -9001,
        .yield_disposition = VYR_INDETERMINATE,
    };
    assert(vyrHookDelay(1, 0, fake_original, fake_yield, &fake) == -9001);
    assert(fake.original_calls == 0);
    assert(fake.yield_calls == 1);
}

static void test_invalid_callbacks(void)
{
    FakeBackend fake = {0};
    assert(vyrHookDelay(1, 0, NULL, fake_yield, &fake) == VYR_ARGUMENT);
    assert(vyrHookDelay(1, 0, fake_original, NULL, &fake) == VYR_ARGUMENT);
}

int main(void)
{
    test_non_one_continues();
    test_recursion_continues();
    test_success_uses_relay();
    test_not_started_failure_continues();
    test_completed_failure_does_not_double_block();
    test_indeterminate_failure_does_not_double_block();
    test_invalid_callbacks();
    puts("Delay hook policy PASS");
    return 0;
}
