#include "gagent_protocol.h"

#include <string.h>

static const uint8_t k_header[4] = {0x00, 0x00, 0x00, 0x03};

static size_t encode_varlen(size_t value, uint8_t *out, size_t cap)
{
    size_t n = 0;
    do {
        if (n >= cap) {
            return 0;
        }
        uint8_t b = value & 0x7f;
        value >>= 7;
        if (value != 0) {
            b |= 0x80;
        }
        out[n++] = b;
    } while (value != 0);
    return n;
}

static bool decode_varlen(const uint8_t *data,
                          size_t len,
                          size_t *value,
                          size_t *used)
{
    size_t multiplier = 1;
    size_t result = 0;
    for (size_t i = 0; i < len && i < 4; ++i) {
        uint8_t b = data[i];
        result += (size_t)(b & 0x7f) * multiplier;
        if ((b & 0x80) == 0) {
            *value = result;
            *used = i + 1;
            return true;
        }
        multiplier *= 128;
    }
    return false;
}

void gagent_stream_init(gagent_stream_t *stream)
{
    memset(stream, 0, sizeof(*stream));
}

static size_t find_header(const uint8_t *data, size_t len)
{
    if (len < sizeof(k_header)) {
        return len;
    }
    for (size_t i = 0; i + sizeof(k_header) <= len; ++i) {
        if (memcmp(data + i, k_header, sizeof(k_header)) == 0) {
            return i;
        }
    }
    return len;
}

void gagent_stream_feed(gagent_stream_t *stream,
                        const uint8_t *data,
                        size_t len,
                        gagent_frame_cb_t cb,
                        void *ctx)
{
    if (!stream || !data || len == 0) {
        return;
    }

    if (len > sizeof(stream->data) - stream->len) {
        /* A malformed / stale stream should not poison future packets. */
        stream->len = 0;
        if (len > sizeof(stream->data)) {
            data += len - sizeof(stream->data);
            len = sizeof(stream->data);
        }
    }

    memcpy(stream->data + stream->len, data, len);
    stream->len += len;

    while (stream->len > 0) {
        size_t h = find_header(stream->data, stream->len);
        if (h == stream->len) {
            /* Retain up to three trailing zero bytes that could begin a header. */
            size_t keep = 0;
            for (size_t i = stream->len; i > 0 && keep < 3; --i) {
                if (stream->data[i - 1] == 0x00) {
                    ++keep;
                } else {
                    break;
                }
            }
            if (keep > 0) {
                memmove(stream->data, stream->data + stream->len - keep, keep);
            }
            stream->len = keep;
            return;
        }

        if (h > 0) {
            memmove(stream->data, stream->data + h, stream->len - h);
            stream->len -= h;
        }

        if (stream->len < 5) {
            return;
        }

        size_t payload_len = 0;
        size_t len_bytes = 0;
        if (!decode_varlen(stream->data + 4, stream->len - 4,
                           &payload_len, &len_bytes)) {
            return;
        }

        size_t total = 4 + len_bytes + payload_len;
        if (total > sizeof(stream->data)) {
            /* Impossible for our buffer; drop one byte and resync. */
            memmove(stream->data, stream->data + 1, stream->len - 1);
            --stream->len;
            continue;
        }
        if (stream->len < total) {
            return;
        }

        if (cb) {
            cb(stream->data, total, ctx);
        }

        memmove(stream->data, stream->data + total, stream->len - total);
        stream->len -= total;
    }
}

bool gagent_parse_frame(const uint8_t *frame, size_t len, gagent_frame_view_t *out)
{
    if (!frame || !out || len < 8 || memcmp(frame, k_header, 4) != 0) {
        return false;
    }

    size_t payload_len = 0;
    size_t len_bytes = 0;
    if (!decode_varlen(frame + 4, len - 4, &payload_len, &len_bytes)) {
        return false;
    }

    size_t pos = 4 + len_bytes;
    if (pos + payload_len > len || payload_len < 3) {
        return false;
    }

    memset(out, 0, sizeof(*out));
    out->flag = frame[pos++];
    out->cmd = ((uint16_t)frame[pos] << 8) | frame[pos + 1];
    pos += 2;

    if (out->cmd == 0x0093 || out->cmd == 0x0094) {
        if (pos + 4 > len) {
            return false;
        }
        memcpy(out->sn, frame + pos, 4);
        out->has_sn = true;
        pos += 4;
    }

    size_t frame_end = 4 + len_bytes + payload_len;
    if (pos > frame_end) {
        return false;
    }
    out->content = frame + pos;
    out->content_len = frame_end - pos;
    return true;
}

size_t gagent_build_bind(uint8_t *out, size_t cap)
{
    static const uint8_t bind[] = {
        0x00, 0x00, 0x00, 0x03,
        0x03,
        0x00,
        0x00, 0x06,
    };
    if (!out || cap < sizeof(bind)) {
        return 0;
    }
    memcpy(out, bind, sizeof(bind));
    return sizeof(bind);
}

size_t gagent_build_login(const char *passcode, uint8_t *out, size_t cap)
{
    if (!passcode || !out) {
        return 0;
    }

    size_t pass_len = strlen(passcode);
    if (pass_len > 0xffff) {
        return 0;
    }

    /* payload = flag(1) + cmd(2) + passcode_len(2) + ASCII passcode */
    size_t payload_len = 5 + pass_len;
    uint8_t encoded_len[4];
    size_t len_len = encode_varlen(payload_len, encoded_len, sizeof(encoded_len));
    size_t total = 4 + len_len + payload_len;
    if (len_len == 0 || cap < total) {
        return 0;
    }

    size_t p = 0;
    memcpy(out + p, k_header, 4); p += 4;
    memcpy(out + p, encoded_len, len_len); p += len_len;
    out[p++] = 0x00;
    out[p++] = 0x00;
    out[p++] = 0x08;
    out[p++] = (uint8_t)(pass_len >> 8);
    out[p++] = (uint8_t)(pass_len & 0xff);
    memcpy(out + p, passcode, pass_len); p += pass_len;
    return p;
}

size_t gagent_build_power(bool on, uint8_t *out, size_t cap)
{
    /*
     * Reconstructed from the supplied mini-program's var_len datapoint packer.
     * Product has datapoints 1..34 => 5-byte adaptive datapoint mask.
     * Only DP1 (onOff, bool) is selected, so mask = 00 00 00 00 01.
     *
     * Header  00 00 00 03
     * Len     0E
     * Flag    00
     * CMD     00 93
     * SN      00 00 00 00
     * Action  11     (17 = App variable-length data -> Dev)
     * Mask    00 00 00 00 01
     * Data    00/01
     */
    static const uint8_t base[] = {
        0x00, 0x00, 0x00, 0x03,
        0x0e,
        0x00,
        0x00, 0x93,
        0x00, 0x00, 0x00, 0x00,
        0x11,
        0x00, 0x00, 0x00, 0x00, 0x01,
        0x00,
    };
    if (!out || cap < sizeof(base)) {
        return 0;
    }
    memcpy(out, base, sizeof(base));
    out[sizeof(base) - 1] = on ? 0x01 : 0x00;
    return sizeof(base);
}

bool gagent_extract_passcode(const gagent_frame_view_t *frame,
                             char *out,
                             size_t out_cap)
{
    if (!frame || frame->cmd != 0x0007 || frame->content_len < 2 ||
        !out || out_cap == 0) {
        return false;
    }

    size_t n = ((size_t)frame->content[0] << 8) | frame->content[1];
    if (2 + n > frame->content_len || n + 1 > out_cap) {
        return false;
    }
    memcpy(out, frame->content + 2, n);
    out[n] = '\0';
    return true;
}

bool gagent_login_ok(const gagent_frame_view_t *frame)
{
    return frame && frame->cmd == 0x0009 &&
           frame->content_len >= 1 && frame->content[0] == 0x00;
}
