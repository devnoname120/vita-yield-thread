#include "plugin_tests.h"

#include <psp2/io/fcntl.h>
#include <psp2/kernel/threadmgr/thread.h>

#include <string.h>

#define REPORT_JSON "ux0:/data/vita-yield-plugin-results.json"
#define REPORT_JSON_TMP "ux0:/data/vita-yield-plugin-results.json.tmp"
#define REPORT_JSON_BACKUP "ux0:/data/vita-yield-plugin-results.json.bak"
#define REPORT_TEXT "ux0:/data/vita-yield-plugin-summary.txt"
#define REPORT_TEXT_TMP "ux0:/data/vita-yield-plugin-summary.txt.tmp"
#define REPORT_TEXT_BACKUP "ux0:/data/vita-yield-plugin-summary.txt.bak"
#define COORDINATOR_STACK_SIZE 0x80000
#define COORDINATOR_TIMEOUT_US 180000000U
#define SUMMARY_CAPACITY 16384

static PluginHarnessReport report;
static char json_buffer[VYRP_JSON_CAPACITY];
static char summary_buffer[SUMMARY_CAPACITY];

typedef struct CoordinatorArguments {
    PluginHarnessReport *report;
} CoordinatorArguments;

static int coordinator_entry(SceSize bytes, void *arguments)
{
    if (bytes != sizeof(CoordinatorArguments) || !arguments)
        return VYRP_ERROR_ARGUMENT;
    CoordinatorArguments context;
    memcpy(&context, arguments, sizeof(context));
    return vyrp_run_device_tests(context.report);
}

static int write_all(SceUID file, const char *data, size_t length)
{
    size_t offset = 0;
    while (offset < length) {
        SceSSize written = sceIoWrite(file, data + offset, length - offset);
        if (written < 0)
            return (int)written;
        if (written == 0)
            return VYRP_ERROR_REPORT;
        offset += (size_t)written;
    }
    return 0;
}

static int replace_file(const char *temporary, const char *final,
                        const char *backup)
{
    int promoted = sceIoRename(temporary, final);
    if (promoted >= 0)
        return 0;
    sceIoRemove(backup);
    int saved = sceIoRename(final, backup);
    if (saved < 0)
        return promoted;
    promoted = sceIoRename(temporary, final);
    if (promoted < 0) {
        int restored = sceIoRename(backup, final);
        return restored < 0 ? restored : promoted;
    }
    sceIoRemove(backup);
    return 0;
}

static int publish_file(const char *temporary, const char *final,
                        const char *backup, const char *data, size_t length)
{
    sceIoRemove(temporary);
    SceUID file = sceIoOpen(temporary, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC,
                            0666);
    if (file < 0)
        return file;
    int result = write_all(file, data, length);
    int closed = sceIoClose(file);
    if (result == 0 && closed < 0)
        result = closed;
    if (result < 0)
        return result;
    return replace_file(temporary, final, backup);
}

int main(void)
{
    memset(&report, 0, sizeof(report));
    PluginHarnessReport failure_report;
    PluginHarnessReport *report_to_write = &report;
    CoordinatorArguments arguments = {.report = &report};
    SceUID coordinator = sceKernelCreateThread("VYRP coordinator",
                                                coordinator_entry,
                                                VYRP_TEST_PRIORITY,
                                                COORDINATOR_STACK_SIZE, 0,
                                                VYRP_TEST_AFFINITY_MASK,
                                                NULL);
    int started = 0;
    if (coordinator < 0) {
        report.fatal_error = coordinator;
    } else {
        int result = sceKernelStartThread(coordinator, sizeof(arguments),
                                          &arguments);
        if (result < 0) {
            report.fatal_error = result;
        } else {
            started = 1;
            int status = 0;
            SceUInt timeout = COORDINATOR_TIMEOUT_US;
            result = sceKernelWaitThreadEnd(coordinator, &status, &timeout);
            if (result < 0) {
                memset(&failure_report, 0, sizeof(failure_report));
                failure_report.fatal_error = result;
                report_to_write = &failure_report;
            }
            if (result >= 0 && status < 0 && !report.fatal_error)
                report.fatal_error = status;
            if (result >= 0)
                started = 0;
        }
        if (!started) {
            int deleted = sceKernelDeleteThread(coordinator);
            if (deleted < 0 && !report.fatal_error)
                report.fatal_error = deleted;
        }
    }

    int json_result = vyrp_format_report(report_to_write, json_buffer,
                                         sizeof(json_buffer));
    int summary_result = vyrp_format_summary(report_to_write, summary_buffer,
                                             sizeof(summary_buffer));
    int json_write = json_result < 0 ? json_result :
        publish_file(REPORT_JSON_TMP, REPORT_JSON, REPORT_JSON_BACKUP,
                     json_buffer, strlen(json_buffer));
    int summary_write = summary_result < 0 ? summary_result :
        publish_file(REPORT_TEXT_TMP, REPORT_TEXT, REPORT_TEXT_BACKUP,
                     summary_buffer, strlen(summary_buffer));
    return vyrp_report_passed(report_to_write) && json_write == 0 &&
           summary_write == 0 ? 0 : 1;
}
