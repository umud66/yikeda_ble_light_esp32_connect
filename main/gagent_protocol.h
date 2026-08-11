#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GAGENT_STREAM_BUFFER_SIZE 2048

typedef struct {
    uint8_t flag;
    uint16_t cmd;
    bool has_sn;
    uint8_t sn[4];
    const uint8_t *content;
    size_t content_len;
} gagent_frame_view_t;

typedef struct {
    uint8_t data[GAGENT_STREAM_BUFFER_SIZE];
    size_t len;
} gagent_stream_t;

typedef void (*gagent_frame_cb_t)(const uint8_t *frame, size_t len, void *ctx);

void gagent_stream_init(gagent_stream_t *stream);
void gagent_stream_feed(gagent_stream_t *stream,
                        const uint8_t *data,
                        size_t len,
                        gagent_frame_cb_t cb,
                        void *ctx);

bool gagent_parse_frame(const uint8_t *frame, size_t len, gagent_frame_view_t *out);

size_t gagent_build_bind(uint8_t *out, size_t cap);
size_t gagent_build_login(const char *passcode, uint8_t *out, size_t cap);
size_t gagent_build_power(bool on, uint8_t *out, size_t cap);

bool gagent_extract_passcode(const gagent_frame_view_t *frame,
                             char *out,
                             size_t out_cap);
bool gagent_login_ok(const gagent_frame_view_t *frame);

#ifdef __cplusplus
}
#endif
