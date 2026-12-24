#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct solis_pipeline_s solis_pipeline_t;

typedef enum {
    SOLIS_C_STATE_NULL    = 0,
    SOLIS_C_STATE_READY   = 1,
    SOLIS_C_STATE_PAUSED  = 2,
    SOLIS_C_STATE_PLAYING = 3
} solis_c_state_t;

typedef struct {
    uint32_t type;  // Bitmask matching solis::MessageType (1=EOS, 2=ERROR, 4=WARN, 8=INFO, 16=STATE, 32=APP)
    int      code;
    uint64_t timestamp_ns;
    char     source_name[128];
    char     text[512];
    char     debug_info[256];
} solis_c_message_t;

void              solis_c_scan_plugins(const char* dir_path);
solis_pipeline_t* solis_c_pipeline_parse_launch(const char* pipeline_desc, char* err_buf, size_t err_buf_size);
void              solis_c_pipeline_destroy(solis_pipeline_t* pipe);
bool              solis_c_pipeline_set_state(solis_pipeline_t* pipe, solis_c_state_t state);

bool  solis_c_pipeline_set_property(solis_pipeline_t* pipe, const char* element_name, const char* key,
                                    const char* value);
bool  solis_c_pipeline_get_property(solis_pipeline_t* pipe, const char* element_name, const char* key, char* out_buf,
                                    size_t out_buf_size);
char* solis_c_pipeline_to_mermaid(solis_pipeline_t* pipe, const char* direction, bool include_props);
void  solis_c_string_free(char* str);

bool solis_c_bus_timed_pop(solis_pipeline_t* pipe, int timeout_ms, uint32_t filter_mask, solis_c_message_t* out_msg);

#ifdef __cplusplus
}
#endif
