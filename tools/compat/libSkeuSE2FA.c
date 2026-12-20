#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <dlfcn.h>
#include <unistd.h>
#include <errno.h>
#include <syslog.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/time.h>
#include <mach-o/dyld.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>

#define OFF_PATH        "/private/var/tmp/skeuse_no_2fa"
#define GSAD_SOCK_PATH  "/private/var/mobile/Library/Caches/skeuse_gsad.sock"

#define GSA_MAGIC_REQ   0x51415347u
#define GSA_MAGIC_RSP   0x52415347u
#define GSA_PROTO_VER   1u

enum {
    GSA_CMD_BEGIN  = 1,
    GSA_CMD_SUBMIT = 2,
    GSA_CMD_CANCEL = 3,
};

enum {
    GSA_STATUS_PASSTHROUGH = 0,
    GSA_STATUS_CODE_SENT   = 1,
    GSA_STATUS_OK          = 2,
    GSA_STATUS_BAD_CODE    = 3,
};

enum {
    CLIENT_ICLOUD = 1,
    CLIENT_ITUNES = 2,
    CLIENT_ESS    = 3,
};

enum {
    S2FA_PASSTHROUGH = 0,
    S2FA_OK          = 1,
    S2FA_CANCELLED   = 2,
};

#define GSA_SID_LEN      16u
#define GSA_MAX_FIELD    512u
#define GSA_IO_TIMEOUT_S 15

typedef void *id;
typedef void *SEL;
typedef void *Class;
typedef void *Method;
typedef void *Ivar;
typedef void (*IMP)(void);
typedef signed char BOOL_;

static struct {
    Class (*getClass)(const char *);
    SEL (*sel)(const char *);
    Method (*inst)(Class, SEL);
    IMP (*getImp)(Method);
    IMP (*setImp)(Method, IMP);
    Class (*allocPair)(Class, const char *, size_t);
    void (*regPair)(Class);
    BOOL_ (*addMethod)(Class, SEL, IMP, const char *);
    Ivar (*getIvar)(Class, const char *);
    ptrdiff_t (*ivarOffset)(Ivar);
    void *msg;

    dispatch_semaphore_t (*sem_create)(long);
    long (*sem_wait)(dispatch_semaphore_t, dispatch_time_t);
    long (*sem_signal)(dispatch_semaphore_t);
    void *main_q;

    void *(*cfun_create)(CFAllocatorRef, CFTimeInterval, CFOptionFlags, SInt32 *, CFDictionaryRef);
    SInt32 (*cfun_recv)(void *, CFTimeInterval, CFOptionFlags *);
    CFStringRef (*cfun_get_val)(void *, CFIndex);
} R;

static struct {
    CFStringRef (*StringCreateWithCString)(CFAllocatorRef, const char *, CFStringEncoding);
    Boolean (*StringGetCString)(CFStringRef, char *, CFIndex, CFStringEncoding);
    CFIndex (*StringGetLength)(CFStringRef);
    CFTypeID (*StringGetTypeID)(void);
    CFArrayRef (*ArrayCreate)(CFAllocatorRef, const void **, CFIndex, const CFArrayCallBacks *);
    CFNumberRef (*NumberCreate)(CFAllocatorRef, CFNumberType, const void *);
    CFRunLoopRef (*RunLoopGetCurrent)(void);
    SInt32 (*RunLoopRunInMode)(CFStringRef, CFTimeInterval, Boolean);
    const CFArrayCallBacks *ArrayCallBacks;
    const CFDictionaryKeyCallBacks *DictKeyCallBacks;
    const CFDictionaryValueCallBacks *DictValCallBacks;
    CFBooleanRef BoolTrue;
    CFStringRef RunLoopDefaultMode;

    CFStringRef kHeader;
    CFStringRef kMessage;
    CFStringRef kDefaultBtn;
    CFStringRef kAltBtn;
    CFStringRef kTextFieldTitles;
} C;

enum {
    S_TITLE, S_MSG, S_MSG_RETRY, S_CANCEL, S_OK, S_PLACEHOLDER,
    S_KB_TYPES, S_AUTOCORR, S_AUTOCAP, S_ALLOW_SETUP,
    S_COUNT
};
static const char *const kStr[S_COUNT] = {
    "Apple ID Verification Code",
    "Enter the verification code sent to your trusted Apple devices.",
    "Incorrect verification code. Enter the 6-digit code sent to your trusted Apple devices.",
    "Cancel",
    "OK",
    "6-digit code",
    "KeyboardTypes",
    "SBUserNotificationTextAutocorrectionType",
    "SBUserNotificationTextAutocapitalizationType",
    "SBUserNotificationAllowInSetup",
};
static CFStringRef S[S_COUNT];

#define SELN(s) R.sel(s)
#define MSG0(r, o, s) ((r (*)(id, SEL))R.msg)((o), SELN(s))
#define MSG1(r, o, s, t1, a1) ((r (*)(id, SEL, t1))R.msg)((o), SELN(s), (a1))
#define MSG2(r, o, s, t1, a1, t2, a2) ((r (*)(id, SEL, t1, t2))R.msg)((o), SELN(s), (a1), (a2))
#define MSG3(r, o, s, t1, a1, t2, a2, t3, a3) \
    ((r (*)(id, SEL, t1, t2, t3))R.msg)((o), SELN(s), (a1), (a2), (a3))

static void secure_zero(void *p, size_t n) {
    volatile uint8_t *vp = (volatile uint8_t *)p;
    while (n--) *vp++ = 0;
}

static int nsstr_to_cstr(id obj, char *out, size_t out_sz) {
    if (!obj || !out || out_sz < 2) return 0;
    if (CFGetTypeID((CFTypeRef)obj) != C.StringGetTypeID()) return 0;
    return C.StringGetCString((CFStringRef)obj, out, (CFIndex)out_sz, kCFStringEncodingUTF8) ? 1 : 0;
}

static int read_full(int fd, void *buf, size_t n) {
    uint8_t *p = (uint8_t *)buf;
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r <= 0) {
            if (r < 0 && errno == EINTR) continue;
            return -1;
        }
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

static int write_full(int fd, const void *buf, size_t n) {
    const uint8_t *p = (const uint8_t *)buf;
    while (n) {
        ssize_t r = write(fd, p, n);
        if (r <= 0) {
            if (r < 0 && errno == EINTR) continue;
            return -1;
        }
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

static int gsad_connect(void) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct timeval tv = { .tv_sec = GSA_IO_TIMEOUT_S, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    strlcpy(sa.sun_path, GSAD_SOCK_PATH, sizeof sa.sun_path);
    if (connect(fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int gsad_rpc(uint32_t cmd, uint32_t client_id,
                    const void *f1, uint32_t l1,
                    const void *f2, uint32_t l2,
                    uint32_t *out_status, void *out_buf, uint32_t out_cap, uint32_t *out_len) {
    if (out_status) *out_status = GSA_STATUS_PASSTHROUGH;
    if (out_len) *out_len = 0;
    if (l1 > GSA_MAX_FIELD || l2 > GSA_MAX_FIELD) return -1;

    int fd = gsad_connect();
    if (fd < 0) return -1;

    uint32_t req[6] = { GSA_MAGIC_REQ, GSA_PROTO_VER, cmd, client_id, l1, l2 };
    int ok = !write_full(fd, req, sizeof req)
          && (!l1 || !write_full(fd, f1, l1))
          && (!l2 || !write_full(fd, f2, l2));

    uint32_t rsp[3] = { 0, 0, 0 };
    if (ok && !read_full(fd, rsp, sizeof rsp) && rsp[0] == GSA_MAGIC_RSP && rsp[2] <= out_cap) {
        if (!rsp[2] || !read_full(fd, out_buf, rsp[2])) {
            if (out_status) *out_status = rsp[1];
            if (out_len) *out_len = rsp[2];
            close(fd);
            return 0;
        }
    }
    close(fd);
    return -1;
}

static int extract_6_digits(const char *raw, char out_code[7]) {
    int n = 0;
    if (!raw) return 0;
    for (const char *p = raw; *p; p++) {
        if (*p == ' ' || *p == '-' || *p == '\t' || *p == '\n' || *p == '\r') continue;
        if (*p >= '0' && *p <= '9') {
            if (n < 6) out_code[n++] = *p;
            else return 0;
        } else {
            return 0;
        }
    }
    if (n != 6) { secure_zero(out_code, 7); return 0; }
    out_code[6] = '\0';
    return 1;
}

static pthread_mutex_t g_prompt_lock = PTHREAD_MUTEX_INITIALIZER;
static Class g_delegate_cls;
static volatile int g_alert_done;
static volatile int g_alert_ok;
static char g_alert_buf[64];
static dispatch_semaphore_t g_alert_sem;

static void alert_clicked(id self, SEL _cmd, id alertView, long buttonIndex) {
    (void)self; (void)_cmd;
    g_alert_ok = (buttonIndex == 1) ? 1 : 0;
    if (g_alert_ok && alertView) {
        id tf = MSG1(id, alertView, "textFieldAtIndex:", long, 0);
        id txt = tf ? MSG0(id, tf, "text") : NULL;
        nsstr_to_cstr(txt, g_alert_buf, sizeof g_alert_buf);
    }
    g_alert_done = 1;
    if (g_alert_sem && R.sem_signal) R.sem_signal(g_alert_sem);
}

static void ensure_delegate_class(void) {
    if (g_delegate_cls) return;
    Class base = R.getClass("NSObject");
    if (!base) return;
    Class c = R.allocPair(base, "SkeuSE2FAAlertDelegate", 0);
    if (!c) { g_delegate_cls = R.getClass("SkeuSE2FAAlertDelegate"); return; }
    R.addMethod(c, SELN("alertView:clickedButtonAtIndex:"), (IMP)alert_clicked, "v@:@i");
    R.regPair(c);
    g_delegate_cls = c;
}

static int prompt_uikit(int is_retry, char out_code[7]) {
    Class uiAppCls = R.getClass("UIApplication");
    Class alertCls = R.getClass("UIAlertView");
    if (!uiAppCls || !alertCls || !MSG0(id, (id)uiAppCls, "sharedApplication")) return -1;
    ensure_delegate_class();
    if (!g_delegate_cls) return -1;

    g_alert_done = 0;
    g_alert_ok = 0;
    secure_zero(g_alert_buf, sizeof g_alert_buf);

    int on_main = 0;
    Class threadCls = R.getClass("NSThread");
    if (threadCls) on_main = MSG0(BOOL_, (id)threadCls, "isMainThread") ? 1 : 0;
    g_alert_sem = (!on_main && R.sem_create) ? R.sem_create(0) : NULL;

    void (^show_block)(void) = ^{
        id del = MSG0(id, MSG0(id, (id)g_delegate_cls, "alloc"), "init");
        id alert = MSG0(id, (id)alertCls, "alloc");

        alert = ((id (*)(id, SEL, id, id, id, id, id, ...))R.msg)(
            alert,
            SELN("initWithTitle:message:delegate:cancelButtonTitle:otherButtonTitles:"),
            (id)S[S_TITLE],
            (id)S[is_retry ? S_MSG_RETRY : S_MSG],
            del,
            (id)S[S_CANCEL],
            (id)S[S_OK],
            (id)NULL);
        if (alert) {
            MSG1(void, alert, "setAlertViewStyle:", long, 2);
            id tf = MSG1(id, alert, "textFieldAtIndex:", long, 0);
            if (tf) {
                MSG1(void, tf, "setKeyboardType:", long, 4);
                MSG1(void, tf, "setAutocorrectionType:", long, 1);
                MSG1(void, tf, "setAutocapitalizationType:", long, 0);
                MSG1(void, tf, "setPlaceholder:", id, (id)S[S_PLACEHOLDER]);
            }
            MSG0(void, alert, "show");
            MSG0(void, alert, "release");
        }

        if (del) MSG0(void, del, "autorelease");
    };

    if (on_main) {
        show_block();
        while (!g_alert_done) {
            C.RunLoopRunInMode(C.RunLoopDefaultMode, 0.05, true);
        }
    } else if (R.main_q) {
        dispatch_async((dispatch_queue_t)R.main_q, show_block);
        if (g_alert_sem && R.sem_wait) {
            R.sem_wait(g_alert_sem, DISPATCH_TIME_FOREVER);
        } else {
            while (!g_alert_done) usleep(50000);
        }
    } else {
        return -1;
    }

    if (g_alert_sem) {
        dispatch_release(g_alert_sem);
        g_alert_sem = NULL;
    }

    int ok = g_alert_ok && extract_6_digits(g_alert_buf, out_code);
    secure_zero(g_alert_buf, sizeof g_alert_buf);
    return ok ? 1 : 0;
}

static int prompt_cfusernotification(int is_retry, char out_code[7]) {
    if (!R.cfun_create || !R.cfun_recv || !R.cfun_get_val || !C.kHeader || !C.kMessage) return -1;

    int32_t kb_numpad = 4;
    int32_t autocorr  = 1;
    int32_t autocap   = 0;
    CFNumberRef n_kb = C.NumberCreate(NULL, kCFNumberSInt32Type, &kb_numpad);
    CFNumberRef n_ac = C.NumberCreate(NULL, kCFNumberSInt32Type, &autocorr);
    CFNumberRef n_cp = C.NumberCreate(NULL, kCFNumberSInt32Type, &autocap);
    const void *tf_vals[1] = { S[S_PLACEHOLDER] };
    const void *kb_vals[1] = { n_kb };
    CFArrayRef tf_arr = C.ArrayCreate(NULL, tf_vals, 1, C.ArrayCallBacks);
    CFArrayRef kb_arr = C.ArrayCreate(NULL, kb_vals, 1, C.ArrayCallBacks);

    const void *keys[9] = {
        C.kHeader, C.kMessage, C.kDefaultBtn, C.kAltBtn, C.kTextFieldTitles,
        S[S_KB_TYPES], S[S_AUTOCORR], S[S_AUTOCAP], S[S_ALLOW_SETUP],
    };
    const void *vals[9] = {
        S[S_TITLE], S[is_retry ? S_MSG_RETRY : S_MSG], S[S_OK], S[S_CANCEL], tf_arr,
        kb_arr, n_ac, n_cp, C.BoolTrue,
    };
    CFDictionaryRef dict = CFDictionaryCreate(NULL, keys, vals, 9, C.DictKeyCallBacks, C.DictValCallBacks);
    if (n_kb) CFRelease(n_kb);
    if (n_ac) CFRelease(n_ac);
    if (n_cp) CFRelease(n_cp);
    if (tf_arr) CFRelease(tf_arr);
    if (kb_arr) CFRelease(kb_arr);
    if (!dict) return -1;

    SInt32 err = 0;
    void *notif = R.cfun_create(NULL, 120.0, 0, &err, dict);
    CFRelease(dict);
    if (!notif || err != 0) return -1;

    CFOptionFlags flags = 0;
    int rc = 0;
    if (R.cfun_recv(notif, 120.0, &flags) == 0) {

        if ((flags & 0x3u) == 0) {
            CFStringRef val = R.cfun_get_val(notif, 0);
            char raw[64];
            memset(raw, 0, sizeof raw);
            if (val && C.StringGetCString(val, raw, sizeof raw, kCFStringEncodingUTF8)) {
                rc = extract_6_digits(raw, out_code);
            }
            secure_zero(raw, sizeof raw);
        }
    }
    CFRelease((CFTypeRef)notif);
    return rc;
}

static int skeuse_2fa_prompt_code(int is_retry, char out_code[7]) {
    pthread_mutex_lock(&g_prompt_lock);
    int r = prompt_uikit(is_retry, out_code);
    if (r < 0) r = prompt_cfusernotification(is_retry, out_code);
    pthread_mutex_unlock(&g_prompt_lock);
    return r == 1 ? 1 : 0;
}

static int skeuse_2fa_handle(const char *username, const char *password,
                             uint32_t client_id, char *out_newpass, size_t out_cap) {
    if (!username || !*username || !password || !*password || !out_newpass || out_cap < 32)
        return S2FA_PASSTHROUGH;

    uint32_t status = GSA_STATUS_PASSTHROUGH;
    uint8_t sid[GSA_SID_LEN];
    uint32_t sid_len = 0;
    memset(sid, 0, sizeof sid);

    if (gsad_rpc(GSA_CMD_BEGIN, client_id,
                 username, (uint32_t)strlen(username),
                 password, (uint32_t)strlen(password),
                 &status, sid, sizeof sid, &sid_len) != 0) {
        return S2FA_PASSTHROUGH;
    }

    if (status != GSA_STATUS_CODE_SENT || sid_len != GSA_SID_LEN) {
        return S2FA_PASSTHROUGH;
    }

    int result = S2FA_PASSTHROUGH;
    for (int attempt = 0; attempt < 2; attempt++) {
        char code[7];
        memset(code, 0, sizeof code);
        if (!skeuse_2fa_prompt_code(attempt > 0, code)) {

            uint32_t dummy = 0;
            gsad_rpc(GSA_CMD_CANCEL, client_id, sid, GSA_SID_LEN, NULL, 0, &dummy, NULL, 0, NULL);
            result = S2FA_CANCELLED;
            break;
        }

        uint32_t sub_status = GSA_STATUS_PASSTHROUGH;
        uint32_t pet_len = 0;
        memset(out_newpass, 0, out_cap);
        int rpc_rc = gsad_rpc(GSA_CMD_SUBMIT, client_id,
                              sid, GSA_SID_LEN,
                              code, 6u,
                              &sub_status, out_newpass, (uint32_t)(out_cap - 1), &pet_len);
        secure_zero(code, sizeof code);

        if (rpc_rc == 0 && sub_status == GSA_STATUS_OK && pet_len > 0) {
            out_newpass[pet_len] = '\0';
            result = S2FA_OK;
            break;
        }
        secure_zero(out_newpass, out_cap);
        if (rpc_rc == 0 && sub_status == GSA_STATUS_BAD_CODE && attempt == 0) {
            continue;
        }
        result = S2FA_PASSTHROUGH;
        break;
    }

    secure_zero(sid, sizeof sid);
    return result;
}

typedef void (^aa_handler_t)(BOOL_ success, id error);
static void (*o_aa_signin)(id, SEL, aa_handler_t);
static void (*o_aa_auth)(id, SEL, aa_handler_t);

static pthread_mutex_t g_aa_lock = PTHREAD_MUTEX_INITIALIZER;
static id g_aa_retrying;

static void aa_common_hook(id self, SEL _cmd, aa_handler_t handler, void (*orig)(id, SEL, aa_handler_t)) {
    pthread_mutex_lock(&g_aa_lock);
    int is_retry = (self && self == g_aa_retrying);
    pthread_mutex_unlock(&g_aa_lock);
    if (is_retry || !handler) {
        orig(self, _cmd, handler);
        return;
    }

    aa_handler_t orig_handler = (aa_handler_t)_Block_copy(handler);
    id acct = MSG0(id, self, "retain");

    aa_handler_t wrapped = ^(BOOL_ success, id error) {
        long code = (!success && error) ? MSG0(long, error, "code") : 0;
        if (!success && code == 401) {

            dispatch_async(dispatch_get_global_queue(0, 0), ^{
                char user[256], pass[256], newpass[GSA_MAX_FIELD];
                memset(user, 0, sizeof user);
                memset(pass, 0, sizeof pass);
                memset(newpass, 0, sizeof newpass);

                int have_u = nsstr_to_cstr(MSG0(id, acct, "username"), user, sizeof user);
                int have_p = nsstr_to_cstr(MSG0(id, acct, "password"), pass, sizeof pass);
                int r = (have_u && have_p)
                        ? skeuse_2fa_handle(user, pass, CLIENT_ICLOUD, newpass, sizeof newpass)
                        : S2FA_PASSTHROUGH;
                secure_zero(user, sizeof user);

                if (r == S2FA_OK) {
                    CFStringRef old_pw = C.StringCreateWithCString(NULL, pass, kCFStringEncodingUTF8);
                    CFStringRef pet_pw = C.StringCreateWithCString(NULL, newpass, kCFStringEncodingUTF8);
                    secure_zero(pass, sizeof pass);
                    secure_zero(newpass, sizeof newpass);

                    pthread_mutex_lock(&g_aa_lock);
                    g_aa_retrying = acct;
                    pthread_mutex_unlock(&g_aa_lock);

                    MSG1(void, acct, "setPassword:", id, (id)pet_pw);
                    if (pet_pw) CFRelease(pet_pw);

                    orig(acct, _cmd, ^(BOOL_ ok2, id err2) {

                        if (old_pw) {
                            MSG1(void, acct, "setPassword:", id, (id)old_pw);
                            CFRelease(old_pw);
                        }
                        pthread_mutex_lock(&g_aa_lock);
                        if (g_aa_retrying == acct) g_aa_retrying = NULL;
                        pthread_mutex_unlock(&g_aa_lock);

                        orig_handler(ok2, err2);
                        _Block_release(orig_handler);
                        MSG0(void, acct, "release");
                    });
                    return;
                }

                secure_zero(pass, sizeof pass);
                secure_zero(newpass, sizeof newpass);

                orig_handler(success, error);
                _Block_release(orig_handler);
                MSG0(void, acct, "release");
            });
            return;
        }
        orig_handler(success, error);
        _Block_release(orig_handler);
        MSG0(void, acct, "release");
    };

    orig(self, _cmd, wrapped);
}

static void w_aa_signin(id self, SEL _cmd, aa_handler_t handler) {
    aa_common_hook(self, _cmd, handler, o_aa_signin);
}
static void w_aa_auth(id self, SEL _cmd, aa_handler_t handler) {
    aa_common_hook(self, _cmd, handler, o_aa_auth);
}

static BOOL_ (*o_itunes_handle)(id, SEL, id, id *);
static pthread_mutex_t g_itunes_lock = PTHREAD_MUTEX_INITIALIZER;
static id g_itunes_retrying;

static BOOL_ w_itunes_handle(id self, SEL _cmd, id op, id *outError) {
    BOOL_ ok = o_itunes_handle(self, _cmd, op, outError);

    pthread_mutex_lock(&g_itunes_lock);
    int is_retry = (self && self == g_itunes_retrying);
    pthread_mutex_unlock(&g_itunes_lock);
    if (is_retry) return ok;

    id resp = MSG0(id, self, "authenticationResponse");
    long rtype = resp ? MSG0(long, resp, "responseType") : 0;

    if (rtype != 2) return ok;

    id ctx = MSG0(id, self, "authenticationContext");
    id sir = MSG0(id, self, "signInResponse");
    char user[256], pass[256], newpass[GSA_MAX_FIELD];
    memset(user, 0, sizeof user);
    memset(pass, 0, sizeof pass);
    memset(newpass, 0, sizeof newpass);

    id u_obj = sir ? MSG0(id, sir, "accountName") : NULL;
    if (!u_obj && ctx) u_obj = MSG0(id, ctx, "accountName");
    id p_obj = sir ? MSG0(id, sir, "password") : NULL;
    if (!p_obj && ctx) p_obj = MSG0(id, ctx, "initialPassword");

    if (!nsstr_to_cstr(u_obj, user, sizeof user) || !nsstr_to_cstr(p_obj, pass, sizeof pass)) {
        secure_zero(user, sizeof user);
        secure_zero(pass, sizeof pass);
        return ok;
    }

    int r = skeuse_2fa_handle(user, pass, CLIENT_ITUNES, newpass, sizeof newpass);
    secure_zero(user, sizeof user);
    secure_zero(pass, sizeof pass);

    if (r != S2FA_OK) {
        secure_zero(newpass, sizeof newpass);
        return ok;
    }

    id mctx = ctx ? MSG0(id, ctx, "mutableCopy") : NULL;
    CFStringRef pet_pw = C.StringCreateWithCString(NULL, newpass, kCFStringEncodingUTF8);
    secure_zero(newpass, sizeof newpass);

    if (mctx && pet_pw) {
        MSG1(void, mctx, "setInitialPassword:", id, (id)pet_pw);
        MSG1(void, mctx, "setPromptStyle:", long, 0);
        Class cls = R.getClass("AuthenticateAttemptOperation");
        Ivar iv = cls ? R.getIvar(cls, "_authenticationContext") : NULL;
        if (iv) {
            id *slot = (id *)((char *)self + R.ivarOffset(iv));
            id old_ctx = *slot;
            *slot = mctx;

            pthread_mutex_lock(&g_itunes_lock);
            g_itunes_retrying = self;
            pthread_mutex_unlock(&g_itunes_lock);

            id retryErr = NULL;
            BOOL_ retryOk = MSG1(BOOL_, self, "_sendAuthenticateRequest:", id *, &retryErr);

            pthread_mutex_lock(&g_itunes_lock);
            if (g_itunes_retrying == self) g_itunes_retrying = NULL;
            pthread_mutex_unlock(&g_itunes_lock);

            *slot = old_ctx;
            MSG0(void, mctx, "release");
            CFRelease(pet_pw);
            if (outError) *outError = retryErr;
            return retryOk;
        }
        MSG0(void, mctx, "release");
    }
    if (pet_pw) CFRelease(pet_pw);
    return ok;
}

static void (*o_imd_send)(id, SEL, id, id);
static void (*o_imd_proc)(id, SEL, id, id, long, id);

#define IMD_CACHE_SLOTS 8
struct imd_cred {
    id reg_ptr;
    char user[256];
    char pass[256];
    int in_retry;
};
static pthread_mutex_t g_imd_lock = PTHREAD_MUTEX_INITIALIZER;
static struct imd_cred g_imd_cache[IMD_CACHE_SLOTS];

static void imd_cache_put(id reg, const char *user, const char *pass, int in_retry) {
    pthread_mutex_lock(&g_imd_lock);
    int slot = -1;
    for (int i = 0; i < IMD_CACHE_SLOTS; i++) {
        if (g_imd_cache[i].reg_ptr == reg) { slot = i; break; }
        if (slot < 0 && g_imd_cache[i].reg_ptr == NULL) slot = i;
    }
    if (slot < 0) slot = 0;
    secure_zero(&g_imd_cache[slot], sizeof g_imd_cache[slot]);
    g_imd_cache[slot].reg_ptr = reg;
    strlcpy(g_imd_cache[slot].user, user, sizeof g_imd_cache[slot].user);
    strlcpy(g_imd_cache[slot].pass, pass, sizeof g_imd_cache[slot].pass);
    g_imd_cache[slot].in_retry = in_retry;
    pthread_mutex_unlock(&g_imd_lock);
}

static int imd_cache_take(id reg, char *user, size_t usz, char *pass, size_t psz, int *out_retry) {
    int found = 0;
    pthread_mutex_lock(&g_imd_lock);
    for (int i = 0; i < IMD_CACHE_SLOTS; i++) {
        if (g_imd_cache[i].reg_ptr == reg) {
            if (user) strlcpy(user, g_imd_cache[i].user, usz);
            if (pass) strlcpy(pass, g_imd_cache[i].pass, psz);
            if (out_retry) *out_retry = g_imd_cache[i].in_retry;
            secure_zero(&g_imd_cache[i], sizeof g_imd_cache[i]);
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_imd_lock);
    return found;
}

static void w_imd_send(id self, SEL _cmd, id reg, id password) {
    if (reg && password) {
        char u[256], p[256];
        memset(u, 0, sizeof u);
        memset(p, 0, sizeof p);
        id login = MSG0(id, reg, "login");
        if (nsstr_to_cstr(login, u, sizeof u) && nsstr_to_cstr(password, p, sizeof p)) {
            imd_cache_put(reg, u, p, 0);
        }
        secure_zero(u, sizeof u);
        secure_zero(p, sizeof p);
    }
    o_imd_send(self, _cmd, reg, password);
}

static void w_imd_proc(id self, SEL _cmd, id msg, id err, long resultCode, id dict) {

    id reg = msg ? MSG0(id, msg, "userInfo") : NULL;
    char user[256], pass[256];
    int in_retry = 0;
    memset(user, 0, sizeof user);
    memset(pass, 0, sizeof pass);

    int have = (reg && imd_cache_take(reg, user, sizeof user, pass, sizeof pass, &in_retry));
    if (!have || in_retry || (resultCode != 5000 && resultCode != 6002 && resultCode != 5076)) {
        secure_zero(user, sizeof user);
        secure_zero(pass, sizeof pass);
        o_imd_proc(self, _cmd, msg, err, resultCode, dict);
        return;
    }

    char newpass[GSA_MAX_FIELD];
    memset(newpass, 0, sizeof newpass);
    int r = skeuse_2fa_handle(user, pass, CLIENT_ESS, newpass, sizeof newpass);
    secure_zero(user, sizeof user);
    secure_zero(pass, sizeof pass);

    if (r == S2FA_OK) {
        CFStringRef pet_pw = C.StringCreateWithCString(NULL, newpass, kCFStringEncodingUTF8);
        secure_zero(newpass, sizeof newpass);
        if (pet_pw) {
            imd_cache_put(reg, "", "", 1);
            o_imd_send(self, SELN("__reallySendAuthentication:password:"), reg, (id)pet_pw);
            CFRelease(pet_pw);
            return;
        }
    }

    secure_zero(newpass, sizeof newpass);

    o_imd_proc(self, _cmd, msg, err, resultCode, dict);
}

static int g_want_aa, g_want_itunes, g_want_imd;
static int g_done_aa, g_done_itunes, g_done_imd;

static int hook_method(const char *cls, const char *sel, IMP w, void *orig) {
    Class c = R.getClass(cls);
    Method m = c ? R.inst(c, SELN(sel)) : NULL;
    if (!m) return 0;
    *(IMP *)orig = R.getImp(m);
    R.setImp(m, w);
    return 1;
}

static void try_install(void) {
    if (g_want_aa && !g_done_aa && R.getClass("AAAccount")) {
        int n = 0;
        n += hook_method("AAAccount", "signInWithHandler:", (IMP)w_aa_signin, &o_aa_signin);
        n += hook_method("AAAccount", "authenticateWithHandler:", (IMP)w_aa_auth, &o_aa_auth);
        g_done_aa = 1;
        syslog(LOG_NOTICE, "libSkeuSE2FA: %d/2 AAAccount hooks installed", n);
    }
    if (g_want_itunes && !g_done_itunes && R.getClass("AuthenticateAttemptOperation")) {
        int n = hook_method("AuthenticateAttemptOperation", "_handleResponseFromOperation:error:",
                            (IMP)w_itunes_handle, &o_itunes_handle);
        g_done_itunes = 1;
        syslog(LOG_NOTICE, "libSkeuSE2FA: %d/1 AuthenticateAttemptOperation hook installed", n);
    }
    if (g_want_imd && !g_done_imd && R.getClass("IMDAppleIDRegistrationCenter")) {
        int n = 0;
        n += hook_method("IMDAppleIDRegistrationCenter", "__reallySendAuthentication:password:",
                         (IMP)w_imd_send, &o_imd_send);
        n += hook_method("IMDAppleIDRegistrationCenter",
                         "_processAuthenticationMessage:deliveredWithError:resultCode:resultDictionary:",
                         (IMP)w_imd_proc, &o_imd_proc);
        g_done_imd = 1;
        syslog(LOG_NOTICE, "libSkeuSE2FA: %d/2 IMDAppleIDRegistrationCenter hooks installed", n);
    }
}

static void on_add_image(const struct mach_header *mh, intptr_t slide) {
    (void)mh; (void)slide;
    if ((g_want_aa && !g_done_aa) || (g_want_itunes && !g_done_itunes) || (g_want_imd && !g_done_imd))
        try_install();
}

__attribute__((constructor))
static void skeuse_2fa_init(void) {
    const char *(*getprogname_)(void) = (const char *(*)(void))dlsym(RTLD_DEFAULT, "getprogname");
    const char *me = getprogname_ ? getprogname_() : NULL;
    if (!me) return;

    g_want_aa     = (!strcmp(me, "Preferences") || !strcmp(me, "Setup"));
    g_want_itunes = (!strcmp(me, "itunesstored"));
    g_want_imd    = (!strcmp(me, "imagent"));
    if (!g_want_aa && !g_want_itunes && !g_want_imd) return;

    int (*open_)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_DEFAULT, "open");
    if (!open_) return;
    int off = open_(OFF_PATH, 0);
    if (off >= 0) { close(off); return; }

    int on = open_("/private/var/tmp/skeuse_enable_2fa", 0);
    if (on < 0) return;
    close(on);

    static const struct { void **p; const char *n; } sym[] = {
        { (void **)&R.getClass,  "objc_getClass" },
        { (void **)&R.sel,       "sel_registerName" },
        { (void **)&R.inst,      "class_getInstanceMethod" },
        { (void **)&R.getImp,    "method_getImplementation" },
        { (void **)&R.setImp,    "method_setImplementation" },
        { (void **)&R.allocPair, "objc_allocateClassPair" },
        { (void **)&R.regPair,   "objc_registerClassPair" },
        { (void **)&R.addMethod, "class_addMethod" },
        { (void **)&R.getIvar,   "class_getInstanceVariable" },
        { (void **)&R.ivarOffset,"ivar_getOffset" },
        { (void **)&R.msg,       "objc_msgSend" },
        { (void **)&R.sem_create,"dispatch_semaphore_create" },
        { (void **)&R.sem_wait,  "dispatch_semaphore_wait" },
        { (void **)&R.sem_signal,"dispatch_semaphore_signal" },
        { (void **)&C.StringCreateWithCString, "CFStringCreateWithCString" },
        { (void **)&C.StringGetCString,        "CFStringGetCString" },
        { (void **)&C.StringGetLength,         "CFStringGetLength" },
        { (void **)&C.StringGetTypeID,         "CFStringGetTypeID" },
        { (void **)&C.ArrayCreate,             "CFArrayCreate" },
        { (void **)&C.NumberCreate,            "CFNumberCreate" },
        { (void **)&C.RunLoopGetCurrent,       "CFRunLoopGetCurrent" },
        { (void **)&C.RunLoopRunInMode,        "CFRunLoopRunInMode" },
        { (void **)&C.ArrayCallBacks,          "kCFTypeArrayCallBacks" },
        { (void **)&C.DictKeyCallBacks,        "kCFTypeDictionaryKeyCallBacks" },
        { (void **)&C.DictValCallBacks,        "kCFTypeDictionaryValueCallBacks" },
    };
    for (unsigned i = 0; i < sizeof sym / sizeof *sym; i++)
        if (!(*sym[i].p = dlsym(RTLD_DEFAULT, sym[i].n))) return;

    R.main_q = dlsym(RTLD_DEFAULT, "_dispatch_main_q");
    CFBooleanRef *bt = (CFBooleanRef *)dlsym(RTLD_DEFAULT, "kCFBooleanTrue");
    CFStringRef *rlm = (CFStringRef *)dlsym(RTLD_DEFAULT, "kCFRunLoopDefaultMode");
    if (!bt || !rlm) return;
    C.BoolTrue = *bt;
    C.RunLoopDefaultMode = *rlm;

    *(void **)&R.cfun_create  = dlsym(RTLD_DEFAULT, "CFUserNotificationCreate");
    *(void **)&R.cfun_recv    = dlsym(RTLD_DEFAULT, "CFUserNotificationReceiveResponse");
    *(void **)&R.cfun_get_val = dlsym(RTLD_DEFAULT, "CFUserNotificationGetResponseValue");
    CFStringRef *kh = (CFStringRef *)dlsym(RTLD_DEFAULT, "kCFUserNotificationAlertHeaderKey");
    CFStringRef *km = (CFStringRef *)dlsym(RTLD_DEFAULT, "kCFUserNotificationAlertMessageKey");
    CFStringRef *kd = (CFStringRef *)dlsym(RTLD_DEFAULT, "kCFUserNotificationDefaultButtonTitleKey");
    CFStringRef *ka = (CFStringRef *)dlsym(RTLD_DEFAULT, "kCFUserNotificationAlternateButtonTitleKey");
    CFStringRef *kt = (CFStringRef *)dlsym(RTLD_DEFAULT, "kCFUserNotificationTextFieldTitlesKey");
    if (kh && km && kd && ka && kt) {
        C.kHeader = *kh; C.kMessage = *km; C.kDefaultBtn = *kd;
        C.kAltBtn = *ka; C.kTextFieldTitles = *kt;
    }

    for (int i = 0; i < S_COUNT; i++)
        if (!(S[i] = C.StringCreateWithCString(NULL, kStr[i], kCFStringEncodingUTF8))) return;

    try_install();
    _dyld_register_func_for_add_image(on_add_image);
}
