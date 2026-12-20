#ifndef SKEUSE_WEB_IPC_H
#define SKEUSE_WEB_IPC_H

#include <stdint.h>
#include <stddef.h>
#include <errno.h>
#include <unistd.h>
#include <sys/types.h>

#define SKEUSE_WEB_SOCK_PATH   "/private/var/mobile/Library/Caches/skeuse_webd.sock"
#define SKEUSE_WEB_MAGIC_CMD   0x43424557u
#define SKEUSE_WEB_MAGIC_RSP   0x52424557u
#define SKEUSE_WEB_PROTO_VER   1u

#define SKEUSE_WEB_MAX_TABS    8u
#define SKEUSE_WEB_MAX_URL     4096u
#define SKEUSE_WEB_MAX_TITLE   512u
#define SKEUSE_WEB_MAX_TEXT    1024u
#define SKEUSE_WEB_MAX_PAYLOAD 8192u

enum skeuse_web_cmd_type {
    WEB_CMD_CREATE_TAB  = 1,
    WEB_CMD_LOAD_URL    = 2,
    WEB_CMD_RESIZE      = 3,
    WEB_CMD_TOUCH       = 4,
    WEB_CMD_SCROLL      = 5,
    WEB_CMD_KEY_INPUT   = 6,
    WEB_CMD_GO_BACK     = 7,
    WEB_CMD_GO_FORWARD  = 8,
    WEB_CMD_RELOAD      = 9,
    WEB_CMD_STOP        = 10,
    WEB_CMD_DESTROY_TAB = 11,
    WEB_CMD_SET_ACTIVE  = 12,
};

enum skeuse_web_evt_type {
    WEB_EVT_TAB_CREATED = 100,
    WEB_EVT_FRAME_READY = 101,
    WEB_EVT_META_UPDATE = 102,
    WEB_EVT_TEXT_FOCUS  = 103,
    WEB_EVT_ERROR       = 104,
};

enum skeuse_web_touch_phase {
    WEB_TOUCH_BEGAN     = 0,
    WEB_TOUCH_MOVED     = 1,
    WEB_TOUCH_ENDED     = 2,
    WEB_TOUCH_CANCELLED = 3,
};

enum skeuse_web_key_action {
    WEB_KEY_INSERT_TEXT = 0,
    WEB_KEY_BACKSPACE   = 1,
    WEB_KEY_RETURN      = 2,
};

struct skeuse_web_hdr {
    uint32_t magic;
    uint32_t version;
    uint32_t type;
    uint32_t tab_id;
    uint32_t payload_len;
};

struct skeuse_web_create_tab {
    uint32_t width;
    uint32_t height;
    uint32_t scale_x100;
};

struct skeuse_web_resize {
    uint32_t width;
    uint32_t height;
    uint32_t scale_x100;
};

struct skeuse_web_touch {
    uint32_t phase;
    uint32_t tap_count;
    int32_t  x_px;
    int32_t  y_px;
};

struct skeuse_web_scroll {
    int32_t  offset_x;
    int32_t  offset_y;
    uint32_t zoom_x1000;
};

struct skeuse_web_key_input {
    uint32_t action;
    uint32_t text_len;
};

struct skeuse_web_set_active {
    uint32_t active;
};

struct skeuse_web_tab_created {
    uint32_t tab_id;
    int32_t  status;
};

struct skeuse_web_frame_ready {
    uint32_t iosurface_id;
    uint32_t width;
    uint32_t height;
    uint32_t content_h;
    uint32_t content_w;
    uint32_t generation;
};

struct skeuse_web_meta_update {
    uint32_t progress_x1000;
    uint32_t can_back;
    uint32_t can_fwd;
    uint32_t loading;
    uint32_t has_error;
    uint32_t url_len;
    uint32_t title_len;
};

struct skeuse_web_text_focus {
    uint32_t focused;
    uint32_t input_type;
    int32_t  x_px;
    int32_t  y_px;
    uint32_t w_px;
    uint32_t h_px;
};

struct skeuse_web_error {
    int32_t  code;
    uint32_t msg_len;
};

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(struct skeuse_web_hdr) == 20, "hdr size mismatch");
_Static_assert(sizeof(struct skeuse_web_create_tab) == 12, "create_tab size mismatch");
_Static_assert(sizeof(struct skeuse_web_resize) == 12, "resize size mismatch");
_Static_assert(sizeof(struct skeuse_web_touch) == 16, "touch size mismatch");
_Static_assert(sizeof(struct skeuse_web_scroll) == 12, "scroll size mismatch");
_Static_assert(sizeof(struct skeuse_web_key_input) == 8, "key_input size mismatch");
_Static_assert(sizeof(struct skeuse_web_frame_ready) == 24, "frame_ready size mismatch");
_Static_assert(sizeof(struct skeuse_web_meta_update) == 28, "meta_update size mismatch");
#endif

static inline int skeuse_web_read_full(int fd, void *buf, size_t n) {
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, p + got, n - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) return -1;
        got += (size_t)r;
    }
    return 0;
}

static inline int skeuse_web_write_full(int fd, const void *buf, size_t n) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < n) {
        ssize_t w = write(fd, p + sent, n - sent);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (w == 0) return -1;
        sent += (size_t)w;
    }
    return 0;
}

#endif
