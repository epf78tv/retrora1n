#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <dlfcn.h>
#include <unistd.h>
#include <syslog.h>
#include <pthread.h>
#include <mach-o/dyld.h>

#define OFF_PATH             "/private/var/tmp/skeuse_no_facetime"
#define RENEWED_DEVCA_DER    "/System/Library/Lockdown/skeuse/iPhoneDeviceCA_renewed.der"
#define RENEWED_DEVCA_PEM    "/System/Library/Lockdown/skeuse/iPhoneDeviceCA_renewed.pem"
#define RENEWED_IPHONECA_DER "/System/Library/Lockdown/skeuse/iPhoneCA_renewed.der"
#define RENEWED_IPHONECA_PEM "/System/Library/Lockdown/skeuse/iPhoneCA_renewed.pem"

#define EXPIRED_DEVCA_LEN    877L
#define EXPIRED_IPHONECA_LEN 1015L
#define MAX_CERT_FILE_BYTES  8192U
#define MAX_DER_BYTES        4096U

static const uint8_t kExpiredDeviceCASHA256[32] = {
    0x76, 0xf2, 0x7d, 0x00, 0xe1, 0x33, 0x3b, 0xc8,
    0x8d, 0xe0, 0xe2, 0x91, 0x6c, 0x38, 0xc9, 0xa7,
    0xf2, 0xb7, 0x57, 0x74, 0xc2, 0x5a, 0x79, 0x4c,
    0x09, 0x2a, 0x80, 0xe3, 0xc4, 0xc6, 0x6c, 0xce
};

static const uint8_t kExpiredPhoneCASHA256[32] = {
    0xe4, 0xe2, 0x93, 0x6d, 0x3c, 0x07, 0x6e, 0xc4,
    0xae, 0xa8, 0xac, 0x37, 0x27, 0x75, 0x24, 0x95,
    0x0c, 0xa0, 0x05, 0x89, 0x4b, 0x39, 0xbb, 0xa2,
    0xd3, 0x47, 0xfa, 0x33, 0x15, 0x5a, 0xe5, 0xfa
};

typedef void *(*sec_cert_create_bytes_fn)(void *allocator, const uint8_t *bytes, long length);
typedef unsigned char *(*cc_sha256_fn)(const void *data, uint32_t len, unsigned char *md);
typedef int (*vm_protect_fn)(unsigned target_task, uint32_t address, uint32_t size, int set_max, int new_prot);
typedef int (*open_fn)(const char *path, int oflag, ...);
typedef int (*access_fn)(const char *path, int mode);

static struct {
    sec_cert_create_bytes_fn sec_create_bytes;
    cc_sha256_fn             sha256;
    vm_protect_fn            vm_protect_;
    unsigned                *task_self;
    open_fn                  open_;
    access_fn                access_;
} F;

static uint8_t  g_devca_der[MAX_DER_BYTES];
static long     g_devca_len = 0;
static uint8_t  g_iphoneca_der[MAX_DER_BYTES];
static long     g_iphoneca_len = 0;
static int      g_logged_missing_devca = 0;
static int      g_logged_missing_iphoneca = 0;
static pthread_once_t g_certs_once = PTHREAD_ONCE_INIT;

static int b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
    if (c >= 'a' && c <= 'z') return (int)(c - 'a' + 26);
    if (c >= '0' && c <= '9') return (int)(c - '0' + 52);
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static long pem_to_der(const uint8_t *pem, size_t pem_len, uint8_t *out, size_t out_cap) {
    static const char kBegin[] = "-----BEGIN CERTIFICATE-----";
    static const char kEnd[]   = "-----END CERTIFICATE-----";
    const size_t begin_len = sizeof(kBegin) - 1;
    const size_t end_len   = sizeof(kEnd) - 1;

    size_t i = 0;
    while (i + begin_len <= pem_len) {
        if (memcmp(pem + i, kBegin, begin_len) == 0) {
            i += begin_len;
            break;
        }
        i++;
    }
    if (i >= pem_len) return 0;

    uint32_t acc = 0;
    int bits = 0;
    size_t out_len = 0;

    while (i < pem_len) {
        if (i + end_len <= pem_len && memcmp(pem + i, kEnd, end_len) == 0)
            break;
        unsigned char c = pem[i++];
        if (c == '=') break;
        int v = b64_val(c);
        if (v < 0) continue;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (out_len >= out_cap) return 0;
            out[out_len++] = (uint8_t)((acc >> bits) & 0xffu);
        }
    }
    return (long)out_len;
}

static int is_valid_der_seq(const uint8_t *buf, long len) {
    if (len < 16 || buf[0] != 0x30 || buf[1] != 0x82) return 0;
    long seq_len = (((long)buf[2] << 8) | (long)buf[3]) + 4;
    return (seq_len == len);
}

static long load_cert_file(const char *der_path, const char *pem_path,
                           uint8_t *out_der, const uint8_t expired_sha[32],
                           const char *label) {
    if (!F.open_ || !F.sha256) return 0;

    const char *paths[2] = { der_path, pem_path };
    for (int p = 0; p < 2; p++) {
        int fd = F.open_(paths[p], 0 );
        if (fd < 0) continue;

        uint8_t raw[MAX_CERT_FILE_BYTES];
        size_t total = 0;
        while (total < sizeof(raw)) {
            ssize_t r = read(fd, raw + total, sizeof(raw) - total);
            if (r <= 0) break;
            total += (size_t)r;
        }
        close(fd);
        if (total < 16) continue;

        long der_len = 0;
        if (p == 0) {
            if (total <= MAX_DER_BYTES) {
                memcpy(out_der, raw, total);
                der_len = (long)total;
            }
        } else {
            der_len = pem_to_der(raw, total, out_der, MAX_DER_BYTES);
        }

        if (!is_valid_der_seq(out_der, der_len)) {
            syslog(LOG_WARNING, "skeuse_facetime: ignoring malformed %s cert at %s", label, paths[p]);
            continue;
        }

        uint8_t digest[32];
        F.sha256(out_der, (uint32_t)der_len, digest);
        if (memcmp(digest, expired_sha, 32) == 0) {
            syslog(LOG_WARNING, "skeuse_facetime: %s at %s is still the expired 2007 cert; ignoring", label, paths[p]);
            continue;
        }

        syslog(LOG_NOTICE, "skeuse_facetime: loaded renewed %s (%ld B) from %s", label, der_len, paths[p]);
        return der_len;
    }
    return 0;
}

static void load_renewed_certs_once(void) {
    g_devca_len    = load_cert_file(RENEWED_DEVCA_DER,    RENEWED_DEVCA_PEM,
                                    g_devca_der,    kExpiredDeviceCASHA256, "Apple iPhone Device CA");
    g_iphoneca_len = load_cert_file(RENEWED_IPHONECA_DER, RENEWED_IPHONECA_PEM,
                                    g_iphoneca_der, kExpiredPhoneCASHA256,  "Apple iPhone CA");
}

static void *hook_SecCertificateCreateWithBytes(void *allocator, const uint8_t *bytes, long length) {
    if (!F.sec_create_bytes) return NULL;

    if (!bytes || (length != EXPIRED_DEVCA_LEN && length != EXPIRED_IPHONECA_LEN) || !F.sha256) {
        return F.sec_create_bytes(allocator, bytes, length);
    }

    uint8_t digest[32];
    F.sha256(bytes, (uint32_t)length, digest);

    if (length == EXPIRED_DEVCA_LEN && memcmp(digest, kExpiredDeviceCASHA256, 32) == 0) {
        pthread_once(&g_certs_once, load_renewed_certs_once);
        if (g_devca_len > 0) {
            return F.sec_create_bytes(allocator, g_devca_der, g_devca_len);
        }
        if (!g_logged_missing_devca) {
            g_logged_missing_devca = 1;
            syslog(LOG_NOTICE, "skeuse_facetime: expired 2014 Apple iPhone Device CA seen, but no renewed cert staged at %s",
                   RENEWED_DEVCA_DER);
        }
    } else if (length == EXPIRED_IPHONECA_LEN && memcmp(digest, kExpiredPhoneCASHA256, 32) == 0) {
        pthread_once(&g_certs_once, load_renewed_certs_once);
        if (g_iphoneca_len > 0) {
            return F.sec_create_bytes(allocator, g_iphoneca_der, g_iphoneca_len);
        }
        if (!g_logged_missing_iphoneca) {
            g_logged_missing_iphoneca = 1;
            syslog(LOG_NOTICE, "skeuse_facetime: expired 2022 Apple iPhone CA seen, but no renewed cert staged at %s",
                   RENEWED_IPHONECA_DER);
        }
    }

    return F.sec_create_bytes(allocator, bytes, length);
}

static volatile uint32_t *find_import_slot(const struct mach_header *mh, intptr_t slide, const char *sym) {
    const uint8_t *p = (const uint8_t *)mh;
    if (((const uint32_t *)p)[0] != 0xfeedfaceu) return NULL;
    uint32_t ncmds = ((const uint32_t *)p)[4];
    const uint8_t *c = p + 28;
    const uint32_t *symtab = NULL, *dysym = NULL;
    uint32_t le_vm = 0, le_fo = 0;
    int have_le = 0;

    for (uint32_t i = 0; i < ncmds; i++, c += ((const uint32_t *)c)[1]) {
        const uint32_t *w = (const uint32_t *)c;
        if (w[0] == 2U ) {
            symtab = w;
        } else if (w[0] == 0xbU ) {
            dysym = w;
        } else if (w[0] == 1U  && memcmp(c + 8, "__LINKEDIT", 11) == 0) {
            le_vm = w[6];
            le_fo = w[8];
            have_le = 1;
        }
    }
    if (!symtab || !dysym || !have_le) return NULL;

    uintptr_t le = (uintptr_t)le_vm + (uintptr_t)slide - (uintptr_t)le_fo;
    const uint32_t *ind = (const uint32_t *)(le + dysym[14]);
    uint32_t nind = dysym[15];
    uint32_t nsyms = symtab[3];
    const uint8_t *nl = (const uint8_t *)(le + symtab[2]);
    const char *str = (const char *)(le + symtab[4]);

    c = p + 28;
    for (uint32_t i = 0; i < ncmds; i++, c += ((const uint32_t *)c)[1]) {
        const uint32_t *w = (const uint32_t *)c;
        if (w[0] != 1U) continue;
        const uint32_t *sec = w + 14;
        for (uint32_t k = 0; k < w[12]; k++, sec += 17) {
            uint32_t type = sec[14] & 0xffu;
            if (type != 6U && type != 7U) continue;
            for (uint32_t j = 0; j < sec[9] / 4U; j++) {
                uint32_t si = sec[15] + j;
                if (si >= nind) break;
                uint32_t idx = ind[si];
                if ((idx & 0xc0000000u) || idx >= nsyms) continue;
                const char *nm = str + *(const uint32_t *)(nl + 12U * idx);
                if (strcmp(nm, sym) == 0) {
                    return (volatile uint32_t *)((uintptr_t)sec[8] + (uintptr_t)slide + 4U * j);
                }
            }
        }
    }
    return NULL;
}

static int ends_with(const char *s, const char *suffix) {
    size_t slen = strlen(s), suflen = strlen(suffix);
    return (slen >= suflen && memcmp(s + slen - suflen, suffix, suflen) == 0);
}

static const char *image_name_for_header(const struct mach_header *mh) {
    uint32_t n = _dyld_image_count();
    for (uint32_t i = 0; i < n; i++) {
        if (_dyld_get_image_header(i) == mh) {
            return _dyld_get_image_name(i);
        }
    }
    return NULL;
}

static void on_add_image(const struct mach_header *mh, intptr_t slide) {
    const char *path = image_name_for_header(mh);
    if (!path) return;

    int is_ske = ends_with(path, "/SimpleKeyExchange.framework/SimpleKeyExchange");
    int is_avc = ends_with(path, "/AVConference.framework/AVConference");
    if (!is_ske && !is_avc) return;

    volatile uint32_t *slot = find_import_slot(mh, slide, "_SecCertificateCreateWithBytes");
    if (!slot) return;

    if (F.vm_protect_ && F.task_self) {
        uintptr_t page = ((uintptr_t)slot) & ~(uintptr_t)0x3fffu;
        if (F.vm_protect_(*F.task_self, (uint32_t)page, 0x4000u, 0, 3 ) != 0) {
            return;
        }
    }

    *slot = (uint32_t)(uintptr_t)&hook_SecCertificateCreateWithBytes;
    syslog(LOG_NOTICE, "skeuse_facetime: rebound _SecCertificateCreateWithBytes in %s (slot=%p)",
           is_ske ? "SimpleKeyExchange" : "AVConference", (const void *)slot);
}

static int is_target_process(void) {
    const char *exe = _dyld_get_image_name(0);
    if (!exe) return 0;
    const char *slash = strchr(exe, '/');
    const char *base = exe;
    while (slash) {
        base = slash + 1;
        slash = strchr(base, '/');
    }
    return (strcmp(base, "mediaserverd") == 0 ||
            strcmp(base, "FaceTime") == 0 ||
            strcmp(base, "imagent") == 0);
}

__attribute__((constructor))
static void skeuse_facetime_init(void) {
    if (!is_target_process()) return;

    extern int skeuse_enh_disabled(const char *key, const char *tmp_off);
    F.access_ = (access_fn)dlsym(RTLD_DEFAULT, "access");
    if (skeuse_enh_disabled("facetime", OFF_PATH)) return;

    F.open_       = (open_fn)dlsym(RTLD_DEFAULT, "open");
    F.sha256      = (cc_sha256_fn)dlsym(RTLD_DEFAULT, "CC_SHA256");
    F.vm_protect_ = (vm_protect_fn)dlsym(RTLD_DEFAULT, "vm_protect");
    F.task_self   = (unsigned *)dlsym(RTLD_DEFAULT, "mach_task_self_");

    void *hSec = dlopen("/System/Library/Frameworks/Security.framework/Security", RTLD_LAZY);
    if (hSec) {
        F.sec_create_bytes = (sec_cert_create_bytes_fn)dlsym(hSec, "SecCertificateCreateWithBytes");
    }
    if (!F.sec_create_bytes || !F.sha256) return;

    _dyld_register_func_for_add_image(on_add_image);
}
