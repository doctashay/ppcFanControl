#ifndef PPCFANCONTROLCORE_H
#define PPCFANCONTROLCORE_H

#include <IOKit/IOKitLib.h>
#include <stddef.h>
#include <stdio.h>

typedef struct pfc_control {
    int control_id;
    int current_value;
    int target_value;
    int forced_target_value;
    int min_value;
    int max_value;
    int safe_value;
    int range_explicit;
    int raw_found;
    int raw_current_value;
    int raw_target_value;
    int is_pump;
    char location[64];
    char type[32];
} pfc_control_t;

typedef struct pfc_set_result {
    int requested;
    int clamped;
    kern_return_t plugin_result;
    pfc_control_t control;
} pfc_set_result_t;

typedef enum pfc_output_mode {
    PFC_OUTPUT_TABLE = 0,
    PFC_OUTPUT_TSV = 1
} pfc_output_mode_t;

int pfc_resolve_control_id(const char *token, const pfc_control_t *controls, size_t count);
int pfc_copy_controls(pfc_control_t **out_controls, size_t *out_count, char *error_buffer, size_t error_buffer_size);
int pfc_set_control_target(int control_id, int requested, int allow_pump,
    pfc_set_result_t *out_result, char *error_buffer, size_t error_buffer_size);
int pfc_release_control(int control_id, int allow_pump,
    pfc_set_result_t *out_result, char *error_buffer, size_t error_buffer_size);
int pfc_release_all_control_loops(char *error_buffer, size_t error_buffer_size);
void pfc_free_controls(pfc_control_t *controls);
void pfc_print_controls(FILE *stream, pfc_control_t *controls, size_t count, pfc_output_mode_t output_mode);

#endif
