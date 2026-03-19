#include "ppcFanControlCore.h"

#include <CoreFoundation/CoreFoundation.h>

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

typedef struct alias_map {
    const char *alias;
    int control_id;
} alias_map_t;

static const alias_map_t k_aliases[] = {
    { "drive-bay", 0 },
    { "drive", 0 },
    { "backside", 1 },
    { "cpu-a-intake", 2 },
    { "cpu-b-intake", 3 },
    { "cpu-a-exhaust", 4 },
    { "cpu-b-exhaust", 5 },
    { "cpu-a-pump", 6 },
    { "slots", 8 },
    { "expansion-slots", 8 },
    { NULL, -1 }
};

static void set_error(char *buffer, size_t buffer_size, const char *format, ...)
{
    va_list args;

    if (!buffer || buffer_size == 0) {
        return;
    }

    va_start(args, format);
    vsnprintf(buffer, buffer_size, format, args);
    va_end(args);
}

static int cfstring_to_c(CFStringRef string, char *buffer, size_t buffer_size)
{
    if (!string || !buffer || buffer_size == 0) {
        return 0;
    }

    buffer[0] = '\0';
    return CFStringGetCString(string, buffer, (CFIndex) buffer_size, kCFStringEncodingUTF8);
}

static int cfnumber_to_int(CFNumberRef number, int *out)
{
    long value;

    if (!number || !out) {
        return 0;
    }

    if (!CFNumberGetValue(number, kCFNumberLongType, &value)) {
        return 0;
    }

    *out = (int) value;
    return 1;
}

static int get_int_property(CFDictionaryRef dict, CFStringRef key, int *out)
{
    CFTypeRef value;

    if (!dict) {
        return 0;
    }

    value = CFDictionaryGetValue(dict, key);
    if (!value || CFGetTypeID(value) != CFNumberGetTypeID()) {
        return 0;
    }

    return cfnumber_to_int((CFNumberRef) value, out);
}

static int get_string_property(CFDictionaryRef dict, CFStringRef key, char *buffer, size_t buffer_size)
{
    CFTypeRef value;

    if (!dict) {
        return 0;
    }

    value = CFDictionaryGetValue(dict, key);
    if (!value || CFGetTypeID(value) != CFStringGetTypeID()) {
        return 0;
    }

    return cfstring_to_c((CFStringRef) value, buffer, buffer_size);
}

static int service_control_id(io_service_t service, int *out_id)
{
    CFTypeRef prop = IORegistryEntryCreateCFProperty(service, CFSTR("control-id"), kCFAllocatorDefault, 0);
    int ok = 0;

    if (prop && CFGetTypeID(prop) == CFNumberGetTypeID()) {
        ok = cfnumber_to_int((CFNumberRef) prop, out_id);
    }
    if (prop) {
        CFRelease(prop);
    }

    return ok;
}

static void force_refresh_service(io_service_t service)
{
    CFMutableDictionaryRef props;

    props = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!props) {
        return;
    }

    CFDictionarySetValue(props, CFSTR("force-update"), kCFBooleanTrue);
    IORegistryEntrySetCFProperties(service, props);
    CFRelease(props);
}

static io_service_t get_platform_plugin(void)
{
    CFMutableDictionaryRef match;
    io_iterator_t iter = IO_OBJECT_NULL;
    io_service_t service = IO_OBJECT_NULL;

    match = IOServiceMatching("SMU_Neo2_PlatformPlugin");
    if (!match) {
        return IO_OBJECT_NULL;
    }

    if (IOServiceGetMatchingServices(kIOMasterPortDefault, match, &iter) != KERN_SUCCESS) {
        return IO_OBJECT_NULL;
    }

    service = IOIteratorNext(iter);
    IOObjectRelease(iter);
    return service;
}

static int compare_control_id(const void *lhs, const void *rhs)
{
    const pfc_control_t *left = (const pfc_control_t *) lhs;
    const pfc_control_t *right = (const pfc_control_t *) rhs;

    return left->control_id - right->control_id;
}

static pfc_control_t *find_control(pfc_control_t *controls, size_t count, int control_id)
{
    size_t i;

    for (i = 0; i < count; ++i) {
        if (controls[i].control_id == control_id) {
            return &controls[i];
        }
    }

    return NULL;
}

static void clear_raw_state(pfc_control_t *controls, size_t count)
{
    size_t i;

    for (i = 0; i < count; ++i) {
        controls[i].raw_found = 0;
        controls[i].raw_current_value = -1;
        controls[i].raw_target_value = -1;
    }
}

static void read_raw_states(pfc_control_t *controls, size_t count)
{
    CFMutableDictionaryRef match;
    io_iterator_t iter = IO_OBJECT_NULL;
    io_service_t service = IO_OBJECT_NULL;

    clear_raw_state(controls, count);

    match = IOServiceMatching("IOHWControl");
    if (!match) {
        return;
    }

    if (IOServiceGetMatchingServices(kIOMasterPortDefault, match, &iter) != KERN_SUCCESS) {
        return;
    }

    while ((service = IOIteratorNext(iter)) != IO_OBJECT_NULL) {
        int found_id = -1;
        pfc_control_t *control;

        service_control_id(service, &found_id);
        control = find_control(controls, count, found_id);
        if (control) {
            CFMutableDictionaryRef dict = NULL;

            /* Yeah we have to force refresh before reading this or it lies */
            force_refresh_service(service);
            if (IORegistryEntryCreateCFProperties(service, &dict, kCFAllocatorDefault, 0) == KERN_SUCCESS && dict) {
                get_int_property(dict, CFSTR("current-value"), &control->raw_current_value);
                get_int_property(dict, CFSTR("target-value"), &control->raw_target_value);
                control->raw_found = 1;
            }

            if (dict) {
                CFRelease(dict);
            }
        }

        IOObjectRelease(service);
    }

    IOObjectRelease(iter);
}

static int load_controls(io_service_t plugin, pfc_control_t **out_controls, size_t *out_count)
{
    CFTypeRef controls_ref;
    CFArrayRef controls;
    CFIndex count;
    CFIndex i;
    pfc_control_t *info;

    if (!plugin || !out_controls || !out_count) {
        return 0;
    }

    *out_controls = NULL;
    *out_count = 0;

    controls_ref = IORegistryEntryCreateCFProperty(plugin, CFSTR("IOHWControls"), kCFAllocatorDefault, 0);
    if (!controls_ref || CFGetTypeID(controls_ref) != CFArrayGetTypeID()) {
        if (controls_ref) {
            CFRelease(controls_ref);
        }
        return 0;
    }

    controls = (CFArrayRef) controls_ref;
    count = CFArrayGetCount(controls);
    if (count <= 0) {
        CFRelease(controls_ref);
        return 0;
    }

    info = (pfc_control_t *) calloc((size_t) count, sizeof(*info));
    if (!info) {
        CFRelease(controls_ref);
        return 0;
    }

    for (i = 0; i < count; ++i) {
        CFTypeRef entry = CFArrayGetValueAtIndex(controls, i);

        if (!entry || CFGetTypeID(entry) != CFDictionaryGetTypeID()) {
            info[i].control_id = -1;
            continue;
        }

        info[i].control_id = -1;
        info[i].current_value = -1;
        info[i].target_value = -1;
        info[i].min_value = -1;
        info[i].max_value = -1;
        info[i].safe_value = -1;
        info[i].raw_current_value = -1;
        info[i].raw_target_value = -1;
        info[i].location[0] = '\0';
        info[i].type[0] = '\0';

        get_int_property((CFDictionaryRef) entry, CFSTR("control-id"), &info[i].control_id);
        get_int_property((CFDictionaryRef) entry, CFSTR("current-value"), &info[i].current_value);
        get_int_property((CFDictionaryRef) entry, CFSTR("target-value"), &info[i].target_value);
        get_int_property((CFDictionaryRef) entry, CFSTR("min-value"), &info[i].min_value);
        get_int_property((CFDictionaryRef) entry, CFSTR("max-value"), &info[i].max_value);
        get_int_property((CFDictionaryRef) entry, CFSTR("safe-value"), &info[i].safe_value);
        get_string_property((CFDictionaryRef) entry, CFSTR("location"), info[i].location, sizeof(info[i].location));
        get_string_property((CFDictionaryRef) entry, CFSTR("type"), info[i].type, sizeof(info[i].type));
        info[i].is_pump = strstr(info[i].location, "PUMP") != NULL;

    }

    read_raw_states(info, (size_t) count);
    CFRelease(controls_ref);
    qsort(info, (size_t) count, sizeof(*info), compare_control_id);
    *out_controls = info;
    *out_count = (size_t) count;
    return 1;
}

static int clamp_target_value(const pfc_control_t *control, int requested)
{
    int clamped;

    clamped = requested;
    if (control->min_value >= 0 && clamped < control->min_value) {
        clamped = control->min_value;
    }
    if (control->max_value >= 0 && clamped > control->max_value) {
        clamped = control->max_value;
    }

    return clamped;
}

static kern_return_t set_plugin_forced_target(io_service_t plugin, int control_id, int target)
{
    CFMutableDictionaryRef outer;
    CFNumberRef control_id_num;
    CFNumberRef target_num;
    kern_return_t kr;

    outer = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    control_id_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &control_id);
    target_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &target);

    if (!outer || !control_id_num || !target_num) {
        if (outer) CFRelease(outer);
        if (control_id_num) CFRelease(control_id_num);
        if (target_num) CFRelease(target_num);
        return kIOReturnNoMemory;
    }

    CFDictionarySetValue(outer, CFSTR("control-id"), control_id_num);
    CFDictionarySetValue(outer, CFSTR("force-control-target-value"), target_num);
    kr = IORegistryEntrySetCFProperties(plugin, outer);

    CFRelease(target_num);
    CFRelease(control_id_num);
    CFRelease(outer);
    return kr;
}

int pfc_lookup_control_id(const char *token)
{
    char *endptr;
    long numeric;
    int i;

    if (!token) {
        return -1;
    }

    numeric = strtol(token, &endptr, 10);
    if (token[0] != '\0' && endptr && *endptr == '\0') {
        return (int) numeric;
    }

    for (i = 0; k_aliases[i].alias; ++i) {
        if (strcasecmp(token, k_aliases[i].alias) == 0) {
            return k_aliases[i].control_id;
        }
    }

    return -1;
}

int pfc_copy_controls(pfc_control_t **out_controls, size_t *out_count, char *error_buffer, size_t error_buffer_size)
{
    io_service_t plugin;
    int ok;

    plugin = get_platform_plugin();
    if (!plugin) {
        set_error(error_buffer, error_buffer_size, "failed to find IOPlatformPlugin for PowerMac11,2");
        return 0;
    }

    ok = load_controls(plugin, out_controls, out_count);
    IOObjectRelease(plugin);
    if (!ok) {
        set_error(error_buffer, error_buffer_size, "failed to load IOHWControls from IOPlatformPlugin");
        return 0;
    }

    set_error(error_buffer, error_buffer_size, "%s", "");
    return 1;
}

int pfc_set_control_target(int control_id, int requested, int allow_pump,
    pfc_set_result_t *out_result, char *error_buffer, size_t error_buffer_size)
{
    io_service_t plugin;
    pfc_control_t *controls = NULL;
    pfc_control_t *after_controls = NULL;
    size_t control_count = 0;
    size_t after_count = 0;
    pfc_control_t *control = NULL;
    pfc_control_t *after = NULL;
    int clamped;
    kern_return_t plugin_result;
    int success = 0;

    if (!out_result) {
        set_error(error_buffer, error_buffer_size, "missing result output");
        return 0;
    }

    memset(out_result, 0, sizeof(*out_result));
    out_result->requested = requested;
    out_result->clamped = requested;
    out_result->plugin_result = kIOReturnError;

    plugin = get_platform_plugin();
    if (!plugin) {
        set_error(error_buffer, error_buffer_size, "failed to find IOPlatformPlugin for PowerMac11,2");
        return 0;
    }

    if (!load_controls(plugin, &controls, &control_count)) {
        set_error(error_buffer, error_buffer_size, "failed to load IOHWControls from IOPlatformPlugin");
        goto done;
    }

    control = find_control(controls, control_count, control_id);
    if (!control) {
        set_error(error_buffer, error_buffer_size, "control %d not found", control_id);
        goto done;
    }

    if (control->is_pump && !allow_pump) {
        set_error(error_buffer, error_buffer_size, "refusing to change pump control without --allow-pump");
        goto done;
    }

    clamped = clamp_target_value(control, requested);
    out_result->clamped = clamped;
    plugin_result = set_plugin_forced_target(plugin, control_id, clamped);
    out_result->plugin_result = plugin_result;
    usleep(250000);

    if (!load_controls(plugin, &after_controls, &after_count)) {
        set_error(error_buffer, error_buffer_size, "failed to refresh IOHWControls after write");
        goto done;
    }

    after = find_control(after_controls, after_count, control_id);
    if (!after) {
        set_error(error_buffer, error_buffer_size, "control %d disappeared after write", control_id);
        goto done;
    }

    out_result->control = *after;
    if (plugin_result != KERN_SUCCESS) {
        set_error(error_buffer, error_buffer_size, "force-control-target-value failed: 0x%08x", plugin_result);
        goto done;
    }

    if (!after->raw_found || after->raw_target_value != clamped) {
        set_error(error_buffer, error_buffer_size, "write did not stick to raw control state");
        goto done;
    }

    set_error(error_buffer, error_buffer_size, "%s", "");
    success = 1;

done:
    if (!success && control) {
        out_result->control = *control;
    }
    if (controls) {
        free(controls);
    }
    if (after_controls) {
        free(after_controls);
    }
    IOObjectRelease(plugin);
    return success;
}

void pfc_free_controls(pfc_control_t *controls)
{
    if (controls) {
        free(controls);
    }
}

void pfc_print_controls(FILE *stream, pfc_control_t *controls, size_t count, pfc_output_mode_t output_mode)
{
    size_t i;

    if (!stream || !controls) {
        return;
    }

    if (output_mode == PFC_OUTPUT_TABLE) {
        fprintf(stream, "%-4s %-24s %-9s %-7s %-7s %-7s %-7s %-9s %-9s\n",
            "ID", "LOCATION", "TYPE", "CURRENT", "TARGET", "MIN", "MAX", "RAWCUR", "RAWTGT");
    }

    for (i = 0; i < count; ++i) {
        if (controls[i].control_id < 0) {
            continue;
        }

        if (output_mode == PFC_OUTPUT_TABLE) {
            fprintf(stream, "%-4d %-24s %-9s %-7d %-7d %-7d %-7d %-9d %-9d\n",
                controls[i].control_id,
                controls[i].location[0] ? controls[i].location : "(unknown)",
                controls[i].type[0] ? controls[i].type : "(unknown)",
                controls[i].current_value,
                controls[i].target_value,
                controls[i].min_value,
                controls[i].max_value,
                controls[i].raw_found ? controls[i].raw_current_value : -1,
                controls[i].raw_found ? controls[i].raw_target_value : -1);
        } else {
            fprintf(stream, "%d\t%s\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\n",
                controls[i].control_id,
                controls[i].location[0] ? controls[i].location : "(unknown)",
                controls[i].type[0] ? controls[i].type : "(unknown)",
                controls[i].current_value,
                controls[i].target_value,
                controls[i].min_value,
                controls[i].max_value,
                controls[i].safe_value,
                controls[i].raw_found ? controls[i].raw_current_value : -1,
                controls[i].raw_found ? controls[i].raw_target_value : -1);
        }
    }
}
