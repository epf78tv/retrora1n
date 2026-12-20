#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <syslog.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <mach-o/dyld.h>
#include <CoreFoundation/CoreFoundation.h>

#include "skeuse_web_ipc.h"

#define OFF_PATH "/private/var/tmp/skeuse_no_safari"

typedef void *id;
typedef void *SEL;
typedef void *Class;
typedef void *Method;
typedef void *Ivar;
typedef void (*IMP)(void);
typedef signed char BOOL_;
typedef void *IOSurfaceRef;

typedef struct { float x; float y; } CGPoint32;
typedef struct { float width; float height; } CGSize32;
typedef struct { CGPoint32 origin; CGSize32 size; } CGRect32;
typedef struct { uint32_t location; uint32_t length; } NSRange32;

static struct {
    Class (*getClass)(const char *);
    SEL   (*sel)(const char *);
    Method (*inst)(Class, SEL);
    IMP   (*getImp)(Method);
    IMP   (*setImp)(Method, IMP);
    Class (*allocPair)(Class, const char *, size_t);
    void  (*regPair)(Class);
    BOOL_ (*addMethod)(Class, SEL, IMP, const char *);
    Ivar  (*getIvar)(Class, const char *);
    ptrdiff_t (*ivarOffset)(Ivar);
    void *msg;
    void *msg_stret;
    IOSurfaceRef (*IOSurfaceLookup)(uint32_t csid);
    void (*dispatch_async_f)(void *queue, void *ctx, void (*work)(void *));
    void *main_queue;
    int (*open_fn)(const char *, int, ...);
} R;

static struct {
    CFStringRef (*StringCreateWithCString)(CFAllocatorRef, const char *, CFStringEncoding);
    Boolean     (*StringGetCString)(CFStringRef, char *, CFIndex, CFStringEncoding);
    CFURLRef    (*URLCreateWithString)(CFAllocatorRef, CFStringRef, CFURLRef);
    CFTypeID    (*StringGetTypeID)(void);
} C;

#define SELN(s) R.sel(s)
#define MSG0(r, o, s) ((r (*)(id, SEL))R.msg)((o), SELN(s))
#define MSG1(r, o, s, t1, a1) ((r (*)(id, SEL, t1))R.msg)((o), SELN(s), (a1))
#define MSG2(r, o, s, t1, a1, t2, a2) ((r (*)(id, SEL, t1, t2))R.msg)((o), SELN(s), (a1), (a2))

static void msg_stret_rect(CGRect32 *out, id obj, const char *sel) {
    ((void (*)(CGRect32 *, id, SEL))R.msg_stret)(out, obj, SELN(sel));
}

static void msg_stret_point1(CGPoint32 *out, id obj, const char *sel, id arg1) {
    ((void (*)(CGPoint32 *, id, SEL, id))R.msg_stret)(out, obj, SELN(sel), arg1);
}

struct safari_tab_slot {
    int          in_use;
    id           tab_doc;
    id           host_view;
    id           browser_view;
    id           kbd_field;
    uint32_t     tab_id;
    IOSurfaceRef cur_surface;
    uint32_t     cur_sid;
    uint32_t     width_px;
    uint32_t     height_px;
    uint32_t     content_h;
    int32_t      scroll_x;
    int32_t      scroll_y;
    int32_t      drag_start_x;
    int32_t      drag_start_y;
    int32_t      drag_base_sx;
    int32_t      drag_base_sy;
    int          drag_moved;
    float        progress;
    BOOL_        can_back;
    BOOL_        can_fwd;
    BOOL_        loading;
    BOOL_        did_notify_finish;
    BOOL_        awaiting_create;
    char         url[SKEUSE_WEB_MAX_URL + 1];
    char         pending_url[SKEUSE_WEB_MAX_URL + 1];
    char         title[SKEUSE_WEB_MAX_TITLE + 1];
};

static void safari_trace(const char *tag, const char *arg) {
    if (!R.open_fn) return;
    int fd = R.open_fn("/private/var/tmp/skeuse_np.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd < 0) return;
    char line[384];
    size_t n = 0;
    const char *pfx = "MobileSafari ";
    while (*pfx && n < sizeof(line) - 2) line[n++] = *pfx++;
    if (tag) while (*tag && n < sizeof(line) - 2) line[n++] = *tag++;
    if (arg) while (*arg && n < sizeof(line) - 2) line[n++] = *arg++;
    line[n++] = '\n';
    (void)write(fd, line, n);
    close(fd);
}

static void u32_to_str(uint32_t v, char *out) {
    char tmp[16];
    int n = 0;
    if (v == 0) { out[0] = '0'; out[1] = '\0'; return; }
    while (v > 0 && n < 15) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = '\0';
}

static float host_scale(id view) {
    static float s_screen_scale = 0.0f;
    if (s_screen_scale < 1.0f) {
        Class scr_cls = R.getClass("UIScreen");
        id scr = scr_cls ? MSG0(id, (id)scr_cls, "mainScreen") : NULL;
        float sc = scr ? MSG0(float, scr, "scale") : 2.0f;
        s_screen_scale = (sc >= 1.0f) ? sc : 2.0f;
    }
    if (view) {
        float vs = MSG0(float, view, "contentScaleFactor");
        if (vs > 1.0f) return vs;
    }
    return s_screen_scale;
}

static struct safari_tab_slot g_slots[SKEUSE_WEB_MAX_TABS];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_sock_fd = -1;
static int g_reader_started = 0;
static Class g_host_view_cls = NULL;
static int g_installed = 0;

static ptrdiff_t g_off_delegate = -1;
static ptrdiff_t g_off_browser_view = -1;

static id tab_get_ivar_obj(id tab, ptrdiff_t off) {
    if (!tab || off < 0) return NULL;
    return *(id *)((char *)tab + off);
}

static struct safari_tab_slot *slot_for_tab(id tab) {
    for (uint32_t i = 0; i < SKEUSE_WEB_MAX_TABS; i++) {
        if (g_slots[i].in_use && g_slots[i].tab_doc == tab) return &g_slots[i];
    }
    return NULL;
}

static struct safari_tab_slot *slot_for_host_view(id view) {
    for (uint32_t i = 0; i < SKEUSE_WEB_MAX_TABS; i++) {
        if (g_slots[i].in_use && g_slots[i].host_view == view) return &g_slots[i];
    }
    return NULL;
}

static struct safari_tab_slot *slot_for_id(uint32_t tab_id) {
    if (!tab_id) return NULL;
    for (uint32_t i = 0; i < SKEUSE_WEB_MAX_TABS; i++) {
        if (g_slots[i].in_use && g_slots[i].tab_id == tab_id) return &g_slots[i];
    }
    return NULL;
}

static void *ipc_reader_thread(void *arg);

static int ipc_connect_locked(void) {
    if (g_sock_fd >= 0) return 0;

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
#ifdef SO_NOSIGPIPE
    { int one = 1; (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)); }
#endif

    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    strncpy(sa.sun_path, SKEUSE_WEB_SOCK_PATH, sizeof(sa.sun_path) - 1);

    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        char eb[16];
        u32_to_str((uint32_t)errno, eb);
        safari_trace("safari-connect-fail errno=", eb);
        close(fd);
        return -1;
    }

    g_sock_fd = fd;
    if (!g_reader_started) {
        pthread_t th;
        if (pthread_create(&th, NULL, ipc_reader_thread, NULL) == 0) {
            pthread_detach(th);
            g_reader_started = 1;
        }
    }
    safari_trace("safari-connect ", "ok");
    syslog(LOG_NOTICE, "libSkeuSESafari: connected to skeuse_webd");
    return 0;
}

static int ipc_send_locked(uint32_t type, uint32_t tab_id,
                           const void *payload, uint32_t payload_len) {
    if (ipc_connect_locked() < 0) return -1;
    struct skeuse_web_hdr hdr;
    hdr.magic = SKEUSE_WEB_MAGIC_CMD;
    hdr.version = SKEUSE_WEB_PROTO_VER;
    hdr.type = type;
    hdr.tab_id = tab_id;
    hdr.payload_len = payload_len;

    if (skeuse_web_write_full(g_sock_fd, &hdr, sizeof(hdr)) < 0 ||
        (payload_len > 0 && skeuse_web_write_full(g_sock_fd, payload, payload_len) < 0)) {
        close(g_sock_fd);
        g_sock_fd = -1;
        return -1;
    }
    return 0;
}

struct frame_job {
    uint32_t tab_id;
    struct skeuse_web_frame_ready ev;
};

static void disable_browser_view_gestures(id bview);

static void apply_frame_on_main(void *ctx) {
    struct frame_job *job = (struct frame_job *)ctx;
    if (!job) return;

    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_id(job->tab_id);
    id host = s ? s->host_view : NULL;
    id bview = s ? s->browser_view : NULL;
    if (host) MSG0(id, host, "retain");
    pthread_mutex_unlock(&g_lock);

    if (bview) disable_browser_view_gestures(bview);

    if (host && R.IOSurfaceLookup && job->ev.iosurface_id != 0) {
        IOSurfaceRef surf = R.IOSurfaceLookup(job->ev.iosurface_id);
        if (surf) {
            Class catx = R.getClass("CATransaction");
            if (catx) {
                MSG0(void, (id)catx, "begin");
                MSG1(void, (id)catx, "setDisableActions:", BOOL_, 1);
            }
            id layer = MSG0(id, host, "layer");
            if (layer) {
                float sc = host_scale(host);
                MSG1(void, layer, "setContentsScale:", float, sc);
                MSG1(void, layer, "setContents:", id, NULL);
                MSG1(void, layer, "setContents:", id, (id)surf);
                MSG1(void, host, "setHidden:", BOOL_, 0);
                id sv = MSG0(id, host, "superview");
                if (sv) MSG1(void, sv, "bringSubviewToFront:", id, host);
            }
            if (catx) MSG0(void, (id)catx, "commit");
            if (job->ev.generation <= 3u) {
                char nb[16];
                u32_to_str(job->ev.iosurface_id, nb);
                safari_trace("safari-frame-ok sid=", nb);
            }

            pthread_mutex_lock(&g_lock);
            struct safari_tab_slot *s2 = slot_for_id(job->tab_id);
            if (s2) {
                if (s2->cur_surface) CFRelease((CFTypeRef)s2->cur_surface);
                s2->cur_surface = surf;
                s2->cur_sid = job->ev.iosurface_id;
                s2->width_px = job->ev.width;
                s2->height_px = job->ev.height;
                s2->content_h = job->ev.content_h;
                surf = NULL;
            }
            pthread_mutex_unlock(&g_lock);
            if (surf) CFRelease((CFTypeRef)surf);
        }
    }

    if (host) MSG0(void, host, "release");
    free(job);
}

struct meta_job {
    uint32_t tab_id;
    float    progress;
    BOOL_    can_back;
    BOOL_    can_fwd;
    BOOL_    loading;
    BOOL_    has_error;
    int      url_changed;
    int      title_changed;
};

static void apply_meta_on_main(void *ctx) {
    struct meta_job *job = (struct meta_job *)ctx;
    if (!job) return;

    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_id(job->tab_id);
    id tab = s ? s->tab_doc : NULL;
    BOOL_ was_loading = s ? s->loading : 0;
    BOOL_ need_finish = 0;
    if (s) {
        s->progress = job->loading ? job->progress : 0.0f;
        s->can_back = job->can_back;
        s->can_fwd  = job->can_fwd;
        s->loading  = job->loading;
        if (job->loading) {
            s->did_notify_finish = 0;
        } else if (!s->did_notify_finish) {
            s->did_notify_finish = 1;
            need_finish = 1;
        }
    }
    if (tab) MSG0(id, tab, "retain");
    pthread_mutex_unlock(&g_lock);

    if (tab) {
        id delegate = tab_get_ivar_obj(tab, g_off_delegate);
        if (delegate) {
            if (job->loading && !was_loading &&
                MSG1(BOOL_, delegate, "respondsToSelector:", SEL, SELN("tabDocumentDidStartLoading:"))) {
                MSG1(void, delegate, "tabDocumentDidStartLoading:", id, tab);
            }
            if (job->url_changed &&
                MSG1(BOOL_, delegate, "respondsToSelector:", SEL, SELN("tabDocumentDidUpdateURL:"))) {
                MSG1(void, delegate, "tabDocumentDidUpdateURL:", id, tab);
            }
            if (job->title_changed &&
                MSG1(BOOL_, delegate, "respondsToSelector:", SEL, SELN("tabDocumentDidUpdateTitle:"))) {
                MSG1(void, delegate, "tabDocumentDidUpdateTitle:", id, tab);
            }
            if (job->loading &&
                MSG1(BOOL_, delegate, "respondsToSelector:", SEL, SELN("tabDocument:progressChanged:"))) {
                MSG2(void, delegate, "tabDocument:progressChanged:", id, tab, float, job->progress);
            }
            if (MSG1(BOOL_, delegate, "respondsToSelector:", SEL, SELN("tabDocumentDidUpdateBackForward:"))) {
                MSG1(void, delegate, "tabDocumentDidUpdateBackForward:", id, tab);
            }
            if (need_finish) {
                if (MSG1(BOOL_, delegate, "respondsToSelector:", SEL, SELN("tabDocument:progressChanged:"))) {
                    MSG2(void, delegate, "tabDocument:progressChanged:", id, tab, float, 1.0f);
                }
                if (MSG1(BOOL_, delegate, "respondsToSelector:", SEL, SELN("tabDocument:didFinishLoadingWithError:"))) {

                    MSG2(void, delegate, "tabDocument:didFinishLoadingWithError:", id, tab, BOOL_, job->has_error);
                }
                if (MSG1(BOOL_, delegate, "respondsToSelector:", SEL, SELN("tabDocumentStoppedLoadingResource:"))) {
                    MSG1(void, delegate, "tabDocumentStoppedLoadingResource:", id, tab);
                }
            }
        }
        MSG0(void, tab, "release");
    }

    free(job);
}

struct focus_job {
    uint32_t tab_id;
    uint32_t focused;
};

static void apply_focus_on_main(void *ctx) {
    struct focus_job *job = (struct focus_job *)ctx;
    if (!job) return;

    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_id(job->tab_id);
    id target = s ? (s->kbd_field ? s->kbd_field : s->host_view) : NULL;
    if (target) MSG0(id, target, "retain");
    pthread_mutex_unlock(&g_lock);

    if (target) {
        if (job->focused) {

            CFStringRef sp = C.StringCreateWithCString(NULL, " ", kCFStringEncodingUTF8);
            if (sp) {
                MSG1(void, target, "setText:", id, (id)sp);
                CFRelease(sp);
            }
            BOOL_ ok = MSG0(BOOL_, target, "becomeFirstResponder");
            safari_trace("safari-kbd ", ok ? "show-ok" : "show-fail");
        } else {
            MSG0(BOOL_, target, "resignFirstResponder");
            safari_trace("safari-kbd ", "hide");
        }
        MSG0(void, target, "release");
    }
    free(job);
}

static void *ipc_reader_thread(void *arg) {
    (void)arg;
    uint8_t buf[SKEUSE_WEB_MAX_PAYLOAD + 1];

    for (;;) {
        pthread_mutex_lock(&g_lock);
        int fd = g_sock_fd;
        pthread_mutex_unlock(&g_lock);
        if (fd < 0) {
            usleep(250000);
            continue;
        }

        struct skeuse_web_hdr hdr;
        if (skeuse_web_read_full(fd, &hdr, sizeof(hdr)) < 0) {
            pthread_mutex_lock(&g_lock);
            if (g_sock_fd == fd) { close(g_sock_fd); g_sock_fd = -1; for (uint32_t i_ = 0; i_ < SKEUSE_WEB_MAX_TABS; i_++) g_slots[i_].tab_id = 0; }
            pthread_mutex_unlock(&g_lock);
            continue;
        }

        if (hdr.magic != SKEUSE_WEB_MAGIC_RSP ||
            hdr.version != SKEUSE_WEB_PROTO_VER ||
            hdr.payload_len > SKEUSE_WEB_MAX_PAYLOAD) {
            pthread_mutex_lock(&g_lock);
            if (g_sock_fd == fd) { close(g_sock_fd); g_sock_fd = -1; for (uint32_t i_ = 0; i_ < SKEUSE_WEB_MAX_TABS; i_++) g_slots[i_].tab_id = 0; }
            pthread_mutex_unlock(&g_lock);
            continue;
        }

        if (hdr.payload_len > 0 && skeuse_web_read_full(fd, buf, hdr.payload_len) < 0) {
            pthread_mutex_lock(&g_lock);
            if (g_sock_fd == fd) { close(g_sock_fd); g_sock_fd = -1; for (uint32_t i_ = 0; i_ < SKEUSE_WEB_MAX_TABS; i_++) g_slots[i_].tab_id = 0; }
            pthread_mutex_unlock(&g_lock);
            continue;
        }
        buf[hdr.payload_len] = '\0';

        if (hdr.type == WEB_EVT_TAB_CREATED &&
            hdr.payload_len >= sizeof(struct skeuse_web_tab_created)) {
            struct skeuse_web_tab_created rsp;
            memcpy(&rsp, buf, sizeof(rsp));
            if (rsp.status == 0 && rsp.tab_id != 0) {
                char idb[16];
                u32_to_str(rsp.tab_id, idb);
                safari_trace("safari-tab-created id=", idb);
                pthread_mutex_lock(&g_lock);
                for (uint32_t i = 0; i < SKEUSE_WEB_MAX_TABS; i++) {
                    if (g_slots[i].in_use && g_slots[i].tab_id == 0 && g_slots[i].awaiting_create) {
                        g_slots[i].tab_id = rsp.tab_id;
                        g_slots[i].awaiting_create = 0;
                        if (g_slots[i].pending_url[0] != '\0') {
                            safari_trace("safari-send-pending ", g_slots[i].pending_url);
                            ipc_send_locked(WEB_CMD_LOAD_URL, rsp.tab_id,
                                            g_slots[i].pending_url,
                                            (uint32_t)strlen(g_slots[i].pending_url));
                            strncpy(g_slots[i].url, g_slots[i].pending_url, SKEUSE_WEB_MAX_URL);
                            g_slots[i].url[SKEUSE_WEB_MAX_URL] = '\0';
                            g_slots[i].pending_url[0] = '\0';
                        }
                        break;
                    }
                }
                pthread_mutex_unlock(&g_lock);
            }
        } else if (hdr.type == WEB_EVT_FRAME_READY &&
                   hdr.payload_len >= sizeof(struct skeuse_web_frame_ready)) {
            struct frame_job *job = (struct frame_job *)malloc(sizeof(*job));
            if (job) {
                job->tab_id = hdr.tab_id;
                memcpy(&job->ev, buf, sizeof(job->ev));
                R.dispatch_async_f(R.main_queue, job, apply_frame_on_main);
            }
        } else if (hdr.type == WEB_EVT_META_UPDATE &&
                   hdr.payload_len >= sizeof(struct skeuse_web_meta_update)) {
            struct skeuse_web_meta_update m;
            memcpy(&m, buf, sizeof(m));

            uint32_t rem = hdr.payload_len - (uint32_t)sizeof(m);
            if (m.url_len <= SKEUSE_WEB_MAX_URL && m.title_len <= SKEUSE_WEB_MAX_TITLE &&
                m.url_len <= rem && m.title_len <= rem - m.url_len) {
                int url_ch = 0, title_ch = 0;
                pthread_mutex_lock(&g_lock);
                struct safari_tab_slot *s = slot_for_id(hdr.tab_id);
                if (s) {
                    if (m.url_len > 0 && m.url_len <= SKEUSE_WEB_MAX_URL) {
                        if (strncmp(s->url, (const char *)(buf + sizeof(m)), m.url_len) != 0 ||
                            s->url[m.url_len] != '\0') {
                            memcpy(s->url, buf + sizeof(m), m.url_len);
                            s->url[m.url_len] = '\0';
                            url_ch = 1;
                        }
                    }
                    if (m.title_len > 0 && m.title_len <= SKEUSE_WEB_MAX_TITLE) {
                        const char *tp = (const char *)(buf + sizeof(m) + m.url_len);
                        if (strncmp(s->title, tp, m.title_len) != 0 || s->title[m.title_len] != '\0') {
                            memcpy(s->title, tp, m.title_len);
                            s->title[m.title_len] = '\0';
                            title_ch = 1;
                        }
                    }
                }
                pthread_mutex_unlock(&g_lock);

                struct meta_job *job = (struct meta_job *)malloc(sizeof(*job));
                if (job) {
                    job->tab_id = hdr.tab_id;
                    job->progress = (float)m.progress_x1000 / 1000.0f;
                    job->can_back = m.can_back ? 1 : 0;
                    job->can_fwd  = m.can_fwd ? 1 : 0;
                    job->loading  = m.loading ? 1 : 0;
                    job->has_error = m.has_error ? 1 : 0;
                    job->url_changed = url_ch;
                    job->title_changed = title_ch;
                    R.dispatch_async_f(R.main_queue, job, apply_meta_on_main);
                }
            }
        } else if (hdr.type == WEB_EVT_TEXT_FOCUS &&
                   hdr.payload_len >= sizeof(struct skeuse_web_text_focus)) {
            struct skeuse_web_text_focus tf;
            memcpy(&tf, buf, sizeof(tf));
            struct focus_job *job = (struct focus_job *)malloc(sizeof(*job));
            if (job) {
                job->tab_id = hdr.tab_id;
                job->focused = tf.focused;
                R.dispatch_async_f(R.main_queue, job, apply_focus_on_main);
            }
        }
    }
    return NULL;
}

static void disable_browser_view_gestures(id bview) {
    if (!bview) return;
    id grs = MSG0(id, bview, "gestureRecognizers");
    if (grs) {
        unsigned long cnt = MSG0(unsigned long, grs, "count");
        for (unsigned long i = 0; i < cnt; i++) {
            id gr = MSG1(id, grs, "objectAtIndex:", unsigned long, i);
            if (gr) MSG1(void, gr, "setEnabled:", BOOL_, 0);
        }
    }
    id sv = MSG0(id, bview, "superview");
    Class uiscroll = R.getClass("UIScrollView");
    if (sv && uiscroll && MSG1(BOOL_, sv, "isKindOfClass:", Class, uiscroll)) {
        MSG1(void, sv, "setDelaysContentTouches:", BOOL_, 0);
        MSG1(void, sv, "setScrollEnabled:", BOOL_, 0);
    }
}

static void hv_handle_tap(id self, SEL _cmd, id gr) {
    (void)_cmd;
    if (!gr) return;

    if (MSG0(long, gr, "state") != 3) return;

    CGPoint32 pt;
    msg_stret_point1(&pt, gr, "locationInView:", self);
    float scale = host_scale(self);

    struct skeuse_web_touch ev;
    ev.tap_count = 1u;
    ev.x_px = (int32_t)(pt.x * scale);
    ev.y_px = (int32_t)(pt.y * scale);
    if (ev.x_px < 0) ev.x_px = 0;
    if (ev.y_px < 0) ev.y_px = 0;

    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_host_view(self);
    if (s && s->tab_id) {
        ev.phase = WEB_TOUCH_BEGAN;
        ipc_send_locked(WEB_CMD_TOUCH, s->tab_id, &ev, sizeof(ev));
        ev.phase = WEB_TOUCH_ENDED;
        ipc_send_locked(WEB_CMD_TOUCH, s->tab_id, &ev, sizeof(ev));
    }
    pthread_mutex_unlock(&g_lock);

    {
        char msg[64];
        char xb[16], yb[16];
        u32_to_str((uint32_t)ev.x_px, xb);
        u32_to_str((uint32_t)ev.y_px, yb);
        size_t n = 0;
        const char *p1 = "x=", *p2 = " y=";
        while (*p1 && n < sizeof(msg) - 1) msg[n++] = *p1++;
        for (size_t i = 0; xb[i] && n < sizeof(msg) - 1; i++) msg[n++] = xb[i];
        while (*p2 && n < sizeof(msg) - 1) msg[n++] = *p2++;
        for (size_t i = 0; yb[i] && n < sizeof(msg) - 1; i++) msg[n++] = yb[i];
        msg[n] = '\0';
        safari_trace("safari-touch ", msg);
    }
}

static void hv_handle_pan(id self, SEL _cmd, id gr) {
    (void)_cmd;
    if (!gr) return;
    long st = MSG0(long, gr, "state");
    float scale = host_scale(self);

    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_host_view(self);
    if (s && s->tab_id) {
        if (st == 1) {
            s->drag_base_sx = s->scroll_x;
            s->drag_base_sy = s->scroll_y;
            s->drag_moved = 1;
        } else if (st == 2) {
            CGPoint32 tr;
            msg_stret_point1(&tr, gr, "translationInView:", self);
            int32_t nx = s->drag_base_sx - (int32_t)(tr.x * scale);
            int32_t ny = s->drag_base_sy - (int32_t)(tr.y * scale);
            if (nx < 0) nx = 0;
            if (ny < 0) ny = 0;
            if (s->content_h > s->height_px && ny > (int32_t)(s->content_h - s->height_px)) {
                ny = (int32_t)(s->content_h - s->height_px);
            }
            s->scroll_x = nx;
            s->scroll_y = ny;
            struct skeuse_web_scroll sc = { nx, ny, 1000u };
            ipc_send_locked(WEB_CMD_SCROLL, s->tab_id, &sc, sizeof(sc));
        } else if (st == 3 || st == 4) {
            s->drag_moved = 0;
        }
    }
    pthread_mutex_unlock(&g_lock);
}

static BOOL_ hv_can_become_first_responder(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return 1;
}

static BOOL_ hv_has_text(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return 1;
}

static void hv_insert_text(id self, SEL _cmd, id text_str) {
    (void)_cmd;
    if (!text_str || CFGetTypeID((CFTypeRef)text_str) != C.StringGetTypeID()) return;
    char buf[SKEUSE_WEB_MAX_TEXT + 1];
    if (!C.StringGetCString((CFStringRef)text_str, buf, (CFIndex)sizeof(buf), kCFStringEncodingUTF8)) return;
    uint32_t len = (uint32_t)strlen(buf);
    if (len == 0) return;

    uint8_t pkt[sizeof(struct skeuse_web_key_input) + SKEUSE_WEB_MAX_TEXT];
    struct skeuse_web_key_input *ki = (struct skeuse_web_key_input *)pkt;
    if (len == 1 && (buf[0] == '\n' || buf[0] == '\r')) {
        ki->action = WEB_KEY_RETURN;
        ki->text_len = 0;
    } else {
        if (len > SKEUSE_WEB_MAX_TEXT) len = SKEUSE_WEB_MAX_TEXT;
        ki->action = WEB_KEY_INSERT_TEXT;
        ki->text_len = len;
        memcpy(pkt + sizeof(*ki), buf, len);
    }

    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_host_view(self);
    if (s && s->tab_id) {
        ipc_send_locked(WEB_CMD_KEY_INPUT, s->tab_id, pkt,
                        (uint32_t)(sizeof(*ki) + ki->text_len));
    }
    pthread_mutex_unlock(&g_lock);
}

static void hv_delete_backward(id self, SEL _cmd) {
    (void)_cmd;
    struct skeuse_web_key_input ki = { WEB_KEY_BACKSPACE, 0 };
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_host_view(self);
    if (s && s->tab_id) {
        ipc_send_locked(WEB_CMD_KEY_INPUT, s->tab_id, &ki, sizeof(ki));
    }
    pthread_mutex_unlock(&g_lock);
}

static BOOL_ hv_tf_should_change(id self, SEL _cmd, id tf, NSRange32 range, id repl_str) {
    (void)_cmd; (void)tf; (void)range;
    if (!repl_str || CFGetTypeID((CFTypeRef)repl_str) != C.StringGetTypeID()) return 0;
    char buf[SKEUSE_WEB_MAX_TEXT + 1];
    if (!C.StringGetCString((CFStringRef)repl_str, buf, (CFIndex)sizeof(buf), kCFStringEncodingUTF8)) {
        return 0;
    }
    uint32_t len = (uint32_t)strlen(buf);
    if (len == 0) {
        hv_delete_backward(self, NULL);
    } else {
        hv_insert_text(self, NULL, repl_str);
    }
    return 0;
}

static BOOL_ hv_tf_should_return(id self, SEL _cmd, id tf) {
    (void)_cmd;
    struct skeuse_web_key_input ki = { WEB_KEY_RETURN, 0 };
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_host_view(self);
    if (s && s->tab_id) {
        ipc_send_locked(WEB_CMD_KEY_INPUT, s->tab_id, &ki, sizeof(ki));
    }
    pthread_mutex_unlock(&g_lock);
    if (tf) MSG0(BOOL_, tf, "resignFirstResponder");
    return 0;
}

static void host_send_touch(id self, id touches, uint32_t phase) {
    id touch = touches ? MSG0(id, touches, "anyObject") : NULL;
    if (!touch) return;

    CGPoint32 pt;
    msg_stret_point1(&pt, touch, "locationInView:", self);
    uint32_t taps = (uint32_t)MSG0(unsigned long, touch, "tapCount");

    float scale = host_scale(self);

    struct skeuse_web_touch ev;
    ev.phase = phase;
    ev.tap_count = taps;
    ev.x_px = (int32_t)(pt.x * scale);
    ev.y_px = (int32_t)(pt.y * scale);

    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_host_view(self);
    if (s && s->tab_id) {
        if (phase == WEB_TOUCH_BEGAN) {
            s->drag_start_x = ev.x_px;
            s->drag_start_y = ev.y_px;
            s->drag_base_sx = s->scroll_x;
            s->drag_base_sy = s->scroll_y;
            s->drag_moved = 0;
            ipc_send_locked(WEB_CMD_TOUCH, s->tab_id, &ev, sizeof(ev));
        } else if (phase == WEB_TOUCH_MOVED) {
            int32_t dx = ev.x_px - s->drag_start_x;
            int32_t dy = ev.y_px - s->drag_start_y;
            if (dx > 16 || dx < -16 || dy > 16 || dy < -16) s->drag_moved = 1;
            if (s->drag_moved) {
                int32_t nx = s->drag_base_sx - dx;
                int32_t ny = s->drag_base_sy - dy;
                if (nx < 0) nx = 0;
                if (ny < 0) ny = 0;
                if (s->content_h > s->height_px && ny > (int32_t)(s->content_h - s->height_px)) {
                    ny = (int32_t)(s->content_h - s->height_px);
                }
                s->scroll_x = nx;
                s->scroll_y = ny;
                struct skeuse_web_scroll sc = { nx, ny, 1000u };
                ipc_send_locked(WEB_CMD_SCROLL, s->tab_id, &sc, sizeof(sc));
            } else {
                ipc_send_locked(WEB_CMD_TOUCH, s->tab_id, &ev, sizeof(ev));
            }
        } else {
            if (!s->drag_moved) {
                ipc_send_locked(WEB_CMD_TOUCH, s->tab_id, &ev, sizeof(ev));
            }
            s->drag_moved = 0;
        }
    }
    pthread_mutex_unlock(&g_lock);
}

static void hv_touches_began(id self, SEL _cmd, id touches, id event) {
    (void)_cmd; (void)event;
    host_send_touch(self, touches, WEB_TOUCH_BEGAN);
}
static void hv_touches_moved(id self, SEL _cmd, id touches, id event) {
    (void)_cmd; (void)event;
    host_send_touch(self, touches, WEB_TOUCH_MOVED);
}
static void hv_touches_ended(id self, SEL _cmd, id touches, id event) {
    (void)_cmd; (void)event;
    host_send_touch(self, touches, WEB_TOUCH_ENDED);
}
static void hv_touches_cancelled(id self, SEL _cmd, id touches, id event) {
    (void)_cmd; (void)event;
    host_send_touch(self, touches, WEB_TOUCH_CANCELLED);
}

static void hv_layout_subviews(id self, SEL _cmd) {
    (void)_cmd;
    CGRect32 b;
    msg_stret_rect(&b, self, "bounds");
    float scale = host_scale(self);

    uint32_t w = (uint32_t)(b.size.width * scale);
    uint32_t h = (uint32_t)(b.size.height * scale);
    if (w < 16 || h < 16) return;

    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_host_view(self);
    if (s && s->tab_id && (w != s->width_px || h != s->height_px)) {
        struct skeuse_web_resize req = { w, h, (uint32_t)(scale * 100.0f) };
        ipc_send_locked(WEB_CMD_RESIZE, s->tab_id, &req, sizeof(req));
    }
    pthread_mutex_unlock(&g_lock);
}

static void register_host_view_class(void) {
    if (g_host_view_cls) return;
    Class uiview = R.getClass("UIView");
    if (!uiview) return;
    Class cls = R.allocPair(uiview, "SkeuWebHostView", 0);
    if (!cls) return;
    R.addMethod(cls, SELN("touchesBegan:withEvent:"), (IMP)hv_touches_began, "v@:@@");
    R.addMethod(cls, SELN("touchesMoved:withEvent:"), (IMP)hv_touches_moved, "v@:@@");
    R.addMethod(cls, SELN("touchesEnded:withEvent:"), (IMP)hv_touches_ended, "v@:@@");
    R.addMethod(cls, SELN("touchesCancelled:withEvent:"), (IMP)hv_touches_cancelled, "v@:@@");
    R.addMethod(cls, SELN("skeuHandleTap:"), (IMP)hv_handle_tap, "v@:@");
    R.addMethod(cls, SELN("skeuHandlePan:"), (IMP)hv_handle_pan, "v@:@");
    R.addMethod(cls, SELN("canBecomeFirstResponder"), (IMP)hv_can_become_first_responder, "c@:");
    R.addMethod(cls, SELN("hasText"), (IMP)hv_has_text, "c@:");
    R.addMethod(cls, SELN("insertText:"), (IMP)hv_insert_text, "v@:@");
    R.addMethod(cls, SELN("deleteBackward"), (IMP)hv_delete_backward, "v@:");
    R.addMethod(cls, SELN("textField:shouldChangeCharactersInRange:replacementString:"),
                (IMP)hv_tf_should_change, "c@:@{NSRange=II}@");
    R.addMethod(cls, SELN("textFieldShouldReturn:"), (IMP)hv_tf_should_return, "c@:@");
    R.addMethod(cls, SELN("layoutSubviews"), (IMP)hv_layout_subviews, "v@:");
    R.regPair(cls);
    g_host_view_cls = cls;
}

static void (*o_create_doc_view)(id, SEL);
static void w_create_doc_view(id self, SEL _cmd) {
    o_create_doc_view(self, _cmd);

    id bview = tab_get_ivar_obj(self, g_off_browser_view);
    if (!bview || !g_host_view_cls) return;

    CGRect32 bounds;
    msg_stret_rect(&bounds, bview, "bounds");
    if (bounds.size.width < 1.0f || bounds.size.height < 1.0f) {
        bounds.origin.x = 0.0f; bounds.origin.y = 0.0f;
        bounds.size.width = 320.0f; bounds.size.height = 460.0f;
    }

    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if ((s && s->host_view) || ipc_connect_locked() < 0) {
        pthread_mutex_unlock(&g_lock);
        return;
    }

    if (!s) {
        for (uint32_t i = 0; i < SKEUSE_WEB_MAX_TABS; i++) {
            if (!g_slots[i].in_use) {
                memset(&g_slots[i], 0, sizeof(g_slots[i]));
                g_slots[i].in_use = 1;
                g_slots[i].tab_doc = self;
                s = &g_slots[i];
                break;
            }
        }
    }
    if (!s) {
        pthread_mutex_unlock(&g_lock);
        return;
    }

    id hv = MSG0(id, (id)g_host_view_cls, "alloc");
    hv = ((id (*)(id, SEL, CGRect32))R.msg)(hv, SELN("initWithFrame:"), bounds);
    if (!hv) {
        s->in_use = 0;
        pthread_mutex_unlock(&g_lock);
        return;
    }

    float scale = host_scale(NULL);
    MSG1(void, hv, "setAutoresizingMask:", unsigned long, 18ul);
    MSG1(void, hv, "setUserInteractionEnabled:", BOOL_, 1);
    MSG1(void, hv, "setContentScaleFactor:", float, scale);
    {
        id layer = MSG0(id, hv, "layer");
        if (layer) MSG1(void, layer, "setContentsScale:", float, scale);
    }
    {
        Class tap_cls = R.getClass("UITapGestureRecognizer");
        Class pan_cls = R.getClass("UIPanGestureRecognizer");
        id tap_gr = tap_cls ? MSG2(id, MSG0(id, (id)tap_cls, "alloc"),
                                   "initWithTarget:action:", id, hv, SEL, SELN("skeuHandleTap:")) : NULL;
        id pan_gr = pan_cls ? MSG2(id, MSG0(id, (id)pan_cls, "alloc"),
                                   "initWithTarget:action:", id, hv, SEL, SELN("skeuHandlePan:")) : NULL;
        if (tap_gr) {
            MSG1(void, tap_gr, "setNumberOfTapsRequired:", unsigned long, 1ul);
            MSG1(void, tap_gr, "setCancelsTouchesInView:", BOOL_, 1);
            MSG1(void, tap_gr, "setDelaysTouchesBegan:", BOOL_, 0);
            if (pan_gr) MSG1(void, tap_gr, "requireGestureRecognizerToFail:", id, pan_gr);
            MSG1(void, hv, "addGestureRecognizer:", id, tap_gr);
            MSG0(void, tap_gr, "release");
        }
        if (pan_gr) {
            MSG1(void, pan_gr, "setCancelsTouchesInView:", BOOL_, 1);
            MSG1(void, pan_gr, "setDelaysTouchesBegan:", BOOL_, 0);
            MSG1(void, hv, "addGestureRecognizer:", id, pan_gr);
            MSG0(void, pan_gr, "release");
        }
    }
    {

        Class tf_cls = R.getClass("UITextField");
        if (tf_cls) {
            CGRect32 tfr = { { -10.0f, -10.0f }, { 1.0f, 1.0f } };
            id tf = MSG0(id, (id)tf_cls, "alloc");
            tf = ((id (*)(id, SEL, CGRect32))R.msg)(tf, SELN("initWithFrame:"), tfr);
            if (tf) {
                MSG1(void, tf, "setAlpha:", float, 0.01f);
                MSG1(void, tf, "setAutocorrectionType:", long, 1l);
                MSG1(void, tf, "setAutocapitalizationType:", long, 0l);
                MSG1(void, tf, "setReturnKeyType:", long, 1l);
                MSG1(void, tf, "setDelegate:", id, hv);
                CFStringRef sp = C.StringCreateWithCString(NULL, " ", kCFStringEncodingUTF8);
                if (sp) { MSG1(void, tf, "setText:", id, (id)sp); CFRelease(sp); }
                MSG1(void, hv, "addSubview:", id, tf);
                s->kbd_field = tf;
            }
        }
    }
    s->host_view = hv;
    s->browser_view = bview;

    pthread_mutex_unlock(&g_lock);
    disable_browser_view_gestures(bview);
    MSG1(void, bview, "addSubview:", id, hv);
    pthread_mutex_lock(&g_lock);
    if (!s->in_use || s->host_view != hv) { pthread_mutex_unlock(&g_lock); return; }
    struct skeuse_web_create_tab req;
    req.width = (uint32_t)(bounds.size.width * scale);
    req.height = (uint32_t)(bounds.size.height * scale);
    req.scale_x100 = (uint32_t)(scale * 100.0f);
    safari_trace("safari-create-tab ", "");
    s->awaiting_create = 1;
    ipc_send_locked(WEB_CMD_CREATE_TAB, 0, &req, sizeof(req));
    pthread_mutex_unlock(&g_lock);
}

static int url_is_http(const char *u) {
    return (strncmp(u, "http://", 7) == 0 || strncmp(u, "https://", 8) == 0);
}

static void notify_delegate_load_start(id self) {
    id del = tab_get_ivar_obj(self, g_off_delegate);
    if (!del) return;
    if (MSG1(BOOL_, del, "respondsToSelector:", SEL, SELN("tabDocumentDidUpdateURL:"))) {
        MSG1(void, del, "tabDocumentDidUpdateURL:", id, self);
    }
    if (MSG1(BOOL_, del, "respondsToSelector:", SEL, SELN("tabDocumentDidStartLoading:"))) {
        MSG1(void, del, "tabDocumentDidStartLoading:", id, self);
    }
}

static int safari_dispatch_load_url(id self, const char *ubuf) {
    if (!ubuf || !url_is_http(ubuf)) return 0;

    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (!s && ipc_connect_locked() == 0) {

        for (uint32_t i = 0; i < SKEUSE_WEB_MAX_TABS; i++) {
            if (!g_slots[i].in_use) {
                memset(&g_slots[i], 0, sizeof(g_slots[i]));
                g_slots[i].in_use = 1;
                g_slots[i].tab_doc = self;
                s = &g_slots[i];
                break;
            }
        }
    }
    if (s && s->tab_id == 0 && ipc_connect_locked() == 0) {
        strncpy(s->pending_url, ubuf, SKEUSE_WEB_MAX_URL);
        s->pending_url[SKEUSE_WEB_MAX_URL] = '\0';
        strncpy(s->url, ubuf, SKEUSE_WEB_MAX_URL);
        s->url[SKEUSE_WEB_MAX_URL] = '\0';
        s->loading = 1;
        s->did_notify_finish = 0;
        s->progress = 0.15f;
        int need_view = (s->host_view == NULL);
        if (!need_view && !s->awaiting_create) {

            float sc = host_scale(s->host_view);
            struct skeuse_web_create_tab creq = {
                s->width_px ? s->width_px : 640u,
                s->height_px ? s->height_px : 920u,
                (uint32_t)(sc * 100.0f)
            };
            s->awaiting_create = 1;
            ipc_send_locked(WEB_CMD_CREATE_TAB, 0, &creq, sizeof(creq));
        }
        pthread_mutex_unlock(&g_lock);
        safari_trace("safari-load-pending ", ubuf);
        if (need_view) MSG0(void, self, "_createDocumentView");
        notify_delegate_load_start(self);
        return 1;
    }
    if (s && s->tab_id && ipc_send_locked(WEB_CMD_LOAD_URL, s->tab_id, ubuf, (uint32_t)strlen(ubuf)) == 0) {
        strncpy(s->url, ubuf, SKEUSE_WEB_MAX_URL);
        s->url[SKEUSE_WEB_MAX_URL] = '\0';
        s->scroll_x = 0; s->scroll_y = 0;
        s->loading = 1;
        s->did_notify_finish = 0;
        s->progress = 0.15f;
        pthread_mutex_unlock(&g_lock);
        safari_trace("safari-load-sent ", ubuf);
        notify_delegate_load_start(self);
        return 1;
    }
    pthread_mutex_unlock(&g_lock);
    safari_trace("safari-load-miss ", ubuf);
    return 0;
}

static void (*o_load_url)(id, SEL, id, BOOL_);
static void w_load_url(id self, SEL _cmd, id url, BOOL_ user_driven) {
    char ubuf[SKEUSE_WEB_MAX_URL + 1];
    CFStringRef abs_str = url ? (CFStringRef)MSG0(id, url, "absoluteString") : NULL;
    if (abs_str && CFGetTypeID(abs_str) == C.StringGetTypeID() &&
        C.StringGetCString(abs_str, ubuf, (CFIndex)sizeof(ubuf), kCFStringEncodingUTF8) &&
        safari_dispatch_load_url(self, ubuf)) {
        return;
    }
    o_load_url(self, _cmd, url, user_driven);
}

static void (*o_load_request)(id, SEL, id, BOOL_);
static void w_load_request(id self, SEL _cmd, id req, BOOL_ user_driven) {
    char ubuf[SKEUSE_WEB_MAX_URL + 1];
    id url = req ? MSG0(id, req, "URL") : NULL;
    CFStringRef abs_str = url ? (CFStringRef)MSG0(id, url, "absoluteString") : NULL;
    if (abs_str && CFGetTypeID(abs_str) == C.StringGetTypeID() &&
        C.StringGetCString(abs_str, ubuf, (CFIndex)sizeof(ubuf), kCFStringEncodingUTF8) &&
        safari_dispatch_load_url(self, ubuf)) {
        return;
    }
    o_load_request(self, _cmd, req, user_driven);
}

static void (*o_load_bookmark_url)(id, SEL, id, unsigned int);
static void w_load_bookmark_url(id self, SEL _cmd, id url, unsigned int bid) {
    char ubuf[SKEUSE_WEB_MAX_URL + 1];
    CFStringRef abs_str = url ? (CFStringRef)MSG0(id, url, "absoluteString") : NULL;
    if (abs_str && CFGetTypeID(abs_str) == C.StringGetTypeID() &&
        C.StringGetCString(abs_str, ubuf, (CFIndex)sizeof(ubuf), kCFStringEncodingUTF8) &&
        safari_dispatch_load_url(self, ubuf)) {
        return;
    }
    o_load_bookmark_url(self, _cmd, url, bid);
}

static void (*o_load_user_typed)(id, SEL, id);
static void w_load_user_typed(id self, SEL _cmd, id addr_str) {
    char raw[SKEUSE_WEB_MAX_URL + 1];
    char norm[SKEUSE_WEB_MAX_URL + 1];
    if (addr_str && CFGetTypeID((CFTypeRef)addr_str) == C.StringGetTypeID() &&
        C.StringGetCString((CFStringRef)addr_str, raw, (CFIndex)sizeof(raw), kCFStringEncodingUTF8)) {
        const char *p = raw;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        size_t len = strlen(p);
        while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t' || p[len - 1] == '\r' || p[len - 1] == '\n')) len--;
        if (len > 0 && len < sizeof(norm) - 48) {
            char trimmed[SKEUSE_WEB_MAX_URL + 1];
            memcpy(trimmed, p, len);
            trimmed[len] = '\0';
            int has_space = (strchr(trimmed, ' ') != NULL || strchr(trimmed, '\t') != NULL);
            int has_dot = (strchr(trimmed, '.') != NULL);
            if (url_is_http(trimmed)) {
                if (safari_dispatch_load_url(self, trimmed)) return;
            } else if (!has_space && has_dot && strstr(trimmed, "://") == NULL &&
                       strncmp(trimmed, "about:", 6) != 0 &&
                       strncmp(trimmed, "javascript:", 11) != 0 &&
                       strncmp(trimmed, "data:", 5) != 0 &&
                       strncmp(trimmed, "mailto:", 7) != 0 &&
                       strncmp(trimmed, "tel:", 4) != 0) {
                memcpy(norm, "https://", 8);
                memcpy(norm + 8, trimmed, len + 1);
                if (safari_dispatch_load_url(self, norm)) return;
            } else if (strstr(trimmed, "://") == NULL &&
                       strncmp(trimmed, "about:", 6) != 0 &&
                       strncmp(trimmed, "javascript:", 11) != 0) {

                static const char hex[] = "0123456789ABCDEF";
                const char *pfx = "https://www.google.com/search?q=";
                size_t o = strlen(pfx);
                memcpy(norm, pfx, o);
                for (size_t i = 0; i < len && o + 4 < sizeof(norm); i++) {
                    unsigned char c = (unsigned char)trimmed[i];
                    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
                        norm[o++] = (char)c;
                    } else if (c == ' ') {
                        norm[o++] = '+';
                    } else {
                        norm[o++] = '%';
                        norm[o++] = hex[(c >> 4) & 0xf];
                        norm[o++] = hex[c & 0xf];
                    }
                }
                norm[o] = '\0';
                if (safari_dispatch_load_url(self, norm)) return;
            }
        }
    }
    o_load_user_typed(self, _cmd, addr_str);
}

static void (*o_go_back)(id, SEL);
static void w_go_back(id self, SEL _cmd) {
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s && s->tab_id && ipc_send_locked(WEB_CMD_GO_BACK, s->tab_id, NULL, 0) == 0) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    pthread_mutex_unlock(&g_lock);
    o_go_back(self, _cmd);
}

static void (*o_go_fwd)(id, SEL);
static void w_go_fwd(id self, SEL _cmd) {
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s && s->tab_id && ipc_send_locked(WEB_CMD_GO_FORWARD, s->tab_id, NULL, 0) == 0) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    pthread_mutex_unlock(&g_lock);
    o_go_fwd(self, _cmd);
}

static void (*o_reload)(id, SEL);
static void w_reload(id self, SEL _cmd) {
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s && s->tab_id && ipc_send_locked(WEB_CMD_RELOAD, s->tab_id, NULL, 0) == 0) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    pthread_mutex_unlock(&g_lock);
    o_reload(self, _cmd);
}

static void (*o_stop)(id, SEL);
static void w_stop(id self, SEL _cmd) {
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s && s->tab_id && ipc_send_locked(WEB_CMD_STOP, s->tab_id, NULL, 0) == 0) {
        s->loading = 0;
        pthread_mutex_unlock(&g_lock);
        return;
    }
    pthread_mutex_unlock(&g_lock);
    o_stop(self, _cmd);
}

static BOOL_ (*o_can_back)(id, SEL);
static BOOL_ w_can_back(id self, SEL _cmd) {
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s && s->tab_id) {
        BOOL_ v = s->can_back;
        pthread_mutex_unlock(&g_lock);
        return v;
    }
    pthread_mutex_unlock(&g_lock);
    return o_can_back(self, _cmd);
}

static BOOL_ (*o_can_fwd)(id, SEL);
static BOOL_ w_can_fwd(id self, SEL _cmd) {
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s && s->tab_id) {
        BOOL_ v = s->can_fwd;
        pthread_mutex_unlock(&g_lock);
        return v;
    }
    pthread_mutex_unlock(&g_lock);
    return o_can_fwd(self, _cmd);
}

static BOOL_ (*o_is_loading)(id, SEL);
static BOOL_ w_is_loading(id self, SEL _cmd) {
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s && s->tab_id) {
        BOOL_ v = s->loading;
        pthread_mutex_unlock(&g_lock);
        return v;
    }
    pthread_mutex_unlock(&g_lock);
    return o_is_loading(self, _cmd);
}

static float (*o_est_prog)(id, SEL);
static float w_est_prog(id self, SEL _cmd) {
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s && s->tab_id) {
        float v = s->progress;
        pthread_mutex_unlock(&g_lock);
        return v;
    }
    pthread_mutex_unlock(&g_lock);
    return o_est_prog(self, _cmd);
}

static id (*o_url)(id, SEL);
static id w_url(id self, SEL _cmd) {
    char ubuf[SKEUSE_WEB_MAX_URL + 1];
    int has = 0;
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s && s->tab_id && s->url[0] != '\0') {
        strncpy(ubuf, s->url, SKEUSE_WEB_MAX_URL);
        ubuf[SKEUSE_WEB_MAX_URL] = '\0';
        has = 1;
    }
    pthread_mutex_unlock(&g_lock);
    if (has) {
        CFStringRef cs = C.StringCreateWithCString(NULL, ubuf, kCFStringEncodingUTF8);
        CFURLRef cu = cs ? C.URLCreateWithString(NULL, cs, NULL) : NULL;
        if (cs) CFRelease(cs);
        if (cu) return MSG0(id, (id)cu, "autorelease");
    }
    return o_url(self, _cmd);
}

static id (*o_url_string)(id, SEL);
static id w_url_string(id self, SEL _cmd) {
    char ubuf[SKEUSE_WEB_MAX_URL + 1];
    int has = 0;
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s && s->url[0] != '\0') {
        strncpy(ubuf, s->url, SKEUSE_WEB_MAX_URL);
        ubuf[SKEUSE_WEB_MAX_URL] = '\0';
        has = 1;
    }
    pthread_mutex_unlock(&g_lock);
    if (has) {
        CFStringRef cs = C.StringCreateWithCString(NULL, ubuf, kCFStringEncodingUTF8);
        if (cs) return MSG0(id, (id)cs, "autorelease");
    }
    return o_url_string(self, _cmd);
}

static id (*o_url_string_no_scheme)(id, SEL);
static id w_url_string_no_scheme(id self, SEL _cmd) {
    char ubuf[SKEUSE_WEB_MAX_URL + 1];
    int has = 0;
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s && s->url[0] != '\0') {
        strncpy(ubuf, s->url, SKEUSE_WEB_MAX_URL);
        ubuf[SKEUSE_WEB_MAX_URL] = '\0';
        has = 1;
    }
    pthread_mutex_unlock(&g_lock);
    if (has) {
        const char *p = ubuf;
        if (strncmp(p, "https://", 8) == 0) p += 8;
        else if (strncmp(p, "http://", 7) == 0) p += 7;
        CFStringRef cs = C.StringCreateWithCString(NULL, p, kCFStringEncodingUTF8);
        if (cs) return MSG0(id, (id)cs, "autorelease");
    }
    return o_url_string_no_scheme(self, _cmd);
}

static id (*o_raw_title)(id, SEL);
static id w_raw_title(id self, SEL _cmd) {
    char tbuf[SKEUSE_WEB_MAX_TITLE + 1];
    int has = 0;
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s && s->tab_id && s->title[0] != '\0') {
        strncpy(tbuf, s->title, SKEUSE_WEB_MAX_TITLE);
        tbuf[SKEUSE_WEB_MAX_TITLE] = '\0';
        has = 1;
    }
    pthread_mutex_unlock(&g_lock);
    if (has) {
        CFStringRef cs = C.StringCreateWithCString(NULL, tbuf, kCFStringEncodingUTF8);
        if (cs) return MSG0(id, (id)cs, "autorelease");
    }
    return o_raw_title(self, _cmd);
}

static id (*o_title)(id, SEL);
static id w_title(id self, SEL _cmd) {
    char tbuf[SKEUSE_WEB_MAX_TITLE + 1];
    int has = 0;
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s && s->tab_id && s->title[0] != '\0') {
        strncpy(tbuf, s->title, SKEUSE_WEB_MAX_TITLE);
        tbuf[SKEUSE_WEB_MAX_TITLE] = '\0';
        has = 1;
    }
    pthread_mutex_unlock(&g_lock);
    if (has) {
        CFStringRef cs = C.StringCreateWithCString(NULL, tbuf, kCFStringEncodingUTF8);
        if (cs) return MSG0(id, (id)cs, "autorelease");
    }
    return o_title(self, _cmd);
}

static void (*o_set_active)(id, SEL, BOOL_);
static void w_set_active(id self, SEL _cmd, BOOL_ active) {
    o_set_active(self, _cmd, active);
    id host = NULL;
    id bview = NULL;
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s && s->tab_id) {
        struct skeuse_web_set_active req = { active ? 1u : 0u };
        ipc_send_locked(WEB_CMD_SET_ACTIVE, s->tab_id, &req, sizeof(req));
        if (active && s->host_view) {
            host = s->host_view;
            bview = s->browser_view;
            MSG0(id, host, "retain");
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (host) {
        if (bview) disable_browser_view_gestures(bview);
        MSG1(void, host, "setHidden:", BOOL_, 0);
        id sv = MSG0(id, host, "superview");
        if (sv) MSG1(void, sv, "bringSubviewToFront:", id, host);
        MSG0(void, host, "release");
    }
}

static void (*o_prep_release)(id, SEL);
static void w_prep_release(id self, SEL _cmd) {
    id hv = NULL;
    id kf = NULL;
    IOSurfaceRef surf = NULL;
    pthread_mutex_lock(&g_lock);
    struct safari_tab_slot *s = slot_for_tab(self);
    if (s) {
        if (s->tab_id) ipc_send_locked(WEB_CMD_DESTROY_TAB, s->tab_id, NULL, 0);
        hv = s->host_view;
        kf = s->kbd_field;
        surf = s->cur_surface;
        memset(s, 0, sizeof(*s));
    }
    pthread_mutex_unlock(&g_lock);

    if (kf) {
        MSG1(void, kf, "setDelegate:", id, NULL);
        MSG0(void, kf, "removeFromSuperview");
        MSG0(void, kf, "release");
    }
    if (hv) {
        MSG0(void, hv, "removeFromSuperview");
        MSG0(void, hv, "release");
    }
    if (surf) CFRelease((CFTypeRef)surf);
    o_prep_release(self, _cmd);
}

static int hook(const char *cls, const char *sel, IMP w, void *orig) {
    Class c = R.getClass(cls);
    Method m = c ? R.inst(c, SELN(sel)) : NULL;
    if (!m) return 0;
    *(IMP *)orig = R.getImp(m);
    R.setImp(m, w);
    return 1;
}

static void try_install(void) {
    if (g_installed) return;
    Class td = R.getClass("TabDocument");
    if (!td || !R.getClass("UIView")) return;

    Ivar iv_del = R.getIvar(td, "_delegate");
    Ivar iv_bv  = R.getIvar(td, "_browserView");
    if (iv_del) g_off_delegate = R.ivarOffset(iv_del);
    if (iv_bv)  g_off_browser_view = R.ivarOffset(iv_bv);

    register_host_view_class();

    int n = 0;
    n += hook("TabDocument", "_createDocumentView",    (IMP)w_create_doc_view, &o_create_doc_view);
    n += hook("TabDocument", "loadURL:userDriven:",    (IMP)w_load_url,        &o_load_url);
    n += hook("TabDocument", "loadRequest:userDriven:",(IMP)w_load_request,    &o_load_request);
    n += hook("TabDocument", "loadBookmarkURL:updatingReadingListBookmarkWithBookmarkID:",
                                                       (IMP)w_load_bookmark_url, &o_load_bookmark_url);
    n += hook("TabDocument", "loadUserTypedAddress:",  (IMP)w_load_user_typed, &o_load_user_typed);
    n += hook("TabDocument", "goBack",                 (IMP)w_go_back,         &o_go_back);
    n += hook("TabDocument", "goForward",              (IMP)w_go_fwd,          &o_go_fwd);
    n += hook("TabDocument", "reload",                 (IMP)w_reload,          &o_reload);
    n += hook("TabDocument", "stopLoading",            (IMP)w_stop,            &o_stop);
    n += hook("TabDocument", "canGoBack",              (IMP)w_can_back,        &o_can_back);
    n += hook("TabDocument", "canGoForward",           (IMP)w_can_fwd,         &o_can_fwd);
    n += hook("TabDocument", "isLoading",              (IMP)w_is_loading,      &o_is_loading);
    n += hook("TabDocument", "estimatedProgress",      (IMP)w_est_prog,        &o_est_prog);
    n += hook("TabDocument", "URL",                    (IMP)w_url,             &o_url);
    n += hook("TabDocument", "URLString",              (IMP)w_url_string,      &o_url_string);
    n += hook("TabDocument", "URLStringWithoutScheme", (IMP)w_url_string_no_scheme, &o_url_string_no_scheme);
    n += hook("TabDocument", "rawTitle",               (IMP)w_raw_title,       &o_raw_title);
    n += hook("TabDocument", "title",                  (IMP)w_title,           &o_title);
    n += hook("TabDocument", "setActive:",             (IMP)w_set_active,      &o_set_active);
    n += hook("TabDocument", "_prepareWebViewRelease", (IMP)w_prep_release,    &o_prep_release);

    g_installed = 1;
    {
        char nb[16];
        u32_to_str((uint32_t)n, nb);
        safari_trace("safari-hooks-installed n=", nb);
    }
    syslog(LOG_NOTICE, "libSkeuSESafari: installed %d/18 TabDocument hooks (off_del=%td off_bv=%td)",
           n, g_off_delegate, g_off_browser_view);
}

static void on_add_image(const struct mach_header *mh, intptr_t slide) {
    (void)mh; (void)slide;
    if (!g_installed) try_install();
}

__attribute__((constructor))
static void skeuse_safari_init(void) {
    const char *(*getprogname_)(void) = (const char *(*)(void))dlsym(RTLD_DEFAULT, "getprogname");
    const char *me = getprogname_ ? getprogname_() : NULL;
    if (!me || strcmp(me, "MobileSafari") != 0) return;

    int (*open_)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_DEFAULT, "open");
    if (!open_) return;
    R.open_fn = open_;
    extern int skeuse_enh_disabled(const char *key, const char *tmp_off);
    if (skeuse_enh_disabled("safari", OFF_PATH)) return;

    static const struct { void **p; const char *n; } sym[] = {
        { (void **)&R.getClass,         "objc_getClass" },
        { (void **)&R.sel,              "sel_registerName" },
        { (void **)&R.inst,             "class_getInstanceMethod" },
        { (void **)&R.getImp,           "method_getImplementation" },
        { (void **)&R.setImp,           "method_setImplementation" },
        { (void **)&R.allocPair,        "objc_allocateClassPair" },
        { (void **)&R.regPair,          "objc_registerClassPair" },
        { (void **)&R.addMethod,        "class_addMethod" },
        { (void **)&R.getIvar,          "class_getInstanceVariable" },
        { (void **)&R.ivarOffset,       "ivar_getOffset" },
        { (void **)&R.msg,              "objc_msgSend" },
        { (void **)&R.msg_stret,        "objc_msgSend_stret" },
        { (void **)&R.IOSurfaceLookup,  "IOSurfaceLookup" },
        { (void **)&R.dispatch_async_f, "dispatch_async_f" },
        { (void **)&R.main_queue,       "_dispatch_main_q" },
        { (void **)&C.StringCreateWithCString, "CFStringCreateWithCString" },
        { (void **)&C.StringGetCString,        "CFStringGetCString" },
        { (void **)&C.URLCreateWithString,     "CFURLCreateWithString" },
        { (void **)&C.StringGetTypeID,         "CFStringGetTypeID" },
    };
    for (unsigned i = 0; i < sizeof(sym) / sizeof(*sym); i++) {
        if (!(*sym[i].p = dlsym(RTLD_DEFAULT, sym[i].n))) return;
    }

    try_install();
    _dyld_register_func_for_add_image(on_add_image);
}
