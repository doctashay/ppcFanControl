#include "ppcFanControlCore.h"

#include <CoreFoundation/CoreFoundation.h>

#include <ctype.h>
#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

typedef struct g5_plugin_map {
    const char *model;
    const char *plugin_name;
} g5_plugin_map_t;

static const g5_plugin_map_t k_g5_plugins[] = {
    { "PowerMac7,2", "PowerMac7_2_PlatformPlugin" },
    { "PowerMac7,3", "PowerMac7_2_PlatformPlugin" },
    { "PowerMac8,1", "SMU_Neo2_PlatformPlugin" },
    { "PowerMac8,2", "SMU_Neo2_PlatformPlugin" },
    { "PowerMac9,1", "SMU_Neo2_PlatformPlugin" },
    { "PowerMac11,2", "PowerMac11_2_PlatformPlugin" },
    { "PowerMac12,1", "SMU_Neo2_PlatformPlugin" },
    { "RackMac3,1", "RackMac3_1_PlatformPlugin" },
    { NULL, NULL }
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

static int get_large_int_property(CFDictionaryRef dict, CFStringRef key, int *out)
{
    CFTypeRef value;
    long long wide_value;

    if (!dict || !out) {
        return 0;
    }

    value = CFDictionaryGetValue(dict, key);
    if (!value || CFGetTypeID(value) != CFNumberGetTypeID()) {
        return 0;
    }

    if (!CFNumberGetValue((CFNumberRef) value, kCFNumberLongLongType, &wide_value)) {
        return 0;
    }

    if (wide_value > INT_MAX || wide_value < INT_MIN) {
        *out = -1;
    } else {
        *out = (int) wide_value;
    }

    return 1;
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

static const char *lookup_g5_plugin_name(const char *model)
{
    int i;

    if (!model) {
        return NULL;
    }

    for (i = 0; k_g5_plugins[i].model; ++i) {
        if (strcmp(model, k_g5_plugins[i].model) == 0) {
            return k_g5_plugins[i].plugin_name;
        }
    }

    return NULL;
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

static int service_has_controls(io_service_t service)
{
    CFTypeRef controls_ref;
    int ok = 0;

    controls_ref = IORegistryEntryCreateCFProperty(service, CFSTR("IOHWControls"), kCFAllocatorDefault, 0);
    if (controls_ref && CFGetTypeID(controls_ref) == CFArrayGetTypeID() && CFArrayGetCount((CFArrayRef) controls_ref) > 0) {
        ok = 1;
    }
    if (controls_ref) {
        CFRelease(controls_ref);
    }

    return ok;
}

static int service_matches_plugin(io_service_t service, const char *plugin_name)
{
    char buffer[128];
    io_name_t class_name;

    if (!plugin_name) {
        return 0;
    }

    if (IOObjectGetClass(service, class_name) == KERN_SUCCESS && strcmp(class_name, plugin_name) == 0) {
        return 1;
    }
    if (get_service_string_property(service, CFSTR("IONameMatched"), buffer, sizeof(buffer)) && strcmp(buffer, plugin_name) == 0) {
        return 1;
    }
    if (get_service_string_property(service, CFSTR("CFBundleIdentifier"), buffer, sizeof(buffer)) && strstr(buffer, plugin_name) != NULL) {
        return 1;
    }

    return 0;
}

static io_service_t get_platform_plugin(char *model_buffer, size_t model_buffer_size,
    char *plugin_buffer, size_t plugin_buffer_size)
{
    CFMutableDictionaryRef match;
    io_iterator_t iter = IO_OBJECT_NULL;
    io_service_t service = IO_OBJECT_NULL;
    io_service_t fallback = IO_OBJECT_NULL;
    const char *expected_plugin = NULL;

    if (model_buffer && model_buffer_size > 0) {
        model_buffer[0] = '\0';
        if (get_machine_model(model_buffer, model_buffer_size)) {
            expected_plugin = lookup_g5_plugin_name(model_buffer);
        }
    }
    if (plugin_buffer && plugin_buffer_size > 0) {
        plugin_buffer[0] = '\0';
    }
    if (model_buffer && model_buffer[0] != '\0' && !expected_plugin) {
        return IO_OBJECT_NULL;
    }

    match = IOServiceMatching("IOPlatformPlugin");
    if (!match) {
        return IO_OBJECT_NULL;
    }

    if (IOServiceGetMatchingServices(kIOMasterPortDefault, match, &iter) != KERN_SUCCESS) {
        return IO_OBJECT_NULL;
    }

    while ((service = IOIteratorNext(iter)) != IO_OBJECT_NULL) {
        if (!service_has_controls(service)) {
            IOObjectRelease(service);
            continue;
        }

        if (expected_plugin && service_matches_plugin(service, expected_plugin)) {
            if (fallback) {
                IOObjectRelease(fallback);
            }
            fallback = service;
            break;
        }

        if (!fallback) {
            fallback = service;
        } else {
            IOObjectRelease(service);
        }
    }

    IOObjectRelease(iter);
    if (!fallback) {
        return IO_OBJECT_NULL;
    }

    if (plugin_buffer && plugin_buffer_size > 0) {
        if (!get_service_string_property(fallback, CFSTR("IONameMatched"), plugin_buffer, plugin_buffer_size) &&
            !get_service_string_property(fallback, CFSTR("CFBundleIdentifier"), plugin_buffer, plugin_buffer_size)) {
            io_name_t class_name;

            if (IOObjectGetClass(fallback, class_name) == KERN_SUCCESS) {
                snprintf(plugin_buffer, plugin_buffer_size, "%s", class_name);
            }
        }
    }

    return fallback;
}

static int compare_control_id(const void *lhs, const void *rhs)
{
    const pfc_control_t *left = (const pfc_control_t *) lhs;
    const pfc_control_t *right = (const pfc_control_t *) rhs;

    return left->control_id - right->control_id;
}

static int control_range_is_usable(const pfc_control_t *control);
static void normalize_control_range(pfc_control_t *control);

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

    force_refresh_service(plugin);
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
        info[i].forced_target_value = -1;
        info[i].min_value = -1;
        info[i].max_value = -1;
        info[i].safe_value = -1;
        info[i].range_explicit = 0;
        info[i].raw_current_value = -1;
        info[i].raw_target_value = -1;
        info[i].location[0] = '\0';
        info[i].type[0] = '\0';

        get_int_property((CFDictionaryRef) entry, CFSTR("control-id"), &info[i].control_id);
        get_int_property((CFDictionaryRef) entry, CFSTR("current-value"), &info[i].current_value);
        get_int_property((CFDictionaryRef) entry, CFSTR("target-value"), &info[i].target_value);
        get_large_int_property((CFDictionaryRef) entry, CFSTR("force-control-target-value"), &info[i].forced_target_value);
        get_int_property((CFDictionaryRef) entry, CFSTR("min-value"), &info[i].min_value);
        get_int_property((CFDictionaryRef) entry, CFSTR("max-value"), &info[i].max_value);
        get_int_property((CFDictionaryRef) entry, CFSTR("safe-value"), &info[i].safe_value);
        get_string_property((CFDictionaryRef) entry, CFSTR("location"), info[i].location, sizeof(info[i].location));
        get_string_property((CFDictionaryRef) entry, CFSTR("type"), info[i].type, sizeof(info[i].type));
        info[i].range_explicit = control_range_is_usable(&info[i]);
        info[i].is_pump = strstr(info[i].location, "PUMP") != NULL;
        normalize_control_range(&info[i]);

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

static int max3(int a, int b, int c)
{
    int value = a;

    if (b > value) {
        value = b;
    }
    if (c > value) {
        value = c;
    }

    return value;
}

static int round_up_hundred(int value)
{
    if (value <= 0) {
        return 100;
    }

    return ((value + 99) / 100) * 100;
}

static int round_down_hundred(int value)
{
    if (value <= 0) {
        return 0;
    }

    return (value / 100) * 100;
}

static int control_range_is_usable(const pfc_control_t *control)
{
    int span;

    if (!control) {
        return 0;
    }

    if (control->min_value < 0 || control->max_value < control->min_value) {
        return 0;
    }

    if (strcmp(control->type, "fan-pwm") == 0) {
        return control->max_value > control->min_value && control->max_value <= 100;
    }

    if (strcmp(control->type, "fan-rpm") != 0) {
        return control->max_value > control->min_value;
    }

    span = control->max_value - control->min_value;
    return span >= 200;
}

static void normalize_control_range(pfc_control_t *control)
{
    int observed_max;
    int lower_bound;
    int upper_bound;
    int baseline;

    if (!control) {
        return;
    }

    if (control_range_is_usable(control)) {
        return;
    }

    if (strcmp(control->type, "fan-pwm") == 0) {
        control->min_value = 0;
        control->max_value = 100;
        return;
    }

    if (strcmp(control->type, "fan-rpm") != 0) {
        return;
    }

    observed_max = max3(control->current_value, control->target_value, control->forced_target_value);
    baseline = observed_max;
    if (control->safe_value > baseline) {
        baseline = control->safe_value;
    }
    if (baseline <= 0) {
        baseline = 3000;
    }

    lower_bound = round_down_hundred(baseline / 2);
    if (lower_bound < 500) {
        lower_bound = 500;
    }

    upper_bound = round_up_hundred((baseline * 3) / 2);
    if (upper_bound < baseline + 500) {
        upper_bound = round_up_hundred(baseline + 500);
    }

    control->min_value = lower_bound;
    control->max_value = upper_bound;
}

static kern_return_t set_plugin_control_value(io_service_t plugin, CFStringRef key, int control_id, int target)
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
    CFDictionarySetValue(outer, key, target_num);
    kr = IORegistryEntrySetCFProperties(plugin, outer);

    CFRelease(target_num);
    CFRelease(control_id_num);
    CFRelease(outer);
    return kr;
}

static kern_return_t set_plugin_flag(io_service_t plugin, CFStringRef id_key, int id_value, CFStringRef key)
{
    CFMutableDictionaryRef outer;
    CFNumberRef id_num;
    CFNumberRef flag_num;
    int flag_value;
    kern_return_t kr;

    outer = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    id_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &id_value);
    flag_value = 1;
    flag_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &flag_value);

    if (!outer || !id_num || !flag_num) {
        if (outer) CFRelease(outer);
        if (id_num) CFRelease(id_num);
        if (flag_num) CFRelease(flag_num);
        return kIOReturnNoMemory;
    }

    CFDictionarySetValue(outer, id_key, id_num);
    CFDictionarySetValue(outer, key, flag_num);
    kr = IORegistryEntrySetCFProperties(plugin, outer);

    CFRelease(flag_num);
    CFRelease(id_num);
    CFRelease(outer);
    return kr;
}

static kern_return_t set_plugin_forced_target(io_service_t plugin, int control_id, int target)
{
    return set_plugin_control_value(plugin, CFSTR("force-control-target-value"), control_id, target);
}

static kern_return_t set_plugin_target(io_service_t plugin, int control_id, int target)
{
    return set_plugin_control_value(plugin, CFSTR("target-value"), control_id, target);
}

static kern_return_t release_plugin_forced_target(io_service_t plugin, int control_id)
{
    return set_plugin_flag(plugin, CFSTR("control-id"), control_id, CFSTR("release-forced-control"));
}

static kern_return_t release_plugin_forced_ctrlloop(io_service_t plugin, int ctrlloop_id)
{
    return set_plugin_flag(plugin, CFSTR("ctrlloop-id"), ctrlloop_id, CFSTR("release-forced-ctrlloop"));
}

static void normalize_selector(const char *source, char *buffer, size_t buffer_size)
{
    size_t out = 0;
    int last_was_separator = 1;

    if (!buffer || buffer_size == 0) {
        return;
    }

    buffer[0] = '\0';
    if (!source) {
        return;
    }

    while (*source && out + 1 < buffer_size) {
        unsigned char ch = (unsigned char) *source++;

        if (isalnum(ch)) {
            buffer[out++] = (char) tolower(ch);
            last_was_separator = 0;
        } else if (!last_was_separator) {
            buffer[out++] = '-';
            last_was_separator = 1;
        }
    }

    if (out > 0 && buffer[out - 1] == '-') {
        --out;
    }
    buffer[out] = '\0';
}

int pfc_resolve_control_id(const char *token, const pfc_control_t *controls, size_t count)
{
    char *endptr;
    long numeric;
    char normalized_token[128];
    size_t i;

    if (!token) {
        return -1;
    }

    numeric = strtol(token, &endptr, 10);
    if (token[0] != '\0' && endptr && *endptr == '\0') {
        return (int) numeric;
    }

    normalize_selector(token, normalized_token, sizeof(normalized_token));
    for (i = 0; controls && i < count; ++i) {
        char normalized_location[128];

        if (controls[i].control_id < 0) {
            continue;
        }
        if (strcasecmp(token, controls[i].location) == 0) {
            return controls[i].control_id;
        }

        normalize_selector(controls[i].location, normalized_location, sizeof(normalized_location));
        if (strcmp(normalized_token, normalized_location) == 0) {
            return controls[i].control_id;
        }
    }

    return -1;
}

int pfc_copy_controls(pfc_control_t **out_controls, size_t *out_count, char *error_buffer, size_t error_buffer_size)
{
    io_service_t plugin;
    char model[64];
    char plugin_name[128];
    int ok;

    plugin = get_platform_plugin(model, sizeof(model), plugin_name, sizeof(plugin_name));
    if (!plugin) {
        if (!get_machine_model(model, sizeof(model))) {
            set_error(error_buffer, error_buffer_size, "failed to determine PowerPC machine model");
        } else if (!lookup_g5_plugin_name(model)) {
            set_error(error_buffer, error_buffer_size, "unsupported PowerPC model %s; G5 support is currently limited to known tower/Xserve models", model);
        } else {
            set_error(error_buffer, error_buffer_size, "failed to find active IOPlatformPlugin for %s", model);
        }
        return 0;
    }

    ok = load_controls(plugin, out_controls, out_count);
    IOObjectRelease(plugin);
    if (!ok) {
        set_error(error_buffer, error_buffer_size, "failed to load IOHWControls from %s on %s",
            plugin_name[0] ? plugin_name : "IOPlatformPlugin",
            model[0] ? model : "this machine");
        return 0;
    }

    set_error(error_buffer, error_buffer_size, "%s", "");
    return 1;
}

int pfc_set_control_target(int control_id, int requested, int allow_pump,
    pfc_set_result_t *out_result, char *error_buffer, size_t error_buffer_size)
{
    io_service_t plugin;
    char model[64];
    char plugin_name[128];
    pfc_control_t *controls = NULL;
    pfc_control_t *after_controls = NULL;
    size_t control_count = 0;
    size_t after_count = 0;
    pfc_control_t *control = NULL;
    pfc_control_t *after = NULL;
    int clamped;
    kern_return_t force_result;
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

    plugin = get_platform_plugin(model, sizeof(model), plugin_name, sizeof(plugin_name));
    if (!plugin) {
        if (!get_machine_model(model, sizeof(model))) {
            set_error(error_buffer, error_buffer_size, "failed to determine PowerPC machine model");
        } else if (!lookup_g5_plugin_name(model)) {
            set_error(error_buffer, error_buffer_size, "unsupported PowerPC model %s; G5 support is currently limited to known tower/Xserve models", model);
        } else {
            set_error(error_buffer, error_buffer_size, "failed to find active IOPlatformPlugin for %s", model);
        }
        return 0;
    }

    if (!load_controls(plugin, &controls, &control_count)) {
        set_error(error_buffer, error_buffer_size, "failed to load IOHWControls from %s on %s",
            plugin_name[0] ? plugin_name : "IOPlatformPlugin",
            model[0] ? model : "this machine");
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
    force_result = set_plugin_forced_target(plugin, control_id, clamped);
    plugin_result = force_result;
    if (plugin_result == kIOReturnUnsupported || plugin_result == 0xe00002c7) {
        plugin_result = set_plugin_target(plugin, control_id, clamped);
    }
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
    if (force_result == KERN_SUCCESS && !after->raw_found && after->target_value != clamped) {
        kern_return_t target_result;

        free(after_controls);
        after_controls = NULL;
        after_count = 0;

        target_result = set_plugin_target(plugin, control_id, clamped);
        if (target_result == KERN_SUCCESS) {
            plugin_result = target_result;
            out_result->plugin_result = plugin_result;
            usleep(250000);

            if (!load_controls(plugin, &after_controls, &after_count)) {
                set_error(error_buffer, error_buffer_size, "failed to refresh IOHWControls after target-value write");
                goto done;
            }

            after = find_control(after_controls, after_count, control_id);
            if (!after) {
                set_error(error_buffer, error_buffer_size, "control %d disappeared after target-value write", control_id);
                goto done;
            }

            out_result->control = *after;
        }
    }

    if (plugin_result != KERN_SUCCESS) {
        set_error(error_buffer, error_buffer_size, "control write failed: 0x%08x", plugin_result);
        goto done;
    }

    if (after->raw_found) {
        if (after->raw_target_value != clamped) {
            set_error(error_buffer, error_buffer_size, "write did not stick to raw control state");
            goto done;
        }
    } else if (after->forced_target_value != clamped && after->target_value != clamped) {
        set_error(error_buffer, error_buffer_size, "write did not stick to plugin control state");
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

int pfc_release_control(int control_id, int allow_pump,
    pfc_set_result_t *out_result, char *error_buffer, size_t error_buffer_size)
{
    io_service_t plugin;
    char model[64];
    char plugin_name[128];
    pfc_control_t *controls = NULL;
    pfc_control_t *after_controls = NULL;
    size_t control_count = 0;
    size_t after_count = 0;
    pfc_control_t *control = NULL;
    pfc_control_t *after = NULL;
    kern_return_t plugin_result;
    int success = 0;

    if (!out_result) {
        set_error(error_buffer, error_buffer_size, "missing result output");
        return 0;
    }

    memset(out_result, 0, sizeof(*out_result));
    out_result->requested = -1;
    out_result->clamped = -1;
    out_result->plugin_result = kIOReturnError;

    plugin = get_platform_plugin(model, sizeof(model), plugin_name, sizeof(plugin_name));
    if (!plugin) {
        if (!get_machine_model(model, sizeof(model))) {
            set_error(error_buffer, error_buffer_size, "failed to determine PowerPC machine model");
        } else if (!lookup_g5_plugin_name(model)) {
            set_error(error_buffer, error_buffer_size, "unsupported PowerPC model %s; G5 support is currently limited to known tower/Xserve models", model);
        } else {
            set_error(error_buffer, error_buffer_size, "failed to find active IOPlatformPlugin for %s", model);
        }
        return 0;
    }

    if (!load_controls(plugin, &controls, &control_count)) {
        set_error(error_buffer, error_buffer_size, "failed to load IOHWControls from %s on %s",
            plugin_name[0] ? plugin_name : "IOPlatformPlugin",
            model[0] ? model : "this machine");
        goto done;
    }

    control = find_control(controls, control_count, control_id);
    if (!control) {
        set_error(error_buffer, error_buffer_size, "control %d not found", control_id);
        goto done;
    }

    if (control->is_pump && !allow_pump) {
        set_error(error_buffer, error_buffer_size, "refusing to release pump control without --allow-pump");
        goto done;
    }

    if (control->forced_target_value < 0) {
        out_result->control = *control;
        out_result->plugin_result = KERN_SUCCESS;
        set_error(error_buffer, error_buffer_size, "%s", "");
        success = 1;
        goto done;
    }

    plugin_result = release_plugin_forced_target(plugin, control_id);
    out_result->plugin_result = plugin_result;
    usleep(250000);

    if (!load_controls(plugin, &after_controls, &after_count)) {
        set_error(error_buffer, error_buffer_size, "failed to refresh IOHWControls after release");
        goto done;
    }

    after = find_control(after_controls, after_count, control_id);
    if (!after) {
        set_error(error_buffer, error_buffer_size, "control %d disappeared after release", control_id);
        goto done;
    }

    out_result->control = *after;
    if (plugin_result != KERN_SUCCESS) {
        set_error(error_buffer, error_buffer_size, "release-forced-control failed: 0x%08x", plugin_result);
        goto done;
    }

    if (after->forced_target_value >= 0) {
        set_error(error_buffer, error_buffer_size, "release did not clear forced control state");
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

int pfc_release_all_control_loops(char *error_buffer, size_t error_buffer_size)
{
    io_service_t plugin;
    char model[64];
    char plugin_name[128];
    CFTypeRef loops_ref;
    CFArrayRef loops;
    CFIndex count;
    CFIndex i;
    int any_attempted = 0;

    plugin = get_platform_plugin(model, sizeof(model), plugin_name, sizeof(plugin_name));
    if (!plugin) {
        if (!get_machine_model(model, sizeof(model))) {
            set_error(error_buffer, error_buffer_size, "failed to determine PowerPC machine model");
        } else if (!lookup_g5_plugin_name(model)) {
            set_error(error_buffer, error_buffer_size, "unsupported PowerPC model %s; G5 support is currently limited to known tower/Xserve models", model);
        } else {
            set_error(error_buffer, error_buffer_size, "failed to find active IOPlatformPlugin for %s", model);
        }
        return 0;
    }

    force_refresh_service(plugin);
    loops_ref = IORegistryEntryCreateCFProperty(plugin, CFSTR("IOHWCtrlLoops"), kCFAllocatorDefault, 0);
    if (!loops_ref || CFGetTypeID(loops_ref) != CFArrayGetTypeID()) {
        if (loops_ref) {
            CFRelease(loops_ref);
        }
        IOObjectRelease(plugin);
        set_error(error_buffer, error_buffer_size, "failed to load IOHWCtrlLoops from %s on %s",
            plugin_name[0] ? plugin_name : "IOPlatformPlugin",
            model[0] ? model : "this machine");
        return 0;
    }

    loops = (CFArrayRef) loops_ref;
    count = CFArrayGetCount(loops);
    for (i = 0; i < count; ++i) {
        CFTypeRef entry = CFArrayGetValueAtIndex(loops, i);
        int ctrlloop_id = -1;
        kern_return_t kr;

        if (!entry || CFGetTypeID(entry) != CFDictionaryGetTypeID()) {
            continue;
        }
        if (!get_int_property((CFDictionaryRef) entry, CFSTR("ctrlloop-id"), &ctrlloop_id) || ctrlloop_id < 0) {
            continue;
        }

        any_attempted = 1;
        kr = release_plugin_forced_ctrlloop(plugin, ctrlloop_id);
        if (kr != KERN_SUCCESS && kr != kIOReturnUnsupported && kr != 0xe00002c7) {
            CFRelease(loops_ref);
            IOObjectRelease(plugin);
            set_error(error_buffer, error_buffer_size, "release-forced-ctrlloop failed for loop %d: 0x%08x", ctrlloop_id, kr);
            return 0;
        }
    }

    CFRelease(loops_ref);
    IOObjectRelease(plugin);
    if (!any_attempted) {
        set_error(error_buffer, error_buffer_size, "no control loops were available to release");
        return 0;
    }

    set_error(error_buffer, error_buffer_size, "%s", "");
    return 1;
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
