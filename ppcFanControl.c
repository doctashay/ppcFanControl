#include "ppcFanControlCore.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(FILE *stream)
{
    fprintf(stream,
        "usage:\n"
        "  ppcFanControl list\n"
        "  ppcFanControl dump\n"
        "  ppcFanControl set [--allow-pump] <control-id|alias> <rpm>\n");
}

static void print_result(const pfc_set_result_t *result)
{
    printf("set control %d (%s)\n",
        result->control.control_id,
        result->control.location[0] ? result->control.location : "(unknown)");
    printf("  requested: %d rpm\n", result->requested);
    printf("  clamped:   %d rpm\n", result->clamped);
    printf("  plugin:    0x%08x\n", result->plugin_result);
    printf("  now:       current=%d target=%d min=%d max=%d\n",
        result->control.current_value,
        result->control.target_value,
        result->control.min_value,
        result->control.max_value);
    if (result->control.raw_found) {
        printf("  raw:       current=%d target=%d\n",
            result->control.raw_current_value,
            result->control.raw_target_value);
    }
}

int main(int argc, char **argv)
{
    pfc_control_t *controls = NULL;
    size_t control_count = 0;
    int allow_pump = 0;
    int argi = 1;
    int status = 1;
    const char *command;
    char error_buffer[256];

    if (argc < 2) {
        usage(stderr);
        return 1;
    }

    while (argi < argc && argv[argi][0] == '-') {
        if (strcmp(argv[argi], "--allow-pump") == 0) {
            allow_pump = 1;
        } else {
            usage(stderr);
            return 1;
        }
        ++argi;
    }

    if (argi >= argc) {
        usage(stderr);
        return 1;
    }

    command = argv[argi];
    if (strcmp(command, "list") == 0 || strcmp(command, "dump") == 0) {
        if (!pfc_copy_controls(&controls, &control_count, error_buffer, sizeof(error_buffer))) {
            fprintf(stderr, "%s\n", error_buffer);
            goto done;
        }

        pfc_print_controls(stdout, controls, control_count,
            strcmp(command, "list") == 0 ? PFC_OUTPUT_TABLE : PFC_OUTPUT_TSV);
        status = 0;
    } else if (strcmp(command, "set") == 0) {
        int control_id;
        int requested;
        char *endptr = NULL;
        pfc_set_result_t result;

        if (argi + 2 >= argc) {
            usage(stderr);
            goto done;
        }

        if (!pfc_copy_controls(&controls, &control_count, error_buffer, sizeof(error_buffer))) {
            fprintf(stderr, "%s\n", error_buffer);
            goto done;
        }

        control_id = pfc_resolve_control_id(argv[argi + 1], controls, control_count);
        requested = (int) strtol(argv[argi + 2], &endptr, 10);
        if (control_id < 0 || argv[argi + 2][0] == '\0' || (endptr && *endptr != '\0')) {
            fprintf(stderr, "invalid control selector or rpm\n");
            goto done;
        }

        pfc_free_controls(controls);
        controls = NULL;
        control_count = 0;

        if (!pfc_set_control_target(control_id, requested, allow_pump, &result, error_buffer, sizeof(error_buffer))) {
            fprintf(stderr, "%s\n", error_buffer);
            print_result(&result);
            goto done;
        }

        print_result(&result);
        status = 0;
    } else {
        usage(stderr);
    }

done:
    pfc_free_controls(controls);
    return status;
}
