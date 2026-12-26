/*
 * Skeuse - iOS 7.1.2 on iPhone SE (1st gen, A9).
 * Copyright (C) 2026  KiwiOnGit
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
/*
 * iOS 7 MSHookFunction replacement for iOS 10 arm64 kernel W^X enforcement.
 *
 * On the iOS 10 kernel:
 *  1. Anonymous mmap(RWX) pages cannot be executed (no CS_DYNAMIC_CODESIGNING).
 *     Trampolines therefore live in a reserved signed __TEXT section of this dylib.
 *  2. vm_protect(..., VM_PROT_READ|VM_PROT_WRITE|VM_PROT_EXECUTE|VM_PROT_COPY) (0x17)
 *     fails with KERN_PROTECTION_FAILURE (2) on dyld shared cache pages due to W^X.
 *     We instead transition RW|COPY (0x13) -> write -> RX (0x5) + icache invalidate.
 *  3. Supports ARM, 4-byte-aligned Thumb/Thumb-2, and 2-byte-aligned Thumb/Thumb-2
 *     functions, with relocation of common PC-relative prologue instructions
 *     (cbz/cbnz, ldr [pc], b/b.cond/b.w/bl/blx, add rd, pc) and IT-block boundaries.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdlib.h>

__attribute__((weak)) int skeuse_enh_disabled(const char *k) { (void)k; return 0; }

/* me.lululab.wk's 32-bit WebKit bmalloc assumes 4 KB pages; on the iOS 10 arm64
 * kernel (16 KB pages), bmalloc's scavenger unmaps live 4 KB sub-pages out from
 * under WTF::HashTable allocations. Force WebKit onto the 16 KB-safe system heap. */
__attribute__((constructor))
static void skeuse_wk_sysheap_init(void) {
    const char *p = getprogname();
    if (p && (!strcmp(p, "MobileSafari") || !strcmp(p, "Web") || !strcmp(p, "WebSheet") || !strcmp(p, "WebViewService"))) {
        setenv("Malloc", "1", 0);
        setenv("SYSTEM_HEAP_USE_DEFAULT_ZONE", "1", 0);
    }
}

__asm__(
    ".section __TEXT,__skeuse_tr7,regular,pure_instructions\n"
    ".p2align 12\n"
    ".globl _skeuse_tramp_pool7\n"
    "_skeuse_tramp_pool7:\n"
    ".space 98304\n"
    ".text\n"
);
extern unsigned char skeuse_tramp_pool7[98304];
static unsigned g_tramp_used7;
static pthread_mutex_t g_hook_lock = PTHREAD_MUTEX_INITIALIZER;

static uint8_t *tramp_base(void) {
    uintptr_t p = (uintptr_t)skeuse_tramp_pool7;
    return (uint8_t *)((p + 0x3fffu) & ~0x3fffu);
}
#define TRAMP_CAP 65536u

typedef void (*icache_fn)(void *, unsigned long);
typedef unsigned (*mig_reply_port_fn)(void);

static void hook_log(const char *msg) {
    char buf[300];
    const char *p = getprogname();
    int n = snprintf(buf, sizeof buf, "%s ms-hook7 %s\n", p ? p : "?", msg);
    if (n <= 0) return;
    int fd = open("/private/var/tmp/skeuse_np.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) { write(fd, buf, (unsigned)n); close(fd); }
}

/* Raw mach_msg_trap (-31) via svc #0x80 so we never execute inside
 * libsystem_kernel.dylib while patching a page that belongs to it. */
static int raw_mach_msg(void *msg, unsigned opt, unsigned send_sz, unsigned rcv_sz,
                        unsigned rcv_name, unsigned timeout, unsigned notify) {
    register unsigned r0 __asm__("r0") = (unsigned)(uintptr_t)msg;
    register unsigned r1 __asm__("r1") = opt;
    register unsigned r2 __asm__("r2") = send_sz;
    register unsigned r3 __asm__("r3") = rcv_sz;
    register unsigned r4 __asm__("r4") = rcv_name;
    register unsigned r5 __asm__("r5") = timeout;
    register unsigned r6 __asm__("r6") = notify;
    register int r12 __asm__("r12") = -31; /* mach_msg_trap */
    __asm__ volatile("svc #0x80"
                     : "+r"(r0)
                     : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r6), "r"(r12)
                     : "memory");
    return (int)r0;
}

static int raw_vm_protect(unsigned task, unsigned reply_port,
                          uint32_t addr, uint32_t sz, int prot) {
    struct {
        uint32_t bits, size, remote, local, voucher, id;
        uint8_t ndr[8];
        uint32_t address, len, set_max, new_prot;
        uint32_t trailer[4];
    } m;
    /* Manual zero + fill so we never call memset/memcpy while target page is NX */
    volatile uint32_t *p = (volatile uint32_t *)&m;
    for (unsigned i = 0; i < sizeof(m) / 4; i++) p[i] = 0;
    m.bits = (21u << 8) | 19u; /* MACH_MSGH_BITS(COPY_SEND, MAKE_SEND_ONCE) */
    m.size = 48;               /* sizeof(__Request__vm_protect_t) */
    m.remote = task;
    m.local = reply_port;
    m.id = 3803;               /* vm_protect */
    m.ndr[4] = 1;              /* NDR_record little-endian int */
    m.address = addr;
    m.len = sz;
    m.set_max = 0;
    m.new_prot = (uint32_t)prot;
    int kr = raw_mach_msg(&m, 3u /* SEND|RCV */, 48, sizeof(m), reply_port, 0, 0);
    if (kr != 0) return kr;
    /* Reply RetCode is at offset 32 (m.address field in the union) */
    return (int)m.address;
}

static int patch_bytes(void *dst, const void *src, unsigned len) {
    unsigned *tsk = (unsigned *)dlsym(RTLD_DEFAULT, "mach_task_self_");
    mig_reply_port_fn get_rp = (mig_reply_port_fn)dlsym(RTLD_DEFAULT, "mig_get_reply_port");
    icache_fn ic = (icache_fn)dlsym(RTLD_DEFAULT, "sys_icache_invalidate");
    if (!tsk || !get_rp) return -1;
    unsigned task = *tsk;
    unsigned rp = get_rp();
    uint32_t start = (uint32_t)((uintptr_t)dst & ~0xfffUL);
    uint32_t end = (uint32_t)(((uintptr_t)dst + len + 0xfffUL) & ~0xfffUL);
    uint32_t sz = end - start;
    int r = raw_vm_protect(task, rp, start, sz, 0x3 | 0x10); /* RW|COPY */
    if (r) return r;
    volatile uint8_t *d = (volatile uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (unsigned i = 0; i < len; i++) d[i] = s[i];
    int r2 = raw_vm_protect(task, rp, start, sz, 0x5); /* RX */
    if (ic) ic(dst, len);
    return r2;
}

static void emit16(uint8_t *buf, unsigned *pos, uint16_t hw) {
    buf[*pos] = (uint8_t)(hw & 0xFF);
    buf[*pos + 1] = (uint8_t)(hw >> 8);
    *pos += 2;
}

static void emit32(uint8_t *buf, unsigned *pos, uint32_t w) {
    buf[*pos] = (uint8_t)(w & 0xFF);
    buf[*pos + 1] = (uint8_t)((w >> 8) & 0xFF);
    buf[*pos + 2] = (uint8_t)((w >> 16) & 0xFF);
    buf[*pos + 3] = (uint8_t)((w >> 24) & 0xFF);
    *pos += 4;
}

static void emit_t2_movw(uint8_t *buf, unsigned *pos, unsigned rd, uint16_t imm) {
    uint16_t i = (imm >> 11) & 1;
    uint16_t imm4 = (imm >> 12) & 0xF;
    uint16_t imm3 = (imm >> 8) & 7;
    uint16_t imm8 = imm & 0xFF;
    emit16(buf, pos, (uint16_t)(0xF240 | (i << 10) | imm4));
    emit16(buf, pos, (uint16_t)((imm3 << 12) | (rd << 8) | imm8));
}

static void emit_t2_movt(uint8_t *buf, unsigned *pos, unsigned rd, uint16_t imm) {
    uint16_t i = (imm >> 11) & 1;
    uint16_t imm4 = (imm >> 12) & 0xF;
    uint16_t imm3 = (imm >> 8) & 7;
    uint16_t imm8 = imm & 0xFF;
    emit16(buf, pos, (uint16_t)(0xF2C0 | (i << 10) | imm4));
    emit16(buf, pos, (uint16_t)((imm3 << 12) | (rd << 8) | imm8));
}

static void emit_t2_abs_jump(uint8_t *buf, unsigned *pos, uint32_t dst) {
    if (*pos & 2) emit16(buf, pos, 0xBF00); /* nop to 4-byte align */
    emit16(buf, pos, 0xF8DF);
    emit16(buf, pos, 0xF000);
    emit32(buf, pos, dst);
}

static int it_count(uint16_t h) {
    unsigned m = h & 0xF;
    if (m & 1) return 4;
    if (m & 2) return 3;
    if (m & 4) return 2;
    return 1;
}

static void hook_arm(uint32_t a, void *repl, void **old) {
    uint8_t tr_buf[64];
    unsigned tp = 0;
    const uint32_t *src = (const uint32_t *)(unsigned long)a;

    for (int i = 0; i < 2; i++) {
        uint32_t w = src[i];
        uint32_t pc = a + (uint32_t)(i * 4) + 8;
        if ((w & 0x0E000000u) == 0x0A000000u && (w >> 28) == 0xE) {
            /* Unconditional ARM B / BL */
            int32_t simm = (int32_t)(w << 8) >> 6;
            uint32_t dst = pc + (uint32_t)simm;
            if (w & 0x01000000u) { /* BL */
                /* add lr, pc, #4; ldr pc, [pc, #-4]; .word dst */
                emit32(tr_buf, &tp, 0xE28FE004u);
                emit32(tr_buf, &tp, 0xE51FF004u);
                emit32(tr_buf, &tp, dst);
            } else { /* B */
                emit32(tr_buf, &tp, 0xE51FF004u);
                emit32(tr_buf, &tp, dst);
            }
        } else if ((w & 0x0F7F0000u) == 0x051F0000u || (w & 0x0F7F0000u) == 0x059F0000u) {
            /* ldr rt, [pc, #+/-imm12] */
            unsigned cond = w >> 28;
            unsigned rt = (w >> 12) & 0xF;
            uint32_t imm12 = w & 0xFFF;
            uint32_t lit = (w & 0x00800000u) ? (pc + imm12) : (pc - imm12);
            uint32_t val = *(const uint32_t *)(unsigned long)lit;
            if (rt == 15) {
                emit32(tr_buf, &tp, (cond << 28) | 0x051FF004u);
                emit32(tr_buf, &tp, val);
            } else {
                /* movw rt, lo; movt rt, hi */
                uint32_t lo = val & 0xFFFF, hi = val >> 16;
                emit32(tr_buf, &tp, (cond << 28) | 0x03000000u | ((lo & 0xF000) << 4) | (rt << 12) | (lo & 0xFFF));
                emit32(tr_buf, &tp, (cond << 28) | 0x03400000u | ((hi & 0xF000) << 4) | (rt << 12) | (hi & 0xFFF));
            }
        } else {
            emit32(tr_buf, &tp, w);
        }
    }
    emit32(tr_buf, &tp, 0xE51FF004u); /* ldr pc, [pc, #-4] */
    emit32(tr_buf, &tp, a + 8);

    if (g_tramp_used7 + tp > TRAMP_CAP) {
        hook_log("trampoline pool full");
        return;
    }
    uint8_t *tr = tramp_base() + g_tramp_used7;
    int r = patch_bytes(tr, tr_buf, tp);
    if (r) {
        char m[80]; snprintf(m, sizeof m, "pool patch failed %d", r); hook_log(m);
        return;
    }
    g_tramp_used7 = (g_tramp_used7 + tp + 3u) & ~3u;

    uint32_t pcode[2] = { 0xE51FF004u, (uint32_t)(unsigned long)repl };
    r = patch_bytes((void *)(unsigned long)a, pcode, 8);
    if (r) {
        char m[80]; snprintf(m, sizeof m, "arm patch %p failed %d", (void *)(unsigned long)a, r); hook_log(m);
        return;
    }
    if (old) *old = (void *)tr;
}

static void hook_thumb(uint32_t a, void *repl, void **old) {
    uint32_t base = a & ~1u;
    unsigned min_len = (base & 3u) ? 10u : 8u;
    uint8_t tr_buf[128];
    unsigned tp = 0;
    unsigned off = 0;
    int it_rem = 0;
    const uint8_t *f = (const uint8_t *)(unsigned long)base;

    while (off < min_len || it_rem > 0) {
        if (tp > sizeof(tr_buf) - 24 || off > 28) {
            hook_log("thumb prologue too long");
            return;
        }
        uint16_t h0 = (uint16_t)(f[off] | (f[off + 1] << 8));
        int is32 = ((h0 & 0xF800u) == 0xE800u || (h0 & 0xF800u) == 0xF000u || (h0 & 0xF800u) == 0xF800u);
        int was_in_it = (it_rem > 0);
        if (it_rem > 0) it_rem--;

        if (!is32) {
            if ((h0 & 0xFF00u) == 0xBF00u && (h0 & 0x000Fu) != 0) {
                it_rem = it_count(h0);
                emit16(tr_buf, &tp, h0);
            } else if ((h0 & 0xF500u) == 0xB100u) {
                /* cbz / cbnz */
                unsigned imm = (((h0 >> 9) & 1u) << 6) | (((h0 >> 3) & 0x1Fu) << 1);
                uint32_t dst = (base + off + 4u + imm) | 1u;
                uint16_t inv = (uint16_t)((h0 ^ 0x0800u) & 0xFD07u);
                if (tp & 2) {
                    /* +0: inv(skip 6 -> +10), +2: ldr.w pc, +6: dst, +10: next */
                    emit16(tr_buf, &tp, (uint16_t)(inv | (3u << 3)));
                    emit16(tr_buf, &tp, 0xF8DF);
                    emit16(tr_buf, &tp, 0xF000);
                    emit32(tr_buf, &tp, dst);
                } else {
                    /* +0: inv(skip 8 -> +12), +2: nop, +4: ldr.w pc, +8: dst, +12: next */
                    emit16(tr_buf, &tp, (uint16_t)(inv | (4u << 3)));
                    emit16(tr_buf, &tp, 0xBF00);
                    emit16(tr_buf, &tp, 0xF8DF);
                    emit16(tr_buf, &tp, 0xF000);
                    emit32(tr_buf, &tp, dst);
                }
            } else if ((h0 & 0xF800u) == 0x4800u) {
                /* ldr rt, [pc, #imm8*4] */
                unsigned rt = (h0 >> 8) & 7u;
                uint32_t lit = ((base + off + 4u) & ~3u) + ((uint32_t)(h0 & 0xFFu) << 2);
                uint32_t val = *(const uint32_t *)(unsigned long)lit;
                emit_t2_movw(tr_buf, &tp, rt, (uint16_t)(val & 0xFFFFu));
                emit_t2_movt(tr_buf, &tp, rt, (uint16_t)(val >> 16));
            } else if ((h0 & 0xF800u) == 0xE000u && !was_in_it) {
                /* unconditional b <imm11> */
                int32_t imm = (int32_t)(h0 & 0x7FFu);
                if (imm & 0x400) imm |= ~0x7FF;
                uint32_t dst = (base + off + 4u + (uint32_t)(imm << 1)) | 1u;
                emit_t2_abs_jump(tr_buf, &tp, dst);
            } else if ((h0 & 0xF000u) == 0xD000u && (h0 & 0x0F00u) < 0x0E00u && !was_in_it) {
                /* conditional b<cond> <imm8> */
                unsigned cond = (h0 >> 8) & 0xFu;
                int32_t imm = (int8_t)(h0 & 0xFFu);
                uint32_t dst = (base + off + 4u + (uint32_t)(imm << 1)) | 1u;
                if (tp & 2) {
                    emit16(tr_buf, &tp, (uint16_t)(0xD000u | ((cond ^ 1u) << 8) | 3u));
                    emit16(tr_buf, &tp, 0xF8DF);
                    emit16(tr_buf, &tp, 0xF000);
                    emit32(tr_buf, &tp, dst);
                } else {
                    emit16(tr_buf, &tp, (uint16_t)(0xD000u | ((cond ^ 1u) << 8) | 4u));
                    emit16(tr_buf, &tp, 0xBF00);
                    emit16(tr_buf, &tp, 0xF8DF);
                    emit16(tr_buf, &tp, 0xF000);
                    emit32(tr_buf, &tp, dst);
                }
            } else if ((h0 & 0xFF78u) == 0x4478u) {
                /* add rd, pc */
                unsigned rd = ((h0 >> 4) & 8u) | (h0 & 7u);
                unsigned rs = (rd == 12u) ? 11u : 12u;
                uint32_t pcval = base + off + 4u;
                /* push.w {rs}; movw rs, lo; movt rs, hi; add rd, rs; pop.w {rs} */
                emit16(tr_buf, &tp, 0xF84Du);
                emit16(tr_buf, &tp, (uint16_t)((rs << 12) | 0x0D04u));
                emit_t2_movw(tr_buf, &tp, rs, (uint16_t)(pcval & 0xFFFFu));
                emit_t2_movt(tr_buf, &tp, rs, (uint16_t)(pcval >> 16));
                emit16(tr_buf, &tp, (uint16_t)(0x4400u | ((rd & 8u) << 4) | (rs << 3) | (rd & 7u)));
                emit16(tr_buf, &tp, 0xF85Du);
                emit16(tr_buf, &tp, (uint16_t)((rs << 12) | 0x0B04u));
            } else {
                emit16(tr_buf, &tp, h0);
            }
            off += 2;
        } else {
            uint16_t h1 = (uint16_t)(f[off + 2] | (f[off + 3] << 8));
            if ((h0 & 0xF800u) == 0xF000u && (h1 & 0xD000u) == 0x9000u && !was_in_it) {
                /* b.w unconditional */
                uint32_t S = (h0 >> 10) & 1u;
                uint32_t J1 = (h1 >> 13) & 1u, J2 = (h1 >> 11) & 1u;
                uint32_t I1 = ~(J1 ^ S) & 1u, I2 = ~(J2 ^ S) & 1u;
                uint32_t imm = (S << 24) | (I1 << 23) | (I2 << 22) | ((uint32_t)(h0 & 0x3FFu) << 12) | ((uint32_t)(h1 & 0x7FFu) << 1);
                if (S) imm |= 0xFE000000u;
                uint32_t dst = (base + off + 4u + imm) | 1u;
                emit_t2_abs_jump(tr_buf, &tp, dst);
            } else if ((h0 & 0xF800u) == 0xF000u && ((h1 & 0xD000u) == 0xD000u || (h1 & 0xD001u) == 0xC000u) && !was_in_it) {
                /* bl / blx */
                uint32_t S = (h0 >> 10) & 1u;
                uint32_t J1 = (h1 >> 13) & 1u, J2 = (h1 >> 11) & 1u;
                uint32_t I1 = ~(J1 ^ S) & 1u, I2 = ~(J2 ^ S) & 1u;
                int is_bl = ((h1 & 0xD000u) == 0xD000u);
                uint32_t imm = (S << 24) | (I1 << 23) | (I2 << 22) | ((uint32_t)(h0 & 0x3FFu) << 12) | ((uint32_t)(h1 & 0x7FFu) << 1);
                if (S) imm |= 0xFE000000u;
                uint32_t dst = is_bl ? ((base + off + 4u + imm) | 1u) : (((base + off + 4u) & ~3u) + (imm & ~3u));
                emit_t2_movw(tr_buf, &tp, 12, (uint16_t)(dst & 0xFFFFu));
                emit_t2_movt(tr_buf, &tp, 12, (uint16_t)(dst >> 16));
                emit16(tr_buf, &tp, 0x47E0u); /* blx r12 */
            } else {
                emit16(tr_buf, &tp, h0);
                emit16(tr_buf, &tp, h1);
            }
            off += 4;
        }
    }

    emit_t2_abs_jump(tr_buf, &tp, (base + off) | 1u);

    if (g_tramp_used7 + tp > TRAMP_CAP) {
        hook_log("trampoline pool full");
        return;
    }
    uint8_t *tr = tramp_base() + g_tramp_used7;
    int r = patch_bytes(tr, tr_buf, tp);
    if (r) {
        char m[80]; snprintf(m, sizeof m, "pool patch failed %d", r); hook_log(m);
        return;
    }
    g_tramp_used7 = (g_tramp_used7 + tp + 3u) & ~3u;

    uint8_t pcode[10];
    unsigned plen = 0;
    if (base & 3u) {
        pcode[plen++] = 0x00; pcode[plen++] = 0xBF; /* nop */
    }
    pcode[plen++] = 0xDF; pcode[plen++] = 0xF8;
    pcode[plen++] = 0x00; pcode[plen++] = 0xF0;
    uint32_t rv = (uint32_t)(unsigned long)repl;
    pcode[plen++] = (uint8_t)(rv & 0xFF);
    pcode[plen++] = (uint8_t)((rv >> 8) & 0xFF);
    pcode[plen++] = (uint8_t)((rv >> 16) & 0xFF);
    pcode[plen++] = (uint8_t)((rv >> 24) & 0xFF);

    r = patch_bytes((void *)(unsigned long)base, pcode, plen);
    if (r) {
        char m[80]; snprintf(m, sizeof m, "thumb patch %p failed %d", (void *)(unsigned long)a, r); hook_log(m);
        return;
    }
    if (old) *old = (void *)((unsigned long)tr | 1u);
}

void skeuse_ms_hook7(void *target, void *repl, void **old) {
    if (old) *old = NULL;
    if (!target || !repl) return;
    pthread_mutex_lock(&g_hook_lock);
    uint32_t a = (uint32_t)(unsigned long)target;
    if (a & 1u) hook_thumb(a, repl, old);
    else hook_arm(a, repl, old);
    pthread_mutex_unlock(&g_hook_lock);
}

void skeuse_ms_patch_msh7(void) {
    static int done;
    if (done) return;
    done = 1;
    unsigned long m = (unsigned long)dlsym(RTLD_DEFAULT, "MSHookFunction");
    if (!m) { hook_log("MSHookFunction not found"); return; }
    uint32_t rv = (uint32_t)(unsigned long)skeuse_ms_hook7;
    if (m & 1u) {
        unsigned long base = m & ~1UL;
        uint8_t p[10]; unsigned n = 0;
        if (base & 3u) { p[n++] = 0x00; p[n++] = 0xBF; }
        p[n++] = 0xDF; p[n++] = 0xF8; p[n++] = 0x00; p[n++] = 0xF0;
        p[n++] = rv; p[n++] = rv >> 8; p[n++] = rv >> 16; p[n++] = rv >> 24;
        int r = patch_bytes((void *)base, p, n);
        char msg[80]; snprintf(msg, sizeof msg, "redirect thumb MSHookFunction@%p r=%d", (void *)m, r);
        hook_log(msg);
    } else {
        uint32_t p[2] = { 0xE51FF004u, rv };
        int r = patch_bytes((void *)m, p, 8);
        char msg[80]; snprintf(msg, sizeof msg, "redirect arm MSHookFunction@%p r=%d", (void *)m, r);
        hook_log(msg);
    }
}
