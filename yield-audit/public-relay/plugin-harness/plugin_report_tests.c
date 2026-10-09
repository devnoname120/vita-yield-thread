#include "plugin_report.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void fill_stats(HarnessStats *stats, uint64_t base)
{
    *stats = (HarnessStats){
        .minimum = base,
        .median = base + 1,
        .p95 = base + 2,
        .p99 = base + 3,
        .maximum = base + 4,
        .sum = (base + 2) * 5,
        .mean = base + 2,
    };
}

static PluginHarnessReport make_report(void)
{
    PluginHarnessReport report = {0};
    strcpy(report.observed_plugin_source_sha256,
           "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    report.tests[0] = (PluginHarnessTestResult){
        .name = "negative \"error\"",
        .passed = 1,
        .expected = -28675,
        .observed = -28675,
        .mismatch = SIZE_MAX,
    };
    report.test_count = 1;
    report.owner_run_count = VYRP_MAX_OWNER_RUNS;
    for (unsigned run = 0; run < VYRP_MAX_OWNER_RUNS; ++run) {
        PluginOwnerRun *owner = &report.owner_runs[run];
        owner->owners = run + 1;
        owner->rounds = 2;
        owner->passed = 1;
        owner->mismatch = SIZE_MAX;
        owner->live_peak = run + 1;
        owner->operations = (run + 1) * 2;
        owner->total_wall_us = 100 + run;
        owner->operations_per_second = 1000 + run;
        owner->trace_count = owner->operations;
        owner->first_call_count = run + 1;
        owner->steady_count = owner->operations;
        fill_stats(&owner->steady, 10 + run);
        for (unsigned i = 0; i < owner->owners; ++i) {
            owner->first_call_us[i] = 20 + i;
            owner->completions[i] = 2;
        }
        for (size_t i = 0; i < owner->trace_count; ++i)
            owner->trace[i] = (uint8_t)(i % owner->owners);
    }
    report.direct_first_us = 50;
    report.hooked_first_us = 75;
    fill_stats(&report.baseline, 1);
    fill_stats(&report.tls_lookup, 2);
    fill_stats(&report.thread_id, 3);
    fill_stats(&report.direct_steady, 4);
    fill_stats(&report.hooked_steady, 5);
    fill_stats(&report.delay2, 6);
    fill_stats(&report.delay200, 200);
    report.baseline_count = 5;
    report.tls_lookup_count = 5;
    report.thread_id_count = 5;
    report.direct_steady_count = 5;
    report.hooked_steady_count = 5;
    report.delay2_count = 5;
    report.delay200_count = 5;
    return report;
}

int main(void)
{
    const char *identity = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    assert(vyrp_identity_matches(identity, identity));
    assert(!vyrp_identity_matches(identity,
        "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"));
    assert(!vyrp_identity_matches("short", identity));
    assert(!vyrp_identity_matches(NULL, identity));

    PluginHarnessReport report = make_report();
    assert(vyrp_report_passed(&report));

    char json[VYRP_JSON_CAPACITY];
    assert(vyrp_format_report(&report, json, sizeof(json)) == 0);
    assert(strstr(json, "\"title_id\":\"VYRP00001\""));
    assert(strstr(json, "\"expected_plugin_source_sha256\":"));
    assert(strstr(json, "\"observed_plugin_source_sha256\":\"aaaaaaaa"));
    assert(strstr(json, "\"primary_error\":0"));
    assert(strstr(json, "\"expected\":-28675,\"observed\":-28675"));
    assert(strstr(json, "negative \\\"error\\\""));
    assert(strstr(json, "\"owners\":4"));
    assert(strstr(json, "\"trace\":[0,1,2,3,0,1,2,3]"));
    assert(strstr(json, "\"hooked_first_us\":75"));
    assert(strstr(json, "\"delay_request_2us\":"));
    assert(strstr(json, "\"delay_request_200us\":"));

    char summary[8192];
    assert(vyrp_format_summary(&report, summary, sizeof(summary)) == 0);
    assert(strstr(summary, "Overall: PASS"));
    assert(strstr(summary, "owners=4"));

    char tiny[16];
    assert(vyrp_format_report(&report, tiny, sizeof(tiny)) == VYRP_ERROR_REPORT);

    report.owner_runs[0].trace_count = VYRP_MAX_TRACE + 1;
    assert(vyrp_format_report(&report, json, sizeof(json)) == VYRP_ERROR_ARGUMENT);
    report.owner_runs[0].trace_count = 2;
    report.owner_runs[0].owners = VYRP_MAX_OWNERS + 1;
    assert(vyrp_format_summary(&report, summary, sizeof(summary)) == VYRP_ERROR_ARGUMENT);
    report.owner_runs[0].owners = 1;
    report.tests[0].name = NULL;
    assert(!vyrp_report_passed(&report));

    puts(json);
    fputs("Plugin report PASS\n", stderr);
    return 0;
}
