
/* ===== native region support (generate_mission_native.py) =====
 * FRONTIER_SPU_NATIVE=1 runs the hot mission loops as merged native regions,
 * =2 also re-runs 1/32 of region entries through the original blocks on a
 * copy of the SPU state and compares registers, pc, next transfer and all LS.
 * Unset/0: the original lifted blocks run unchanged. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "native_ops.h"
#ifndef _INC_STDIO   /* the installer's minimal CRT headers (the JIT build) */
FILE* fopen(const char*, const char*);
int fclose(FILE*);
size_t fwrite(const void*, size_t, size_t, FILE*);
#endif
int frontier_spu_native_mode(void);   /* exported by the host executable */
extern int g_spu_ls_watch_n;
extern int g_spu_smc_watch;
static inline u128 nls_read128(const uint8_t* ls, uint32_t lsa) {
    lsa &= SPU_LS_MASK & ~0xFu;
    __m128i v = _mm_loadu_si128((const __m128i*)(ls + lsa));
    v = _mm_shuffle_epi8(v, _mm_set_epi8(12,13,14,15, 8,9,10,11, 4,5,6,7, 0,1,2,3));
    u128 r; _mm_storeu_si128((__m128i*)&r, v); return r;
}
static inline void nls_write128(uint8_t* ls, uint32_t lsa, u128 val) {
    lsa &= SPU_LS_MASK & ~0xFu;
    __m128i v = _mm_loadu_si128((const __m128i*)&val);
    v = _mm_shuffle_epi8(v, _mm_set_epi8(12,13,14,15, 8,9,10,11, 4,5,6,7, 0,1,2,3));
    _mm_storeu_si128((__m128i*)(ls + lsa), v);
}
static int s_native_mode = -1;
static inline int native_mode(const spu_context* ctx) {
    if (__builtin_expect(s_native_mode < 0, 0)) s_native_mode = frontier_spu_native_mode();
    if (!s_native_mode) return 0;
    /* the regions skip the per-access LS probes and the per-block trampoline
     * (interrupt check), so they run only when none of that is active */
    if (g_spu_ls_probe != 0 || g_spu_ls_watch_n != 0 || g_spu_smc_watch != 0) return 0;
    if (ctx->int_enable || (ctx->image_id == 2 && ctx->policy_mode)) return 0;
    /* nfma & co. restore the default MXCSR; regions start only from it */
    if ((_mm_getcsr() & 0xFFC0u) != 0x1f80u) return 0;
    return s_native_mode;
}
#define FRONTIER_NATIVE_STUB(R, PC) do { const int _nm = native_mode(ctx); if (_nm) { \
        if (_nm == 2 && native_verify_##R(ctx, (PC))) return; \
        if (_nm == 3) { native_slow_run(ctx, (PC), native_region_##R); return; } \
        native_region_##R(ctx, (PC)); return; } } while (0)
/* FRONTIER_SPU_NATIVE=3 (diagnostic only): run the region, then spin as long
 * again -- doubles the cost of the hot loops to measure how much the frame
 * rate depends on SPU mission speed. */
static __attribute__((noinline)) void native_slow_run(spu_context* ctx, uint32_t pc, void (*region)(spu_context*, uint32_t)) {
    const unsigned long long t0 = __rdtsc();
    region(ctx, pc);
    const unsigned long long t1 = __rdtsc();
    while (__rdtsc() - t1 < t1 - t0) _mm_pause();
}

typedef struct { uint32_t pc; void (*fn)(spu_context*); } native_ref_entry;
static volatile long s_nv_lock;
static spu_context* s_nv_ctx;
static uint8_t* s_nv_ls;
static unsigned s_nv_tick, s_nv_runs, s_nv_fail, s_nv_steps;
static unsigned long long s_nv_ref_cyc, s_nv_nat_cyc;
static void (*native_ref_find(const native_ref_entry* t, uint32_t pc))(spu_context*) {
    for (; t->fn; ++t) if (t->pc == pc) return t->fn;
    return 0;
}
static __attribute__((noinline)) int native_verify_run(spu_context* ctx, uint32_t entry,
        void (*region)(spu_context*, uint32_t), const native_ref_entry* tab, const char* name) {
    if ((++s_nv_tick & 31u) != 0) return 0;
    if (__sync_lock_test_and_set(&s_nv_lock, 1)) return 0;
    if (!s_nv_ctx) { s_nv_ctx = (spu_context*)malloc(sizeof(spu_context)); s_nv_ls = (uint8_t*)malloc(SPU_LS_SIZE); }
    if (!s_nv_ctx || !s_nv_ls) { __sync_lock_release(&s_nv_lock); return 0; }
    spu_context* ref = s_nv_ctx;
    memcpy(ref, ctx, sizeof(spu_context));
    if (ctx->ls == ctx->ls_store) ref->ls = ref->ls_store;
    else { memcpy(s_nv_ls, ctx->ls, SPU_LS_SIZE); ref->ls = s_nv_ls; }
    /* FRONTIER_SPU_NATIVE_CAPTURE=<dir>: keep some real entry states for the
     * offline benchmark (bench_native.c): entry, context bytes, LS bytes. */
    {
        static int cap = -1; static const char* dir; static unsigned taken[64], seen[64];
        if (cap < 0) { dir = getenv("FRONTIER_SPU_NATIVE_CAPTURE"); cap = dir ? 1 : 0; }
        const unsigned id = (unsigned)(((uintptr_t)tab >> 4) * 2654435761u) & 63u;
        if (cap && (seen[id]++ % 2048u) == 0 && taken[id] < 40) {
            char path[1024]; size_t n = 0;
            while (dir[n] && n < 900) { path[n] = dir[n]; n++; }
            path[n++] = '\\';
            for (const char* s = name; *s && n < 1000; ) path[n++] = *s++;
            path[n++] = '-';
            for (int sh = 16; sh >= 0; sh -= 4) path[n++] = "0123456789ABCDEF"[(entry >> sh) & 15];
            const unsigned k = taken[id]++;
            path[n++] = '-'; path[n++] = (char)('0' + k / 10 % 10); path[n++] = (char)('0' + k % 10);
            memcpy(path + n, ".bin", 5);
            FILE* f = fopen(path, "wb");
            if (f) { fwrite(&entry, 4, 1, f); fwrite(ctx, sizeof(spu_context), 1, f); fwrite(ctx->ls, SPU_LS_SIZE, 1, f); fclose(f); }
        }
    }
    const unsigned csr = _mm_getcsr();
    void (*const tramp_in)(spu_context*) = g_spu_trampoline_fn;
    /* original semantics: one block per trampoline step, continuing while the
     * next block is a region member (what the region turns into a goto) */
    void (*fn)(spu_context*) = native_ref_find(tab, entry & SPU_LS_MASK);
    unsigned steps = 0;
    const unsigned long long t0 = __rdtsc();
    while (fn && steps < (1u << 22)) {
        g_spu_trampoline_fn = 0;
        fn(ref); ++steps;
        const uint32_t npc = ref->pc & SPU_LS_MASK;
        const int direct = g_spu_trampoline_fn && g_spu_trampoline_fn != spu_indirect_branch;
        if (!direct && npc == (ref->drain_ret_pc & SPU_LS_MASK)) break;
        fn = native_ref_find(tab, npc);
    }
    const unsigned long long t1 = __rdtsc();
    void (*const tramp_ref)(spu_context*) = g_spu_trampoline_fn;
    const uint32_t pc_ref = ref->pc;
    const unsigned csr_ref = _mm_getcsr();
    _mm_setcsr(csr);
    g_spu_trampoline_fn = tramp_in;
    const unsigned long long t2 = __rdtsc();
    region(ctx, entry);
    const unsigned long long t3 = __rdtsc();
    s_nv_ref_cyc += t1 - t0; s_nv_nat_cyc += t3 - t2;
    int bad = 0, reg = -1;
    if (memcmp(ref->gpr, ctx->gpr, sizeof(ctx->gpr))) {
        bad |= 1; for (int i = 0; i < 128; i++) if (memcmp(&ref->gpr[i], &ctx->gpr[i], 16)) { reg = i; break; }
    }
    if (pc_ref != ctx->pc) bad |= 2;
    if (tramp_ref != g_spu_trampoline_fn) bad |= 4;
    if (memcmp(ref->ls, ctx->ls, SPU_LS_SIZE)) bad |= 8;
    if ((csr_ref & 0xFFC0u) != (_mm_getcsr() & 0xFFC0u)) bad |= 16;   /* control bits; sticky flags are never read */
    s_nv_runs++; s_nv_steps += steps;
    if (bad) {
        s_nv_fail++;
        if (s_nv_fail <= 20) {
            fprintf(stderr, "[spu-native] VERIFY MISMATCH region=%s entry=0x%05X steps=%u mask=0x%X reg=%d pc ref=0x%05X native=0x%05X\n",
                    name, entry, steps, bad, reg, pc_ref, ctx->pc);
            fflush(stderr);
        }
    }
    if ((s_nv_runs & 1023u) == 0) {
        fprintf(stderr, "[spu-native] verify runs=%u fail=%u avg_blocks=%u last=%s ref_cyc/run=%llu native_cyc/run=%llu\n",
                s_nv_runs, s_nv_fail, s_nv_steps / s_nv_runs, name, s_nv_ref_cyc / s_nv_runs, s_nv_nat_cyc / s_nv_runs);
        fflush(stderr);
    }
    {   /* per-entry statistics: which entries carry the time (ref cycles) */
        static uint32_t epc[48]; static unsigned long long en[48], eblk[48], ecyc[48], encyc[48];
        int i = 0; while (i < 48 && epc[i] && epc[i] != entry) i++;
        if (i < 48) { epc[i] = entry; en[i]++; eblk[i] += steps; ecyc[i] += t1 - t0; encyc[i] += t3 - t2; }
        if ((s_nv_runs & 65535u) == 0)
            for (int k = 0; k < 48 && epc[k]; k++)
                fprintf(stderr, "[spu-native] entry 0x%05X n=%llu blocks/entry=%llu ref_cyc=%llu native_cyc=%llu\n",
                        epc[k], en[k], eblk[k] / en[k], ecyc[k], encyc[k]);
    }
    __sync_lock_release(&s_nv_lock);
    return 1;
}
