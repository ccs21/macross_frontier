/* Faster drop-in equivalents of SPU helpers, used only inside native regions.
 * Each must return bit-identical results to the helper it replaces for every
 * input (test_native_ops.c checks this exhaustively per byte / on large
 * biased random sets; FRONTIER_SPU_NATIVE=2 checks it again in the game). */
#pragma once
#include <immintrin.h>

/* ---- integer helpers whose SDK x86 form is a scalar loop ---- */
#define NLD(v) _mm_loadu_si128((const __m128i*)&(v))
static inline __attribute__((always_inline)) u128 nst(__m128i v) { u128 r; _mm_storeu_si128((__m128i*)&r, v); return r; }
/* element-wise integer ops (word lanes = host lanes; elementwise halfword ops
 * do not depend on the within-word halfword order) */
#define NBIN(name, expr) static inline __attribute__((always_inline)) u128 name(u128 a_, u128 b_) { \
    const __m128i a = NLD(a_), b = NLD(b_); return nst(expr); }
#define NIMM(name, expr) static inline __attribute__((always_inline)) u128 name(u128 a_, int32_t imm) { \
    const __m128i a = NLD(a_); return nst(expr); }
static inline __attribute__((always_inline)) u128 nst(__m128i v);
#define N1 _mm_set1_epi32(-1)
#define NSB _mm_set1_epi32((int)0x80000000u)
NBIN(na, _mm_add_epi32(a, b))
NBIN(nsf, _mm_sub_epi32(b, a))
NBIN(nand, _mm_and_si128(a, b))
NBIN(nandc, _mm_andnot_si128(b, a))
NBIN(nor, _mm_or_si128(a, b))
NBIN(norc, _mm_or_si128(a, _mm_xor_si128(b, N1)))
NBIN(nxor, _mm_xor_si128(a, b))
NBIN(nnor, _mm_xor_si128(_mm_or_si128(a, b), N1))
NBIN(nnand, _mm_xor_si128(_mm_and_si128(a, b), N1))
NBIN(nceq, _mm_cmpeq_epi32(a, b))
NBIN(ncgt, _mm_cmpgt_epi32(a, b))
NBIN(nclgt, _mm_cmpgt_epi32(_mm_xor_si128(a, NSB), _mm_xor_si128(b, NSB)))
NBIN(nceqh, _mm_cmpeq_epi16(a, b))
NBIN(nclgth, _mm_cmpgt_epi16(_mm_xor_si128(a, _mm_set1_epi16((short)0x8000)), _mm_xor_si128(b, _mm_set1_epi16((short)0x8000))))
NBIN(nshl, _mm_sllv_epi32(a, _mm_and_si128(b, _mm_set1_epi32(63))))
NBIN(nrotm, _mm_srlv_epi32(a, _mm_and_si128(_mm_sub_epi32(_mm_setzero_si128(), b), _mm_set1_epi32(63))))
NBIN(nmpyu, _mm_mullo_epi32(_mm_and_si128(a, _mm_set1_epi32(0xFFFF)), _mm_and_si128(b, _mm_set1_epi32(0xFFFF))))
NBIN(ncg, _mm_srli_epi32(_mm_cmpgt_epi32(_mm_xor_si128(a, NSB), _mm_xor_si128(_mm_add_epi32(a, b), NSB)), 31))
NIMM(nai, _mm_add_epi32(a, _mm_set1_epi32(imm)))
NIMM(nsfi, _mm_sub_epi32(_mm_set1_epi32(imm), a))
NIMM(nandi, _mm_and_si128(a, _mm_set1_epi32(imm)))
NIMM(nxori, _mm_xor_si128(a, _mm_set1_epi32(imm)))
NIMM(nandbi, _mm_and_si128(a, _mm_set1_epi8((char)imm)))
NIMM(nceqi, _mm_cmpeq_epi32(a, _mm_set1_epi32(imm)))
NIMM(ncgti, _mm_cmpgt_epi32(a, _mm_set1_epi32(imm)))
NIMM(nclgti, _mm_cmpgt_epi32(_mm_xor_si128(a, NSB), _mm_xor_si128(_mm_set1_epi32(imm), NSB)))
NIMM(nshli, _mm_sllv_epi32(a, _mm_set1_epi32(imm & 63)))
NIMM(nrotmi, _mm_srlv_epi32(a, _mm_set1_epi32((0 - imm) & 63)))
NIMM(nrotmai, _mm_srav_epi32(a, _mm_set1_epi32(((0 - imm) & 63) > 31 ? 31 : ((0 - imm) & 63))))
NIMM(nroti, _mm_or_si128(_mm_sllv_epi32(a, _mm_set1_epi32(imm & 31)), _mm_srlv_epi32(a, _mm_set1_epi32((32 - (imm & 31)) & 63))))
NIMM(nmpyui, _mm_mullo_epi32(_mm_and_si128(a, _mm_set1_epi32(0xFFFF)), _mm_set1_epi32(imm & 0xFFFF)))
static inline __attribute__((always_inline)) u128 nselb(u128 a_, u128 b_, u128 c_) {
    const __m128i a = NLD(a_), b = NLD(b_), c = NLD(c_);
    return nst(_mm_or_si128(_mm_andnot_si128(c, a), _mm_and_si128(c, b)));
}
static inline __attribute__((always_inline)) u128 naddx(u128 a_, u128 b_, u128 c_) {
    const __m128i a = NLD(a_), b = NLD(b_), c = NLD(c_);
    return nst(_mm_add_epi32(_mm_add_epi32(a, b), _mm_and_si128(c, _mm_set1_epi32(1))));
}
/* cntb: per-byte population count (byte positions are layout-independent) */
static inline __attribute__((always_inline)) u128 ncntb(u128 a) {
    const __m128i lut = _mm_setr_epi8(0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4), m = _mm_set1_epi8(15);
    const __m128i v = NLD(a);
    return nst(_mm_add_epi8(_mm_shuffle_epi8(lut, _mm_and_si128(v, m)),
                            _mm_shuffle_epi8(lut, _mm_and_si128(_mm_srli_epi16(v, 4), m))));
}
/* cwd: insertion control for word (a.word0 + i7) & 0xC; host word w of the
 * default pattern is 0x10111213 + 0x04040404*w, the selected word 0x00010203 */
static inline __attribute__((always_inline)) u128 ncwd(u128 a, int i7) {
    const int w = (int)((((uint32_t)a._u32[0] + (uint32_t)i7) >> 2) & 3u);
    const __m128i base = _mm_setr_epi32(0x10111213, 0x14151617, 0x18191A1B, 0x1C1D1E1F);
    const __m128i sel = _mm_cmpeq_epi32(_mm_setr_epi32(0, 1, 2, 3), _mm_set1_epi32(w));
    return nst(_mm_blendv_epi8(base, _mm_set1_epi32(0x00010203), sel));
}
/* shlqbii / rotqbii by 0..7 bits of the 128-bit value; logical word order is
 * host lane 0 (most significant) .. lane 3 */
static inline __attribute__((always_inline)) u128 nshlqbii(u128 a, int sh) {
    sh &= 7; const __m128i v = NLD(a);
    const __m128i next = _mm_srli_si128(v, 4);                  /* lane i <- lane i+1, lane 3 <- 0 */
    return nst(_mm_or_si128(_mm_sll_epi32(v, _mm_cvtsi32_si128(sh)), _mm_srl_epi32(next, _mm_cvtsi32_si128(32 - sh))));
}
static inline __attribute__((always_inline)) u128 nrotqbii(u128 a, int sh) {
    sh &= 7; const __m128i v = NLD(a);
    const __m128i next = _mm_shuffle_epi32(v, _MM_SHUFFLE(0, 3, 2, 1)); /* lane i <- lane i+1, lane 3 <- lane 0 */
    return nst(_mm_or_si128(_mm_sll_epi32(v, _mm_cvtsi32_si128(sh)), _mm_srl_epi32(next, _mm_cvtsi32_si128(32 - sh))));
}
/* csflt / cuflt (int -> float, scaled by 2^-(155-i8), truncated, exponent
 * range 1..255, overflow -> sign|0x7FFFFFFF, underflow -> 0). Needs MXCSR
 * rounding toward zero (regions run under NRZ2_CSR): the hardware conversion
 * then truncates exactly like spu__sf_pack, and only the exponent is rebased. */
static inline __attribute__((always_inline)) __m128i nflt_rebase(__m128i bits, __m128i nonzero, int i8) {
    const int e2 = (i8 & 0xFF) - 155;
    const __m128i e = _mm_add_epi32(_mm_and_si128(_mm_srli_epi32(bits, 23), _mm_set1_epi32(0xFF)), _mm_set1_epi32(e2));
    const __m128i sign = _mm_and_si128(bits, _mm_set1_epi32((int)0x80000000u));
    const __m128i norm = _mm_or_si128(_mm_or_si128(sign, _mm_slli_epi32(e, 23)), _mm_and_si128(bits, _mm_set1_epi32(0x7FFFFF)));
    const __m128i over = _mm_cmpgt_epi32(e, _mm_set1_epi32(255)), under = _mm_cmplt_epi32(e, _mm_set1_epi32(1));
    __m128i r = _mm_blendv_epi8(norm, _mm_or_si128(sign, _mm_set1_epi32(0x7FFFFFFF)), over);
    r = _mm_andnot_si128(under, r);
    return _mm_and_si128(r, nonzero);
}
static inline __attribute__((always_inline)) u128 ncsflt(u128 a, int i8) {
    const __m128i v = NLD(a);
    const __m128i bits = _mm_castps_si128(_mm_cvtepi32_ps(v));
    return nst(nflt_rebase(bits, _mm_xor_si128(_mm_cmpeq_epi32(v, _mm_setzero_si128()), _mm_set1_epi32(-1)), i8));
}
static inline __attribute__((always_inline)) u128 ncuflt(u128 a, int i8) {
    const __m128i v = NLD(a);
    /* top bit set: truncating v>>1 keeps the same 24 leading bits, exponent + 1 */
    const __m128i hi = _mm_castps_si128(_mm_cvtepi32_ps(_mm_srli_epi32(v, 1)));
    const __m128i lo = _mm_castps_si128(_mm_cvtepi32_ps(v));
    const __m128i big = _mm_srai_epi32(v, 31);
    const __m128i bits = _mm_blendv_epi8(lo, _mm_add_epi32(hi, _mm_set1_epi32(1 << 23)), big);
    return nst(nflt_rebase(bits, _mm_xor_si128(_mm_cmpeq_epi32(v, _mm_setzero_si128()), _mm_set1_epi32(-1)), i8));
}
/* fi: spu_fi in 64-bit lanes (same integer formula) */
static inline __attribute__((always_inline)) u128 nfi(u128 a, u128 b) {
    const __m256i est = _mm256_cvtepu32_epi64(NLD(b)), ya = _mm256_cvtepu32_epi64(NLD(a));
    const __m256i exp = _mm256_and_si256(_mm256_srli_epi64(est, 23), _mm256_set1_epi64x(0xFF));
    const __m256i base = _mm256_and_si256(_mm256_srli_epi64(est, 10), _mm256_set1_epi64x(0x1FFF));
    const __m256i step = _mm256_and_si256(est, _mm256_set1_epi64x(0x3FF));
    const __m256i y = _mm256_and_si256(ya, _mm256_set1_epi64x(0x7FFFF));
    __m256i m = _mm256_sub_epi64(_mm256_slli_epi64(_mm256_or_si256(base, _mm256_set1_epi64x(1 << 13)), 19),
                                 _mm256_mul_epu32(step, y));
    const __m256i below1 = _mm256_cmpgt_epi64(_mm256_set1_epi64x(1ll << 32), m);   /* m < 2^32 */
    m = _mm256_blendv_epi8(m, _mm256_slli_epi64(m, 1), below1);
    const __m256i e = _mm256_add_epi64(exp, below1);                                 /* below1 = -1 */
    const __m256i frac = _mm256_and_si256(_mm256_srli_epi64(m, 9), _mm256_set1_epi64x(0x7FFFFF));
    const __m256i sign = _mm256_and_si256(est, _mm256_set1_epi64x(0x80000000ll));
    __m256i r = _mm256_or_si256(_mm256_or_si256(sign, _mm256_slli_epi64(e, 23)), frac);
    const __m256i zero = _mm256_or_si256(_mm256_cmpeq_epi64(exp, _mm256_setzero_si256()),
                                         _mm256_cmpeq_epi64(e, _mm256_setzero_si256()));
    r = _mm256_andnot_si256(zero, r);
    /* narrow 4 x 64 -> 4 x 32 (low halves) */
    const __m256i packed = _mm256_permutevar8x32_epi32(r, _mm256_setr_epi32(0, 2, 4, 6, 0, 0, 0, 0));
    return nst(_mm256_castsi256_si128(packed));
}

/* shufb: same as spu_helpers.h SSE4.1 spu_shufb (SPU byte p at host p^3).
 * pshufb ignores bits 4-6 and zeroes on bit 7, which the special-selector
 * blend overrides anyway, so the index needs only the ^3. Specials by signed
 * byte value: 0x80..0xBF -> 0x00, 0xC0..0xDF -> 0xFF, 0xE0..0xFF -> 0x80. */
static inline __attribute__((always_inline)) u128 nshufb(u128 a, u128 b, u128 c) {
    __m128i A, B, C; memcpy(&A, &a, 16); memcpy(&B, &b, 16); memcpy(&C, &c, 16);
    const __m128i idx = _mm_xor_si128(C, _mm_set1_epi8(3));
    __m128i r = _mm_blendv_epi8(_mm_shuffle_epi8(A, idx), _mm_shuffle_epi8(B, idx), _mm_slli_epi16(C, 3));
    const __m128i s1 = _mm_cmpgt_epi8(C, _mm_set1_epi8(-65));
    const __m128i s2 = _mm_cmpgt_epi8(C, _mm_set1_epi8(-33));
    const __m128i special = _mm_xor_si128(s1, _mm_and_si128(s2, _mm_set1_epi8(0x7F)));
    r = _mm_blendv_epi8(r, special, C);
    u128 out; memcpy(&out, &r, 16); return out;
}

/* rz_candidate_scoped (rz_helpers.h) with the same lane rules in fewer ops:
 * fast path only if every input lane is +-0 or a normal (exponent 1..254) and
 * every result lane is +-0 or a normal other than min-normal / max-finite;
 * otherwise the whole vector takes rz_exact, exactly like the original.
 * t = bits << 1 drops the sign: zero <-> t == 0, normal <-> t in [0x01000000, 0xFEFFFFFF]. */
static inline __attribute__((always_inline)) __m128i nrz_ok_in(__m128i v) {
    const __m128i t = _mm_slli_epi32(v, 1);
    const __m128i u = _mm_xor_si128(_mm_sub_epi32(t, _mm_set1_epi32(0x01000000)), _mm_set1_epi32((int)0x80000000u));
    return _mm_or_si128(_mm_cmplt_epi32(u, _mm_set1_epi32(0x7E000000)), _mm_cmpeq_epi32(t, _mm_setzero_si128()));
}
static inline __attribute__((always_inline)) u128 nrz(int op, u128 a, u128 b, u128 c) {
#ifdef NATIVE_FAST_FLOAT   /* experiment only: hardware RZ result, no SPU range checks (NOT bit-exact) */
    { __m128 x, y, z; memcpy(&x, &a, 16); memcpy(&y, &b, 16); memcpy(&z, &c, 16); __m128 r;
      switch (op) { case 0: r = _mm_add_ps(x, y); break; case 1: r = _mm_mul_ps(x, y); break;
      case 2: r = _mm_fmadd_ps(x, y, z); break; case 3: r = _mm_fmsub_ps(x, y, z); break;
      case 4: r = _mm_fnmadd_ps(x, y, z); break; default: r = _mm_sub_ps(x, y); break; }
      const __m128i bi = _mm_castps_si128(r);
      const __m128i zr = _mm_cmpeq_epi32(_mm_slli_epi32(bi, 1), _mm_setzero_si128());
      u128 out; _mm_storeu_si128((__m128i*)&out, _mm_andnot_si128(zr, bi)); return out; }
#endif
    __m128i ai, bi, ci; memcpy(&ai, &a, 16); memcpy(&bi, &b, 16); memcpy(&ci, &c, 16);
    __m128i ok = _mm_and_si128(nrz_ok_in(ai), nrz_ok_in(bi));
    if (op >= 2 && op <= 4) ok = _mm_and_si128(ok, nrz_ok_in(ci));
    const __m128 x = _mm_castsi128_ps(ai), y = _mm_castsi128_ps(bi), z = _mm_castsi128_ps(ci);
    __m128 r;
    switch (op) {
    case 0: r = _mm_add_ps(x, y); break; case 1: r = _mm_mul_ps(x, y); break;
    case 2: r = _mm_fmadd_ps(x, y, z); break; case 3: r = _mm_fmsub_ps(x, y, z); break;
    case 4: r = _mm_fnmadd_ps(x, y, z); break; default: r = _mm_sub_ps(x, y); break;
    }
    const __m128i bits = _mm_castps_si128(r);
    const __m128i t = _mm_slli_epi32(bits, 1);
    const __m128i zero = _mm_cmpeq_epi32(t, _mm_setzero_si128());
    /* normal and not min-normal (t 0x01000000) nor max-finite (t 0xFEFFFFFE): t in [0x01000001, 0xFEFFFFFD] */
    const __m128i u = _mm_xor_si128(_mm_sub_epi32(t, _mm_set1_epi32(0x01000001)), _mm_set1_epi32((int)0x80000000u));
    ok = _mm_and_si128(ok, _mm_or_si128(_mm_cmplt_epi32(u, _mm_set1_epi32(0x7DFFFFFD)), zero));
#ifdef NATIVE_COUNT
    extern unsigned long long g_nrz_calls, g_nrz_slow, g_nrz_why[8];
    g_nrz_calls++;
    if (_mm_movemask_epi8(ok) != 0xFFFF) {
        g_nrz_slow++;
        const int in_bad = _mm_movemask_epi8(_mm_and_si128(_mm_and_si128(nrz_ok_in(ai), nrz_ok_in(bi)),
                               (op >= 2 && op <= 4) ? nrz_ok_in(ci) : _mm_set1_epi32(-1))) != 0xFFFF;
        const __m128i e255 = _mm_set1_epi32(0x7F800000);
        const int has255 = _mm_movemask_epi8(_mm_or_si128(_mm_cmpeq_epi32(_mm_and_si128(ai, e255), e255),
                               _mm_or_si128(_mm_cmpeq_epi32(_mm_and_si128(bi, e255), e255),
                               (op >= 2 && op <= 4) ? _mm_cmpeq_epi32(_mm_and_si128(ci, e255), e255) : _mm_setzero_si128()))) != 0;
        g_nrz_why[in_bad ? (has255 ? 0 : 1) : 2]++;
        if (!in_bad) { const __m128i mn = _mm_cmpeq_epi32(t, _mm_set1_epi32(0x01000000)), mx = _mm_cmpeq_epi32(t, _mm_set1_epi32((int)0xFEFFFFFEu));
            if (_mm_movemask_epi8(mn)) g_nrz_why[3]++; if (_mm_movemask_epi8(mx)) g_nrz_why[4]++;
            const __m128i e = _mm_and_si128(bits, e255);
            if (_mm_movemask_epi8(_mm_cmpeq_epi32(e, e255))) g_nrz_why[5]++;
            if (_mm_movemask_epi8(_mm_andnot_si128(zero, _mm_cmpeq_epi32(e, _mm_setzero_si128())))) g_nrz_why[6]++; }
    }
#endif
    if (__builtin_expect(_mm_movemask_epi8(ok) != 0xFFFF, 0)) return rz_exact(op, a, b, c);
    u128 out; _mm_storeu_si128((__m128i*)&out, _mm_andnot_si128(zero, bits)); return out;
}

/* nrz2: same results as rz_candidate_scoped, cheaper checks, for code running
 * under MXCSR 0xFFC0 (round toward zero + DAZ + FTZ, exceptions masked) instead
 * of 0x7f80. DAZ/FTZ give the SPU's treatment of denormal inputs and tiny
 * results directly (zero; the sign is cleared below like the original), so the
 * fast path needs only: no exponent-255 lane in any input, and no result at or
 * above max-finite (RZ overflow lands exactly there) or exactly min-normal
 * (both excluded by the original). Anything else takes rz_exact under the
 * original 0x7f80, like the original. test_native_ops.c checks equivalence. */
#define NRZ2_CSR 0xFFC0u
static inline __attribute__((always_inline)) u128 nrz2(int op, u128 a, u128 b, u128 c) {
    __m128i ai, bi, ci; memcpy(&ai, &a, 16); memcpy(&bi, &b, 16); memcpy(&ci, &c, 16);
    const __m128i E = _mm_set1_epi32(0x7F800000);
    __m128i emax = _mm_max_epu32(_mm_and_si128(ai, E), _mm_and_si128(bi, E));
    if (op >= 2 && op <= 4) emax = _mm_max_epu32(emax, _mm_and_si128(ci, E));
    const __m128 x = _mm_castsi128_ps(ai), y = _mm_castsi128_ps(bi), z = _mm_castsi128_ps(ci);
    __m128 r;
    switch (op) {
    case 0: r = _mm_add_ps(x, y); break; case 1: r = _mm_mul_ps(x, y); break;
    case 2: r = _mm_fmadd_ps(x, y, z); break; case 3: r = _mm_fmsub_ps(x, y, z); break;
    case 4: r = _mm_fnmadd_ps(x, y, z); break; default: r = _mm_sub_ps(x, y); break;
    }
    const __m128i bits = _mm_castps_si128(r);
    const __m128i mag = _mm_and_si128(bits, _mm_set1_epi32(0x7FFFFFFF));
    const __m128i zero = _mm_cmpeq_epi32(mag, _mm_setzero_si128());
    /* bad lane: input exponent 255 | |r| >= max-finite | |r| == min-normal */
    const __m128i bad = _mm_or_si128(_mm_or_si128(_mm_cmpeq_epi32(emax, E),
                                     _mm_cmpgt_epi32(mag, _mm_set1_epi32(0x7F7FFFFE))),
                                     _mm_cmpeq_epi32(mag, _mm_set1_epi32(0x00800000)));
#ifdef NATIVE_NOFALLBACK  /* experiment only: checks computed, fallback not taken (NOT exact) */
    { extern volatile int g_nrz_sink; if (!_mm_testz_si128(bad, bad)) g_nrz_sink = 1; }
#else
    if (__builtin_expect(!_mm_testz_si128(bad, bad), 0)) {
        _mm_setcsr(0x7f80u); const u128 e = rz_exact(op, a, b, c); _mm_setcsr(NRZ2_CSR); return e;
    }
#endif
    u128 out; _mm_storeu_si128((__m128i*)&out, _mm_andnot_si128(zero, bits)); return out;
}
/* nrz2f: the fast path of nrz2 only. A bad lane (where nrz2 would call
 * rz_exact) is ORed into *nb instead; the generated code then discards the
 * whole straight-line segment and re-runs it with nrz2 (see the generator),
 * so results stay identical while the hot path has no calls at all. */
static inline __attribute__((always_inline)) u128 nrz2f(int op, u128 a, u128 b, u128 c, __m128i* nb) {
    __m128i ai, bi, ci; memcpy(&ai, &a, 16); memcpy(&bi, &b, 16); memcpy(&ci, &c, 16);
    const __m128i E = _mm_set1_epi32(0x7F800000);
    __m128i emax = _mm_max_epu32(_mm_and_si128(ai, E), _mm_and_si128(bi, E));
    if (op >= 2 && op <= 4) emax = _mm_max_epu32(emax, _mm_and_si128(ci, E));
    const __m128 x = _mm_castsi128_ps(ai), y = _mm_castsi128_ps(bi), z = _mm_castsi128_ps(ci);
    __m128 r;
    switch (op) {
    case 0: r = _mm_add_ps(x, y); break; case 1: r = _mm_mul_ps(x, y); break;
    case 2: r = _mm_fmadd_ps(x, y, z); break; case 3: r = _mm_fmsub_ps(x, y, z); break;
    case 4: r = _mm_fnmadd_ps(x, y, z); break; default: r = _mm_sub_ps(x, y); break;
    }
    const __m128i bits = _mm_castps_si128(r);
    const __m128i mag = _mm_and_si128(bits, _mm_set1_epi32(0x7FFFFFFF));
    const __m128i zero = _mm_cmpeq_epi32(mag, _mm_setzero_si128());
    *nb = _mm_or_si128(*nb, _mm_or_si128(_mm_or_si128(_mm_cmpeq_epi32(emax, E),
                       _mm_cmpgt_epi32(mag, _mm_set1_epi32(0x7F7FFFFE))),
                       _mm_cmpeq_epi32(mag, _mm_set1_epi32(0x00800000))));
    u128 out; _mm_storeu_si128((__m128i*)&out, _mm_andnot_si128(zero, bits)); return out;
}
#define NRZ2F(op, a, b, c) nrz2f(op, a, b, c, &nb)
#define NSDKF_FA(a, b) NRZ2F(0, a, b, ((u128){0}))
#define NSDKF_FM(a, b) NRZ2F(1, a, b, ((u128){0}))
#define NSDKF_FMA(a, b, c) NRZ2F(2, a, b, c)
#define NSDKF_FMS(a, b, c) NRZ2F(3, a, b, c)
#define NSDKF_FNMS(a, b, c) NRZ2F(4, a, b, c)
#define NSDKF_FS(a, b) NRZ2F(5, a, b, ((u128){0}))
/* Inside a region the whole region runs under NRZ2_CSR, so the SDK ops map
 * straight onto nrz2 (same arithmetic as the scoped RZ helpers, see NSDK). */
#define NSDK_FA(a, b) nrz2(0, a, b, ((u128){0}))
#define NSDK_FM(a, b) nrz2(1, a, b, ((u128){0}))
#define NSDK_FMA(a, b, c) nrz2(2, a, b, c)
#define NSDK_FMS(a, b, c) nrz2(3, a, b, c)
#define NSDK_FNMS(a, b, c) nrz2(4, a, b, c)
#define NSDK_FS(a, b) nrz2(5, a, b, ((u128){0}))
/* SDK spu_fa/fm/fma/... (default MXCSR 0x1f80 around them) through nrz in a
 * scoped RZ mode. rz_candidate_scoped == SDK arithmetic for all six ops under
 * this scope (recovery/performance/rz README; test_native_ops.c re-checks). */
#define NSDK(op, a, b, c) ({ _mm_setcsr(NRZ2_CSR); const u128 _r = nrz2((op), (a), (b), (c)); _mm_setcsr(0x1f80u); _r; })
#define nfa(a, b) NSDK(0, a, b, ((u128){0}))
#define nfm(a, b) NSDK(1, a, b, ((u128){0}))
#define nfma(a, b, c) NSDK(2, a, b, c)
#define nfms(a, b, c) NSDK(3, a, b, c)
#define nfnms(a, b, c) NSDK(4, a, b, c)
#define nfs(a, b) NSDK(5, a, b, ((u128){0}))
