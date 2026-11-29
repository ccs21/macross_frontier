"""Generate mission_native.c: native region kernels for the hot SPU mission job.

Input : recovery/performance/rz/mission_candidate.c (the lifted SPU code the JIT runs today)
Output: recovery/performance/native/mission_native.c (= input + native regions + entry stubs)

Why: the lifted code is one host function per SPU basic block. Every block keeps
all 128 SPU registers in ctx->gpr[] memory, every LS access re-checks debug
probes, and every block-to-block transfer returns to the trampoline loop
(TLS lookup + diagnostics + interrupt check, and a table lookup for computed
branches). For the hot loops (skinning, culling) that overhead dominates.

A region is a set of blocks merged into ONE host function:
  * SPU registers live in C locals (gN), loaded once at region entry and
    stored back (only the ones the region writes) at every exit;
  * LS reads/writes go straight to ctx->ls (probes are checked once at entry);
  * a direct branch to a block inside the region is a goto;
  * a computed branch whose target is inside the region is a switch + goto,
    except when the target is the current drain-call return pc (then the
    original trampoline semantics are kept by exiting);
  * any branch out of the region spills and exits with the original
    SPU_DIRECT / pc-set code, so the trampoline continues exactly as before.
Each block's statements are copied verbatim (same helpers, same float
semantics, same MXCSR handling), so results are bit-identical by
construction; FRONTIER_SPU_NATIVE=2 additionally checks this at runtime.

Eligible blocks use ctx only through ctx->gpr[], spu_ls_read128/write128,
SPU_DIRECT and a final computed branch. Anything else (channels, DMA,
host_depth, interrupts, calls) stays outside the region.

Run: python generate_mission_native.py   (deterministic; prints a summary)
     python generate_mission_native.py --src <lifted mission .c> --out <file>
       (the installer runs it this way on the source it reconstructs on the
        user's PC; native_prelude.h and native_ops.h must sit next to this file)
"""
from pathlib import Path
import re, sys

here = Path(__file__).resolve().parent
def _arg(name, default):
    return Path(sys.argv[sys.argv.index(name) + 1]) if name in sys.argv else default
SRC = _arg('--src', here.parent / 'rz' / 'mission_candidate.c')
OUT = _arg('--out', here / 'mission_native.c')
PREFIX = 'trial_mission_spu_func_'
# PC ranges of the hot loops (from claude_rip_sampler: 10000, 933C, 8EF8, 104C4,
# BBF4, 86F4, 3850, 34B0 are ~65% of mission job time). Every eligible block in
# a range joins that range's region.
REGIONS = [
    ('skin',  0x0FE00, 0x10A40),
    ('cull',  0x08400, 0x09A40),
    ('bbf4',  0x0B800, 0x0C000),
    ('r3400', 0x03400, 0x03A00),
]

src = SRC.read_text(encoding='utf-8')
FUNC_RE = re.compile(r'^void ' + PREFIX + r'([0-9A-F]{8})\(spu_context\* ctx\) \{\n(.*?)^\}\n', re.S | re.M)
funcs = {int(m.group(1), 16): m.group(2) for m in FUNC_RE.finditer(src)}

GPR = re.compile(r'ctx->gpr\[(\d+)\]')
DIRECT = re.compile(r'SPU_DIRECT\(ctx, 0x([0-9A-F]+), ' + PREFIX + r'([0-9A-F]{8})\)')
# computed branch forms produced by the lifter for "bi rN"
IND1 = re.compile(r'ctx->pc = ctx->gpr\[(\d+)\]\._u32\[0\]; g_spu_trampoline_fn = spu_indirect_branch; return;')
IND2 = re.compile(r'ctx->pc = ctx->gpr\[(\d+)\]\._u32\[0\]; _mm_setcsr\((\w+)\); return;')

def eligible(body):
    t = GPR.sub('', body)
    t = t.replace('spu_ls_read128(ctx,', '').replace('spu_ls_write128(ctx,', '')
    t = DIRECT.sub('', t)
    t = re.sub(r'ctx->pc = \._u32\[0\]; g_spu_trampoline_fn = spu_indirect_branch; return;', '', t)
    t = re.sub(r'ctx->pc = \._u32\[0\]; _mm_setcsr\(\w+\); return;', '', t)
    if re.search(r'\bctx\b', t): return False
    # the only returns allowed are the ones inside SPU_DIRECT / computed branch
    if re.search(r'\breturn\b', t): return False
    if 'g_spu_' in t or 'spu_link' in t or 'setjmp' in t: return False
    return True

regions = []
for name, lo, hi in REGIONS:
    members = sorted(pc for pc in funcs if lo <= pc < hi and eligible(funcs[pc]))
    regions.append((name, members))

ASSIGN = re.compile(r'^(\s*)g(\d+) = (.*);\s*$')
FLOATOP = re.compile(r'\b(nrz2|NSDK_\w+)\(')
SEGS = []
EXACT_FNS = []
def speculate(body):
    """Split a translated block into straight-line segments of register
    assignments (an LS write, label, branch or anything else ends a segment).
    A segment with float ops runs first with nrz2f into temporaries; if no lane
    needed the exact path, the temporaries are committed, otherwise the
    original statements run again from the untouched registers."""
    out, seg = [], []
    def flush():
        if not seg: return
        if not any(FLOATOP.search(l) for l in seg):
            out.extend(seg); seg.clear(); return
        cur, fast, n = {}, [], 0
        for l in seg:
            m = ASSIGN.match(l)
            if not m: fast.append(l); continue       # neutral line (branch hint)
            ind, reg, expr = m.groups()
            expr = re.sub(r'\bg(\d+)\b', lambda k: cur.get(k.group(1), 'g' + k.group(1)), expr)
            expr = expr.replace('nrz2(', 'NRZ2F(')
            expr = re.sub(r'\bNSDK_(\w+)\(', r'NSDKF_\1(', expr)
            t = 't%s_%d' % (reg, n); n += 1
            fast.append('%sconst u128 %s = %s;' % (ind, t, expr)); cur[reg] = t
        commit = ' '.join('g%s = %s;' % (r, t) for r, t in cur.items())
        # Per-segment miss score (heuristic only, races are harmless): a segment
        # whose fast path keeps failing runs the exact statements directly.
        k = len(SEGS); SEGS.append(len(seg))
        out.append('        if (__builtin_expect(nseg_miss[%d] < 64, 1)) { __m128i nb = _mm_setzero_si128();' % k)
        out.extend(fast)
        # exact re-run out of line, on ctx->gpr: keeps the hot loop free of calls
        regs_r = sorted({int(x) for l in seg for x in re.findall(r'\bg(\d+)\b', l)})
        regs_w = sorted({int(ASSIGN.match(l).group(2)) for l in seg if ASSIGN.match(l)})
        fn = ['static __attribute__((noinline, cold)) void nexact_%d(spu_context* ctx) {' % k,
              '    uint8_t* const ls = ctx->ls;']
        fn += [re.sub(r'\bg(\d+)\b', r'ctx->gpr[\1]', l) for l in seg]
        fn.append('}')
        EXACT_FNS.append('\n'.join(fn) + '\n')
        call = ('%s nexact_%d(ctx); %s' % (' '.join('ctx->gpr[%d] = g%d;' % (r, r) for r in regs_r), k,
                                          ' '.join('g%d = ctx->gpr[%d];' % (r, r) for r in regs_w)))
        out.append('          if (__builtin_expect(_mm_testz_si128(nb, nb), 1)) { %s if (nseg_miss[%d]) nseg_miss[%d]--; } else { nseg_miss[%d] += 8; NSEG_MISS_COUNT(%d); %s }'
                   % (commit, k, k, k, k, call))
        out.append('        } else { NSEG_SLOW_COUNT(%d); %s if (++nseg_retry[%d] == 0) nseg_miss[%d] = 0; }' % (k, call, k, k))
        seg.clear()
    lastdef = {}
    for l in body.split('\n'):
        m = ASSIGN.match(l)
        risky = False
        if m and FLOATOP.search(l):
            # a float op fed by a mask (compare / logic result) sees exponent-255
            # lanes routinely (SPU code multiplies by all-ones masks): keep it out
            # of the speculative segments, it takes the exact path in place
            args = re.findall(r'\bg(\d+)\b', m.group(3))
            risky = any(lastdef.get(a) in RISKY_DEFS for a in args)
        if m:
            d = re.match(r'(\w+)\(', m.group(3))
            lastdef[m.group(2)] = d.group(1) if d else None
        if (m and 'nls_write128' not in l and not risky) or l.strip() == '/* branch hint (ignored) */;':
            seg.append(l)
        else:
            flush(); out.append(l)
    flush()
    return '\n'.join(out)
RISKY_DEFS = {'spu_and', 'spu_or', 'spu_xor', 'spu_andc', 'spu_orc', 'spu_nor', 'spu_nand', 'spu_selb',
              'spu_fcgt', 'spu_fcmgt', 'spu_fceq', 'spu_fcmeq', 'spu_cgt', 'spu_clgt', 'spu_ceq',
              'spu_cgti', 'spu_clgti', 'spu_ceqi', 'spu_ceqh', 'spu_ceqb', 'spu_fsm', 'spu_fsmb', 'spu_fsmh',
              'spu_fsmbi', 'spu_andi', 'spu_xori', 'spu_andbi', 'spu_orbi', 'spu_xorbi'}
RISKY_DEFS |= {'n' + d[4:] for d in RISKY_DEFS}   # the same ops after the SIMD renaming

def written(body):
    return set(int(n) for n in re.findall(r'ctx->gpr\[(\d+)\](?:\._\w+\[\d+\])?\s*=(?!=)', body))

out = []
stub_for = {}
for name, members in regions:
    mset = set(members)
    used = set(); wr = set()
    for pc in members:
        used |= set(int(n) for n in GPR.findall(funcs[pc])); wr |= written(funcs[pc])
    used = sorted(used); wr = sorted(wr)
    spill = ' '.join('ctx->gpr[%d] = g%d;' % (r, r) for r in wr)
    blocks = []
    exits = 0
    for pc in members:
        b = funcs[pc]
        b = re.sub(r'\bloc_([0-9A-F]+)\b', lambda m: 'R%05X_loc_%s' % (pc, m.group(1)), b)
        def direct(m):
            global exits
            tgt = int(m.group(2), 16)
            if tgt in mset: return 'goto B_%05X' % tgt
            exits += 1
            return '{ NSPILL(); SPU_DIRECT(ctx, 0x%s, %s%s); }' % (m.group(1), PREFIX, m.group(2))
        b = DIRECT.sub(direct, b)
        def ind(m, keep_tramp, csr=None):
            r = m.group(1)
            pre = '_mm_setcsr(%s); ' % csr if csr else ''
            cases = ' '.join('case 0x%05X: goto B_%05X;' % (t, t) for t in members)
            tail = ' g_spu_trampoline_fn = spu_indirect_branch;' if keep_tramp else ''
            return ('{ const uint32_t _t = g%s._u32[0]; %sif ((_t & SPU_LS_MASK) != (ctx->drain_ret_pc & SPU_LS_MASK)) '
                    'switch (_t & SPU_LS_MASK) { %s default: break; } NSPILL(); ctx->pc = _t;%s return; }'
                    % (r, pre, cases, tail))
        b = IND1.sub(lambda m: ind(m, True), b)
        b = IND2.sub(lambda m: ind(m, False, m.group(2)), b)
        b = GPR.sub(lambda m: 'g' + m.group(1), b)
        b = b.replace('spu_ls_read128(ctx,', 'nls_read128(ls,').replace('spu_ls_write128(ctx,', 'nls_write128(ls,')
        # faster bit-identical helpers (native_ops.h, test_native_ops.c)
        b = b.replace('rz_candidate_scoped(', 'nrz2(').replace('spu_shufb(', 'nshufb(')
        for h in ('cntb', 'cwd', 'shlqbii', 'rotqbii', 'csflt', 'cuflt', 'fi',   # SIMD forms of scalar SDK loops
                  'a', 'sf', 'and', 'andc', 'or', 'orc', 'xor', 'nor', 'nand', 'ceq', 'cgt', 'clgt', 'ceqh',
                  'clgth', 'shl', 'rotm', 'mpyu', 'cg', 'selb', 'addx', 'ai', 'sfi', 'andi', 'xori', 'andbi',
                  'ceqi', 'cgti', 'clgti', 'shli', 'rotmi', 'rotmai', 'roti', 'mpyui'):
            b = b.replace(' spu_%s(' % h, ' n%s(' % h)
        scoped = '_mm_setcsr(0x7f80u)' in b
        if scoped: assert not re.search(r'(?<![A-Za-z0-9_])spu_(fa|fm|fs|fma|fms|fnms)\(', b), 'SDK float op inside an RZ scope'
        # The whole region runs under NRZ2_CSR (set at entry, entry value restored
        # by NSPILL at every exit), so the blocks' own scope switches are no-ops:
        # every float op in a region is nrz2, and all other helpers are integer code.
        b = b.replace('_mm_setcsr(0x7f80u)', '(void)0')
        b = re.sub(r'_mm_setcsr\((saved|outer_mxcsr)\)', '(void)0', b)
        assert '_mm_setcsr' not in b
        b = re.sub(r'const unsigned (saved|outer_mxcsr)=_mm_getcsr\(\);', '', b)
        for op in ('fa', 'fm', 'fs', 'fma', 'fms', 'fnms'):
            b = re.sub(r"(?<![A-Za-z0-9_])spu_%s\(" % op, "NSDK_%s(" % op.upper(), b)
        b = speculate(b)
        blocks.append('B_%05X: {\n%s    NSPILL(); return; /* fell off the block: same as the original return */\n}\n' % (pc, b))
    entry = ' '.join('case 0x%05X: goto B_%05X;' % (t, t) for t in members)
    out.append('/* ---- region %s: %d blocks, %d registers (%d written) ---- */\n' % (name, len(members), len(used), len(wr)))
    out.append('static __attribute__((noinline)) void native_region_%s(spu_context* ctx, uint32_t entry) {\n' % name)
    out.append('    uint8_t* const __restrict ls = ctx->ls;\n')
    out.append('    const unsigned nentry_csr = _mm_getcsr(); _mm_setcsr(NRZ2_CSR);\n')
    out.append('    u128 ' + ', '.join('g%d = ctx->gpr[%d]' % (r, r) for r in used) + ';\n')
    out.append('#define NSPILL() do { %s _mm_setcsr(nentry_csr); } while (0)\n' % spill)
    out.append('    switch (entry) { %s default: break; }\n    return; /* unreachable: stubs pass member pcs only */\n' % entry)
    out.append(''.join(blocks))
    out.append('#undef NSPILL\n}\n')
    for pc in members: stub_for[pc] = name
    print('region %-6s blocks=%3d regs=%3d written=%3d exits=%d' % (name, len(members), len(used), len(wr), exits))

# reference copies of the member blocks for FRONTIER_SPU_NATIVE=2 (verify)
refs = []
for name, members in regions:
    for pc in members:
        refs.append('static void nref_%05X(spu_context* ctx) {\n%s}\n' % (pc, funcs[pc]))
reftab = []
for name, members in regions:
    reftab.append('static const native_ref_entry nreftab_%s[] = { %s { 0, 0 } };\n'
                  % (name, ' '.join('{ 0x%05X, nref_%05X },' % (pc, pc) for pc in members)))

prelude = (Path(here / 'native_prelude.h').read_text(encoding='utf-8'))
# self-contained output (the installer compiles one file): inline native_ops.h
prelude = prelude.replace('#include "native_ops.h"\n',
                          (here / 'native_ops.h').read_text(encoding='utf-8').replace('#pragma once\n', '') + '\n')
def add_stub(m):
    pc = int(m.group(1), 16)
    head = m.group(0)
    if pc not in stub_for: return head
    return head + '    FRONTIER_NATIVE_STUB(%s, 0x%05X);\n' % (stub_for[pc], pc)

body = re.sub(r'^void ' + PREFIX + r'([0-9A-F]{8})\(spu_context\* ctx\) \{\n', add_stub, src, flags=re.M)
# region code must precede the stubs that call it: forward declarations first
decls = ''.join('static void native_region_%s(spu_context* ctx, uint32_t entry);\n'
                'static int native_verify_%s(spu_context* ctx, uint32_t entry);\n' % (n, n) for n, _ in regions)
marker = '#include "spu_helpers.h"\n'
assert marker in body
body = body.replace(marker, marker + prelude + decls, 1)
verifiers = ''.join('static int native_verify_%s(spu_context* ctx, uint32_t entry) '
                    '{ return native_verify_run(ctx, entry, native_region_%s, nreftab_%s, "%s"); }\n'
                    % (n, n, n, n) for n, _ in regions)
OUT.write_text('/* GENERATED by generate_mission_native.py from rz/mission_candidate.c -- do not edit. */\n'
               + body + '\n/* ===== native regions ===== */\n'
               # exits and reference copies leave through the trampoline: no musttail
               # across signatures, and a reference step must stop after one block
               + '#undef SPU_DIRECT\n#define SPU_DIRECT(c,a,f) do { (c)->pc=(a); g_spu_trampoline_fn=(f); return; } while(0)\n'
               + 'static unsigned char nseg_miss[%d], nseg_retry[%d];\n#ifndef NSEG_MISS_COUNT\n#define NSEG_MISS_COUNT(k) ((void)0)\n#define NSEG_SLOW_COUNT(k) ((void)0)\n#endif\n'
                 % (max(1, len(SEGS)), max(1, len(SEGS)))
               + ''.join(EXACT_FNS)
               + '#define NATIVE_REGION_LIST(X) ' + ' '.join('X(%s)' % n for n, _ in regions) + '\n'
               + ''.join(out) + ''.join(refs) + ''.join(reftab) + verifiers, encoding='utf-8')
print('wrote', OUT, OUT.stat().st_size, 'bytes; stubs', len(stub_for))
