#include <dispatch/dispatch.h>
#include <sys/sysctl.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>
#include <dlfcn.h>

extern const char *getprogname(void);

#define ENH_DOMAIN "com.skeuse.enhancements"
#define kCFStringEncodingUTF8 0x08000100U

int skeuse_enh_disabled(const char *key, const char *tmp_off) {
    if (tmp_off && access(tmp_off, F_OK) == 0)
        return 1;
    if (!key)
        return 0;

    const char *prog = getprogname();
    if (prog && (!strcmp(prog, "sshd") || !strcmp(prog, "launchd") || !strcmp(prog, "launchctl") || !strcmp(prog, "launchproxy")))
        return 1;

    typedef void *(*cfstr_fn)(void *, const char *, uint32_t);
    typedef unsigned char (*cfpref_bool_fn)(void *, void *, unsigned char *);
    typedef void (*cfrel_fn)(void *);

    cfstr_fn mkstr = (cfstr_fn)dlsym(RTLD_DEFAULT, "CFStringCreateWithCString");
    cfpref_bool_fn getbool = (cfpref_bool_fn)dlsym(RTLD_DEFAULT, "CFPreferencesGetAppBooleanValue");
    cfrel_fn rel = (cfrel_fn)dlsym(RTLD_DEFAULT, "CFRelease");
    if (!mkstr || !getbool || !rel)
        return 0;

    void *k = mkstr(NULL, key, kCFStringEncodingUTF8);
    void *dom = mkstr(NULL, ENH_DOMAIN, kCFStringEncodingUTF8);
    int disabled = 0;
    if (k && dom) {
        unsigned char valid = 0;
        unsigned char val = getbool(k, dom, &valid);
        if (valid && !val)
            disabled = 1;
    }
    if (k) rel(k);
    if (dom) rel(dom);
    return disabled;
}

static void *g_ps_list_cls = NULL;

static void *skeuse_prefs_specifiers(void *self, void *sel) {
    (void)sel;
    typedef void *(*ivar_fn)(void *, const char *);
    typedef void *(*get_ivar_fn)(void *, void *);
    typedef void  (*set_ivar_fn)(void *, void *, void *);
    typedef void *(*sel_fn)(const char *);
    typedef void *(*cfstr_fn)(void *, const char *, uint32_t);
    typedef void  (*cfrel_fn)(void *);
    typedef void *(*msg_load_fn)(void *, void *, void *, void *);

    ivar_fn get_iv = (ivar_fn)dlsym(RTLD_DEFAULT, "class_getInstanceVariable");
    get_ivar_fn read_iv = (get_ivar_fn)dlsym(RTLD_DEFAULT, "object_getIvar");
    set_ivar_fn write_iv = (set_ivar_fn)dlsym(RTLD_DEFAULT, "object_setIvar");
    sel_fn reg_sel = (sel_fn)dlsym(RTLD_DEFAULT, "sel_registerName");
    cfstr_fn mkstr = (cfstr_fn)dlsym(RTLD_DEFAULT, "CFStringCreateWithCString");
    cfrel_fn rel = (cfrel_fn)dlsym(RTLD_DEFAULT, "CFRelease");
    msg_load_fn msg = (msg_load_fn)dlsym(RTLD_DEFAULT, "objc_msgSend");
    if (!get_iv || !read_iv || !write_iv || !reg_sel || !mkstr || !rel || !msg || !g_ps_list_cls)
        return NULL;

    void *iv = get_iv(g_ps_list_cls, "_specifiers");
    if (!iv)
        return NULL;
    void *specs = read_iv(self, iv);
    if (!specs) {
        void *plist_name = mkstr(NULL, "Skeuse", kCFStringEncodingUTF8);
        if (plist_name) {
            specs = msg(self, reg_sel("loadSpecifiersFromPlistName:target:"), plist_name, self);
            rel(plist_name);
            if (specs) {
                typedef void *(*msg_ret_fn)(void *, void *);
                ((msg_ret_fn)(void *)msg)(specs, reg_sel("retain"));
                write_iv(self, iv, specs);
            }
        }
    }
    return specs;
}

static void (*ringer_changed)(void *, void *, int);
static void *(*mute_class)(const char *);
static void *(*mute_sel)(const char *);
static void *mute_send, *mute_key;
static long boot_time;
static int switch_muted = -1; // No switch event yet.
static bool switch_saved;

static void *mute_defaults(void) {
    return ((void *(*)(void *, void *))mute_send)(
        mute_class("NSUserDefaults"), mute_sel("standardUserDefaults"));
}

static void save_switch(void) {
    void *defaults = mute_defaults();
    if (!defaults)
        return;
    ((void (*)(void *, void *, long, void *))mute_send)(
        defaults, mute_sel("setInteger:forKey:"), switch_muted ? boot_time : 0, mute_key);
    switch_saved = ((signed char (*)(void *, void *))mute_send)(defaults, mute_sel("synchronize"));
}

static void remember_switch(void *self, void *cmd, int state) {
    switch_muted = state == 0; // SpringBoard reports 0 for silent mode.
    switch_saved = false;
    ringer_changed(self, cmd, state);
    save_switch();
}

static void restore_mute(void *context) {
    // A switch event during SpringBoard startup takes precedence over the saved state.
    if (switch_muted >= 0) {
        if (!switch_saved)
            save_switch();
        return;
    }
    void *defaults = mute_defaults();
    if (!defaults || ((long (*)(void *, void *, void *))mute_send)(
            defaults, mute_sel("integerForKey:"), mute_key) != boot_time)
        return;
    void *media = mute_class("SBMediaController");
    void *responds = mute_sel("respondsToSelector:"), *shared = mute_sel("sharedInstance");
    void *setter = mute_sel("setRingerMuted:");
    signed char (*can_send)(void *, void *, void *) = mute_send;
    if (!media || !can_send(media, responds, shared))
        return;
    void *controller = ((void *(*)(void *, void *))mute_send)(media, shared);
    if (controller && can_send(controller, responds, setter))
        ((void (*)(void *, void *, signed char))mute_send)(controller, setter, 1);
}

static void init_mute(void) {
    int (*query)(int *, unsigned, void *, size_t *, void *, size_t) = dlsym(RTLD_DEFAULT, "sysctl");
    int mib[] = {CTL_KERN, KERN_BOOTTIME};
    struct timeval boot;
    size_t size = sizeof boot;
    if (!query || query(mib, 2, &boot, &size, NULL, 0) || size != sizeof boot || boot.tv_sec <= 0)
        return;

    mute_class = dlsym(RTLD_DEFAULT, "objc_getClass");
    mute_sel = dlsym(RTLD_DEFAULT, "sel_registerName");
    mute_send = dlsym(RTLD_DEFAULT, "objc_msgSend");
    void *(*method)(void *, void *) = dlsym(RTLD_DEFAULT, "class_getInstanceMethod");
    const char *(*encoding)(void *) = dlsym(RTLD_DEFAULT, "method_getTypeEncoding");
    void *(*implementation)(void *) = dlsym(RTLD_DEFAULT, "method_getImplementation");
    void *(*replace)(void *, void *) = dlsym(RTLD_DEFAULT, "method_setImplementation");
    void *(*string)(void *, const char *, unsigned) = dlsym(RTLD_DEFAULT, "CFStringCreateWithCString");
    if (!mute_class || !mute_sel || !mute_send || !method || !encoding || !implementation ||
        !replace || !string)
        return;

    void *board = mute_class("SpringBoard");
    void *m = board ? method(board, mute_sel("ringerChanged:")) : NULL;
    const char *types = m ? encoding(m) : NULL;
    if (!types || strcmp(types, "v12@0:4i8") || !(ringer_changed = implementation(m)))
        return;
    mute_key = string(NULL, "SkeuseMutedSinceBoot", kCFStringEncodingUTF8);
    if (!mute_key)
        return;

    boot_time = boot.tv_sec;
    void *original = replace(m, remember_switch);
    if (!original)
        return;
    ringer_changed = original;
    dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 1500 * NSEC_PER_MSEC),
                     dispatch_get_main_queue(), NULL, restore_mute);
}

__attribute__((constructor))
static void skeuse_enhancements_prefs_init(void) {
    const char *prog = getprogname();
    if (prog && !strcmp(prog, "SpringBoard")) {
        init_mute();
        return;
    }
    if (!prog || strcmp(prog, "Preferences") != 0)
        return;

    typedef void *(*get_cls_fn)(const char *);
    typedef void *(*alloc_pair_fn)(void *, const char *, size_t);
    typedef int   (*add_m_fn)(void *, void *, void *, const char *);
    typedef void  (*reg_pair_fn)(void *);
    typedef void *(*sel_fn)(const char *);

    get_cls_fn get_cls = (get_cls_fn)dlsym(RTLD_DEFAULT, "objc_getClass");
    alloc_pair_fn alloc_pair = (alloc_pair_fn)dlsym(RTLD_DEFAULT, "objc_allocateClassPair");
    add_m_fn add_m = (add_m_fn)dlsym(RTLD_DEFAULT, "class_addMethod");
    reg_pair_fn reg_pair = (reg_pair_fn)dlsym(RTLD_DEFAULT, "objc_registerClassPair");
    sel_fn reg_sel = (sel_fn)dlsym(RTLD_DEFAULT, "sel_registerName");
    if (!get_cls || !alloc_pair || !add_m || !reg_pair || !reg_sel)
        return;

    if (get_cls("SkeuSEPrefsController"))
        return;
    g_ps_list_cls = get_cls("PSListController");
    if (!g_ps_list_cls)
        return;
    void *cls = alloc_pair(g_ps_list_cls, "SkeuSEPrefsController", 0);
    if (!cls)
        return;
    add_m(cls, reg_sel("specifiers"), (void *)skeuse_prefs_specifiers, "@@:");
    reg_pair(cls);
}
