/* Install and remove the UHD copy shim at Canon's TCM memcpy 0x80007C24 (5D4 1.3.3). Plain C plus inline asm,
 * main core, supervisor mode (DryOS tasks). Both TCM words change with IRQ and FIQ masked (TCM is private to this
 * core, so no copy can run half-patched), then DSB + ISB (Cortex-R4 TCM is not cached). Every write is read back;
 * any mismatch restores Canon's words and fails. The shim block must stay allocated for the camera's life: a copy
 * preempted inside it resumes there, and after removal at 0x80007C2C, which never changes. */
#ifndef UHD_TCM_H
#define UHD_TCM_H
#include <stdint.h>

#define UHD_TCM_ENTRY   0x80007c24u
/* Source of the BTCM boot copy. Restore the camera's own words. */
#define UHD_CANON_W0 UHD_TCM_WORD(0xfef34848u)
#define UHD_CANON_W1 UHD_TCM_WORD(0xfef3484cu)
#define UHD_LDR_PC      0xe51ff004u      /* ldr pc, [pc, #-4] */

#ifndef UHD_TCM_WORD
#define UHD_TCM_WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#endif

static inline uint32_t uhd_irq_off(void)
{
    uint32_t old;
#ifdef UHD_USER_MODE                    /* qemu-arm user mode: cps is a no-op there anyway */
    old = 0;
#else
    asm volatile("mrs %0, cpsr\n cpsid if" : "=r"(old) :: "memory");
#endif
    return old;
}
static inline void uhd_irq_restore(uint32_t old)
{
#ifndef UHD_USER_MODE
    asm volatile("msr cpsr_c, %0" :: "r"(old) : "memory");
#else
    (void)old;
#endif
}
static inline void uhd_barrier(void) { asm volatile("dsb\n isb" ::: "memory"); }

enum { UHD_OK = 0, UHD_E_WORDS = -1, UHD_E_READBACK = -2, UHD_E_ADDR = -3, UHD_E_MPU = -4 };

/* Cortex-R4 MPU (CP15 c6), read only: the highest enabled data region that holds addr wins, and the MPU checks TCM
 * accesses too. Returns AP | region << 4 | 1 << 8 when a region holds addr, 0 when none does (then the background
 * map decides: privileged access allowed when SCTLR.BR is set). Writes nothing; RGNR is put back. */
static inline uint32_t uhd_mpu_decode(uint32_t addr, int n, const uint32_t *base, const uint32_t *size, const uint32_t *acc)
{
    for (int r = n - 1; r >= 0; r--) {
        if (!(size[r] & 1)) continue;
        uint32_t bits = (size[r] >> 1) & 31;
        if (bits < 4) continue;                                     /* sizes below 32 bytes are reserved */
        uint32_t mask = bits >= 31 ? 0xffffffffu : (2u << bits) - 1;      /* region of 2^(bits+1) bytes */
        uint32_t off = addr - (base[r] & ~mask);
        if (off > mask) continue;
        uint32_t sub = (size[r] >> 8) & 0xff;                       /* subregion disable bits (regions of 256 B+) */
        if (bits >= 7 && (sub >> (off >> (bits - 2)) & 1)) continue;
        return ((acc[r] >> 8) & 7) | (uint32_t)r << 4 | 1u << 8 | ((acc[r] >> 12) & 1) << 9;   /* AP, region, found, XN */
    }
    return 0;
}
/* AP 1, 2, 3: privileged read/write */
static inline int uhd_mpu_priv_write(uint32_t d) { uint32_t ap = d & 7; return (d >> 8 & 1) && (ap == 1 || ap == 2 || ap == 3); }

#ifndef UHD_USER_MODE
static inline uint32_t uhd_mpu_lookup(uint32_t addr)
{
    uint32_t type, rgnr, base[16], size[16], acc[16];
    asm volatile("mrc p15, 0, %0, c0, c0, 4" : "=r"(type));
    int n = (type >> 8) & 0xff;
    if (n > 16) n = 16;
    uint32_t f = 0;
    asm volatile("mrs %0, cpsr\n cpsid if" : "=r"(f) :: "memory");
    asm volatile("mrc p15, 0, %0, c6, c2, 0" : "=r"(rgnr));
    for (int r = 0; r < n; r++) {
        asm volatile("mcr p15, 0, %0, c6, c2, 0\n isb" :: "r"(r));
        asm volatile("mrc p15, 0, %0, c6, c1, 0" : "=r"(base[r]));
        asm volatile("mrc p15, 0, %0, c6, c1, 2" : "=r"(size[r]));
        asm volatile("mrc p15, 0, %0, c6, c1, 4" : "=r"(acc[r]));
    }
    asm volatile("mcr p15, 0, %0, c6, c2, 0\n isb" :: "r"(rgnr));
    asm volatile("msr cpsr_c, %0" :: "r"(f) : "memory");
    return uhd_mpu_decode(addr, n, base, size, acc) | (uint32_t)n << 12;
}
static inline uint32_t uhd_atcm_region(void) { uint32_t v; asm volatile("mrc p15, 0, %0, c9, c1, 1" : "=r"(v)); return v; }
static inline uint32_t uhd_btcm_region(void) { uint32_t v; asm volatile("mrc p15, 0, %0, c9, c1, 0" : "=r"(v)); return v; }
#endif

/* Stage A: is TCM writable from the data side? Rewrites 0x80007C28 with a pattern and back to its own value while
 * interrupts are masked (nothing can run the routine meanwhile), and reports what was read back each time. */
static inline int uhd_tcm_write_test(uint32_t *seen_pattern, uint32_t *seen_after)
{
    volatile uint32_t *w = &UHD_TCM_WORD(UHD_TCM_ENTRY);
    uint32_t f = uhd_irq_off(), rc = UHD_OK;
    if (w[0] != UHD_CANON_W0 || w[1] != UHD_CANON_W1) rc = UHD_E_WORDS;
    else {
        w[1] = UHD_CANON_W1 ^ 0x00000f00u; uhd_barrier(); *seen_pattern = w[1];
        w[1] = UHD_CANON_W1;              uhd_barrier(); *seen_after = w[1];
        if (*seen_after != UHD_CANON_W1) rc = UHD_E_READBACK;
    }
    uhd_irq_restore(f);
    return rc;
}

/* entry: address of the shim block (ARM code, 4-aligned, never freed). */
static inline int uhd_tcm_install(uint32_t entry)
{
    volatile uint32_t *w = &UHD_TCM_WORD(UHD_TCM_ENTRY);
    if (!entry || (entry & 3)) return UHD_E_ADDR;
    uint32_t f = uhd_irq_off();
    int rc = UHD_OK;
    if (w[0] != UHD_CANON_W0 || w[1] != UHD_CANON_W1) rc = UHD_E_WORDS;
    else {
        w[1] = entry;
        w[0] = UHD_LDR_PC;
        uhd_barrier();
        if (w[0] != UHD_LDR_PC || w[1] != entry) {
            w[0] = UHD_CANON_W0; w[1] = UHD_CANON_W1; uhd_barrier();
            rc = UHD_E_READBACK;
        }
    }
    uhd_irq_restore(f);
    return rc;
}

static inline int uhd_tcm_installed(uint32_t entry)
{
    return UHD_TCM_WORD(UHD_TCM_ENTRY) == UHD_LDR_PC && UHD_TCM_WORD(UHD_TCM_ENTRY + 4) == entry;
}

/* Puts Canon's words back if ours are there; UHD_OK also when nothing was installed. */
static inline int uhd_tcm_remove(uint32_t entry)
{
    volatile uint32_t *w = &UHD_TCM_WORD(UHD_TCM_ENTRY);
    uint32_t f = uhd_irq_off();
    int rc = UHD_OK;
    if (w[0] == UHD_LDR_PC && w[1] == entry) {
        w[0] = UHD_CANON_W0;
        w[1] = UHD_CANON_W1;
        uhd_barrier();
    }
    if (w[0] != UHD_CANON_W0 || w[1] != UHD_CANON_W1) rc = UHD_E_WORDS;
    uhd_irq_restore(f);
    return rc;
}
#endif
