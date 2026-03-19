#include "ppcFanControlCore.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(FILE *stream)
{
    fprintf(stream,
        "usage:\n"
        "  ppcFanControlProbe summary\n"
        "  ppcFanControlProbe probe [--allow-pump]\n"
        "  ppcFanControlProbe report [--allow-pump]\n"
        "  ppcFanControlProbe release-report [--allow-pump] <control-id|alias>\n");
}

static int cfstring_to_c(CFStringRef string, char *buffer, size_t buffer_size)
{
    if (!string || !buffer || buffer_size == 0) {
        return 0;
    }

    buffer[0] = '\0';
    return CFStringGetCString(string, buffer, (CFIndex) buffer_size, kCFStringEncodingUTF8);
}

static int cfdata_to_c(CFDataRef data, char *buffer, size_t buffer_size)
{
    CFIndex length;

    if (!data || !buffer || buffer_size == 0) {
        return 0;
    }

    length = CFDataGetLength(data);
    if (length <= 0) {
        buffer[0] = '\0';
        return 0;
    }

    if ((size_t) length >= buffer_size) {
        length = (CFIndex) buffer_size - 1;
    }

    memcpy(buffer, CFDataGetBytePtr(data), (size_t) length);
    buffer[length] = '\0';
    return 1;
}

static int get_service_string_property(io_service_t service, CFStringRef key, char *buffer, size_t buffer_size)
{
    CFTypeRef value;
    int ok = 0;

    if (!service || !buffer || buffer_size == 0) {
        return 0;
    }

    value = IORegistryEntryCreateCFProperty(service, key, kCFAllocatorDefault, 0);
    if (!value) {
        buffer[0] = '\0';
        return 0;
    }

    if (CFGetTypeID(value) == CFStringGetTypeID()) {
        ok = cfstring_to_c((CFStringRef) value, buffer, buffer_size);
    } else if (CFGetTypeID(value) == CFDataGetTypeID()) {
        ok = cfdata_to_c((CFDataRef) value, buffer, buffer_size);
    }

    CFRelease(value);
    return ok;
}

static int get_machine_model(char *buffer, size_t buffer_size)
{
    io_service_t service;
    int ok;

    if (!buffer || buffer_size == 0) {
        return 0;
    }

    service = IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching("IOPlatformExpertDevice"));
    if (!service) {
        buffer[0] = '\0';
        return 0;
    }

    ok = get_service_string_property(service, CFSTR("model"), buffer, buffer_size);
    IOObjectRelease(service);
    return ok;
}

static int get_active_plugin_name(char *buffer, size_t buffer_size)
{
    CFMutableDictionaryRef match;
    io_iterator_t iter = IO_OBJECT_NULL;
    io_service_t service = IO_OBJECT_NULL;
    int ok = 0;

    if (!buffer || buffer_size == 0) {
        return 0;
    }

    buffer[0] = '\0';
    match = IOServiceMatching("IOPlatformPlugin");
    if (!match) {
        return 0;
    }

    if (IOServiceGetMatchingServices(kIOMasterPortDefault, match, &iter) != KERN_SUCCESS) {
        return 0;
    }

    while ((service = IOIteratorNext(iter)) != IO_OBJECT_NULL) {
        io_name_t class_name;

        if (IOObjectGetClass(service, class_name) == KERN_SUCCESS) {
            snprintf(buffer, buffer_size, "%s", class_name);
            ok = 1;
            IOObjectRelease(service);
            break;
        }

        IOObjectRelease(service);
    }

    IOObjectRelease(iter);
    return ok;
}

static int effective_target(const pfc_control_t *control)
{
    if (!control) {
        return -1;
    }

    if (control->raw_found && control->raw_target_value >= 0) {
        return control->raw_target_value;
    }
    if (control->forced_target_value >= 0) {
        return control->forced_target_value;
    }
    return control->target_value;
}

static int fan_upper_probe(const pfc_control_t *control)
{
    if (!control) {
        return 0;
    }

    if (strcmp(control->type, "fan-pwm") == 0) {
        return 1000;
    }

    if (control->max_value > 0) {
        return control->max_value * 2;
    }

    return 100000;
}

static void print_control_summary(FILE *stream, const pfc_control_t *control)
{
    fprintf(stream, "%5d  %-24s  %-9s  min=%-5d max=%-5d current=%-5d target=%-5d effective=%-5d forced=%-5d\n",
        control->control_id,
        control->location[0] ? control->location : "(unknown)",
        control->type[0] ? control->type : "(unknown)",
        control->min_value,
        control->max_value,
        control->current_value,
        control->target_value,
        effective_target(control),
        control->forced_target_value);
}

static int load_selected_control(const char *selector, pfc_control_t *out_control, int *out_control_id,
    char *error_buffer, size_t error_buffer_size)
{
    pfc_control_t *controls = NULL;
    size_t count = 0;
    int control_id;
    size_t i;

    if (!selector || !out_control) {
        return 0;
    }

    if (!pfc_copy_controls(&controls, &count, error_buffer, error_buffer_size)) {
        return 0;
    }

    control_id = pfc_resolve_control_id(selector, controls, count);
    if (control_id < 0) {
        pfc_free_controls(controls);
        snprintf(error_buffer, error_buffer_size, "unknown control selector %s", selector);
        return 0;
    }

    for (i = 0; i < count; ++i) {
        if (controls[i].control_id == control_id) {
            *out_control = controls[i];
            if (out_control_id) {
                *out_control_id = control_id;
            }
            pfc_free_controls(controls);
            return 1;
        }
    }

    pfc_free_controls(controls);
    snprintf(error_buffer, error_buffer_size, "control %d disappeared while loading state", control_id);
    return 0;
}

static int run_summary(void)
{
    pfc_control_t *controls = NULL;
    size_t count = 0;
    size_t i;
    char error_buffer[256];

    if (!pfc_copy_controls(&controls, &count, error_buffer, sizeof(error_buffer))) {
        fprintf(stderr, "%s\n", error_buffer);
        return 1;
    }

    for (i = 0; i < count; ++i) {
        if (controls[i].control_id < 0 || strstr(controls[i].type, "fan") == NULL) {
            continue;
        }

        print_control_summary(stdout, &controls[i]);
    }

    pfc_free_controls(controls);
    return 0;
}

static int run_probe_to_stream(FILE *stream, int allow_pump)
{
    pfc_control_t *controls = NULL;
    size_t count = 0;
    size_t i;
    char error_buffer[256];
    int overall_status = 0;

    if (!pfc_copy_controls(&controls, &count, error_buffer, sizeof(error_buffer))) {
        fprintf(stderr, "%s\n", error_buffer);
        return 1;
    }

    for (i = 0; i < count; ++i) {
        pfc_control_t *control = &controls[i];
        pfc_set_result_t low_result;
        pfc_set_result_t high_result;
        pfc_set_result_t restore_result;
        int baseline;
        int low_request;
        int high_request;
        int low_ok;
        int high_ok;
        int restore_ok = 1;

        if (control->control_id < 0 || strstr(control->type, "fan") == NULL) {
            continue;
        }
        if (control->is_pump && !allow_pump) {
            continue;
        }

        baseline = effective_target(control);
        low_request = 0;
        high_request = fan_upper_probe(control);

        fprintf(stream, "probe control %d (%s)\n",
            control->control_id,
            control->location[0] ? control->location : "(unknown)");
        fprintf(stream, "  baseline: current=%d target=%d effective=%d min=%d max=%d\n",
            control->current_value,
            control->target_value,
            baseline,
            control->min_value,
            control->max_value);

        low_ok = pfc_set_control_target(control->control_id, low_request, allow_pump,
            &low_result, error_buffer, sizeof(error_buffer));
        if (low_ok) {
            fprintf(stream, "  low probe: requested=%d clamped=%d plugin=0x%08x effective=%d\n",
                low_request,
                low_result.clamped,
                low_result.plugin_result,
                effective_target(&low_result.control));
        } else {
            fprintf(stream, "  low probe: %s\n", error_buffer);
            overall_status = 1;
        }

        high_ok = pfc_set_control_target(control->control_id, high_request, allow_pump,
            &high_result, error_buffer, sizeof(error_buffer));
        if (high_ok) {
            fprintf(stream, "  high probe: requested=%d clamped=%d plugin=0x%08x effective=%d\n",
                high_request,
                high_result.clamped,
                high_result.plugin_result,
                effective_target(&high_result.control));
        } else {
            fprintf(stream, "  high probe: %s\n", error_buffer);
            overall_status = 1;
        }

        if (baseline >= 0) {
            restore_ok = pfc_set_control_target(control->control_id, baseline, allow_pump,
                &restore_result, error_buffer, sizeof(error_buffer));
            if (restore_ok) {
                fprintf(stream, "  restore:   requested=%d clamped=%d plugin=0x%08x effective=%d\n",
                    baseline,
                    restore_result.clamped,
                    restore_result.plugin_result,
                    effective_target(&restore_result.control));
            } else {
                fprintf(stream, "  restore:   %s\n", error_buffer);
                overall_status = 1;
            }
        } else {
            fprintf(stream, "  restore:   skipped (no baseline target)\n");
        }

        fputc('\n', stream);
    }

    pfc_free_controls(controls);
    return overall_status;
}

static int run_probe(int allow_pump)
{
    return run_probe_to_stream(stdout, allow_pump);
}

static int run_report(int allow_pump)
{
    pfc_control_t *controls = NULL;
    size_t count = 0;
    size_t i;
    char error_buffer[256];
    char model[64];
    char plugin[128];
    int status;

    model[0] = '\0';
    plugin[0] = '\0';
    get_machine_model(model, sizeof(model));
    get_active_plugin_name(plugin, sizeof(plugin));

    printf("ppcFanControl Probe Report\n");
    printf("version: 0.2.0\n");
    printf("model: %s\n", model[0] ? model : "(unknown)");
    printf("plugin: %s\n", plugin[0] ? plugin : "(unknown)");
    printf("allow-pump: %s\n\n", allow_pump ? "yes" : "no");

    if (!pfc_copy_controls(&controls, &count, error_buffer, sizeof(error_buffer))) {
        fprintf(stderr, "%s\n", error_buffer);
        return 1;
    }

    printf("Control Summary\n");
    printf("===============\n");
    for (i = 0; i < count; ++i) {
        if (controls[i].control_id < 0 || strstr(controls[i].type, "fan") == NULL) {
            continue;
        }

        print_control_summary(stdout, &controls[i]);
    }
    pfc_free_controls(controls);

    printf("\nProbe Results\n");
    printf("=============\n");
    status = run_probe_to_stream(stdout, allow_pump);
    return status;
}

static void print_snapshot(FILE *stream, const char *label, const pfc_control_t *control)
{
    fprintf(stream, "%s\n", label);
    fprintf(stream, "  current=%d target=%d effective=%d forced=%d min=%d max=%d\n",
        control->current_value,
        control->target_value,
        effective_target(control),
        control->forced_target_value,
        control->min_value,
        control->max_value);
}

static int run_release_report(const char *selector, int allow_pump)
{
    pfc_control_t baseline;
    pfc_control_t snapshot;
    pfc_set_result_t set_result;
    pfc_set_result_t release_result;
    pfc_set_result_t restore_result;
    char error_buffer[256];
    int control_id;
    int high_request;
    int overall_status = 0;

    if (!load_selected_control(selector, &baseline, &control_id, error_buffer, sizeof(error_buffer))) {
        fprintf(stderr, "%s\n", error_buffer);
        return 1;
    }

    if (baseline.is_pump && !allow_pump) {
        fprintf(stderr, "refusing to probe pump control without --allow-pump\n");
        return 1;
    }

    high_request = fan_upper_probe(&baseline);

    printf("ppcFanControl Release Report\n");
    printf("control: %d (%s)\n\n", control_id, baseline.location[0] ? baseline.location : "(unknown)");
    print_snapshot(stdout, "Baseline", &baseline);

    if (!pfc_set_control_target(control_id, high_request, allow_pump, &set_result, error_buffer, sizeof(error_buffer))) {
        fprintf(stdout, "\nForce High\n");
        fprintf(stdout, "  failed: %s\n", error_buffer);
        return 1;
    }

    fprintf(stdout, "\nForce High\n");
    fprintf(stdout, "  requested=%d clamped=%d plugin=0x%08x\n",
        high_request, set_result.clamped, set_result.plugin_result);
    print_snapshot(stdout, "Immediate After Force", &set_result.control);

    sleep(5);
    if (load_selected_control(selector, &snapshot, NULL, error_buffer, sizeof(error_buffer))) {
        print_snapshot(stdout, "After 5s Without Release", &snapshot);
    } else {
        fprintf(stdout, "After 5s Without Release\n  failed: %s\n", error_buffer);
        overall_status = 1;
    }

    fprintf(stdout, "\nRelease Forced Control\n");
    if (!pfc_release_control(control_id, allow_pump, &release_result, error_buffer, sizeof(error_buffer))) {
        fprintf(stdout, "  failed: %s\n", error_buffer);
        overall_status = 1;
    } else {
        fprintf(stdout, "  plugin=0x%08x\n", release_result.plugin_result);
        print_snapshot(stdout, "Immediate After release-forced-control", &release_result.control);
    }

    if (load_selected_control(selector, &snapshot, NULL, error_buffer, sizeof(error_buffer))) {
        print_snapshot(stdout, "After release-forced-control Reload", &snapshot);
    } else {
        fprintf(stdout, "After release-forced-control Reload\n  failed: %s\n", error_buffer);
        overall_status = 1;
    }

    sleep(5);
    if (load_selected_control(selector, &snapshot, NULL, error_buffer, sizeof(error_buffer))) {
        print_snapshot(stdout, "5s After release-forced-control", &snapshot);
    } else {
        fprintf(stdout, "5s After release-forced-control\n  failed: %s\n", error_buffer);
        overall_status = 1;
    }

    fprintf(stdout, "\nRelease All Control Loops\n");
    if (!pfc_release_all_control_loops(error_buffer, sizeof(error_buffer))) {
        fprintf(stdout, "  failed: %s\n", error_buffer);
        overall_status = 1;
    } else {
        fprintf(stdout, "  success\n");
    }

    if (load_selected_control(selector, &snapshot, NULL, error_buffer, sizeof(error_buffer))) {
        print_snapshot(stdout, "Immediate After release-forced-ctrlloop", &snapshot);
    } else {
        fprintf(stdout, "Immediate After release-forced-ctrlloop\n  failed: %s\n", error_buffer);
        overall_status = 1;
    }

    sleep(5);
    if (load_selected_control(selector, &snapshot, NULL, error_buffer, sizeof(error_buffer))) {
        print_snapshot(stdout, "5s After release-forced-ctrlloop", &snapshot);
    } else {
        fprintf(stdout, "5s After release-forced-ctrlloop\n  failed: %s\n", error_buffer);
        overall_status = 1;
    }

    fprintf(stdout, "\nRestore Baseline Effective Target\n");
    if (effective_target(&baseline) >= 0) {
        if (!pfc_set_control_target(control_id, effective_target(&baseline), allow_pump,
                &restore_result, error_buffer, sizeof(error_buffer))) {
            fprintf(stdout, "  failed: %s\n", error_buffer);
            overall_status = 1;
        } else {
            fprintf(stdout, "  requested=%d clamped=%d plugin=0x%08x\n",
                effective_target(&baseline), restore_result.clamped, restore_result.plugin_result);
            print_snapshot(stdout, "Immediate After Restore", &restore_result.control);
        }
    } else {
        fprintf(stdout, "  skipped (no baseline effective target)\n");
    }

    return overall_status;
}

int main(int argc, char **argv)
{
    int allow_pump = 0;
    int argi = 1;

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

    if (strcmp(argv[argi], "summary") == 0) {
        return run_summary();
    }
    if (strcmp(argv[argi], "probe") == 0) {
        return run_probe(allow_pump);
    }
    if (strcmp(argv[argi], "report") == 0) {
        return run_report(allow_pump);
    }
    if (strcmp(argv[argi], "release-report") == 0) {
        if (argi + 1 >= argc) {
            usage(stderr);
            return 1;
        }
        return run_release_report(argv[argi + 1], allow_pump);
    }

    usage(stderr);
    return 1;
}
