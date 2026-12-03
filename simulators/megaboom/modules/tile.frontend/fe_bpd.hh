// BOOM v3 BranchPredictor (nBanks = 1): uBTB -> BIM -> BTB -> TAGE -> Loop.
#pragma once
#include "fe_common.hh"
#include "kernel/copy.hh"
#include <immintrin.h>
#include "kernel/sect_prof.hh"

namespace fe {

// The per-bank component layouts below (meta packing, 4-bit way masks) are written for bankWidth 4.
static_assert(BW == 4, "predictor bank components assume bankWidth == 4");
constexpr int BTB_TAGW = IDXW - 7;   // BTB: 128 sets
constexpr u32 BTB_TAGM = (1u << BTB_TAGW) - 1;

struct Pred { bool taken = 0, is_br = 0, is_jal = 0, pv = 0; u32 pad_ = 0; u64 pc = 0; };   // padding-free (snapshot regions)
static_assert(sizeof(Pred) == 16, "Pred layout");

struct BpdUpdate {
    bool valid = 0, is_mispredict = 0, is_repair = 0;
    u32 btb_mispredicts = 0;
    u64 pc = 0;
    u32 br_mask = 0;
    bool cfi_idx_valid = 0;
    u32 cfi_idx = 0;
    bool cfi_taken = 0, cfi_mispredicted = 0, cfi_is_br = 0, cfi_is_jal = 0;
    u64 ghist = 0, target = 0;
    U128 meta;
    bool is_commit() const { return !(is_mispredict || is_repair || btb_mispredicts != 0); }
};

static inline u32 bim_write(u32 v, bool taken) {
    if (v == 3 && taken) return 3;
    if (v == 0 && !taken) return 0;
    return (taken ? v + 1 : v - 1) & 3;
}
static inline u32 fold4(u64 x) { x ^= x >> 32; x ^= x >> 16; x ^= x >> 8; x ^= x >> 4; return (u32)(x & 0xF); }
static inline u32 rot4(u32 f, int r) { r &= 3; return r ? (((f << r) | (f >> (4 - r))) & 0xF) : f; }
static inline u32 parity64(u64 x) { return (u32)(__builtin_popcountll(x) & 1); }

static inline u32 match16(const u64* t, u64 k) {
#if defined(__AVX512F__)
    __m512i kk = _mm512_set1_epi64((long long)k);
    return (u32)_mm512_cmpeq_epi64_mask(_mm512_load_si512((const void*)t), kk)
         | ((u32)_mm512_cmpeq_epi64_mask(_mm512_load_si512((const void*)(t + 8)), kk) << 8);
#elif defined(__AVX2__)
    __m256i kk = _mm256_set1_epi64x((long long)k);
    u32 r = 0;
    for (int c = 0; c < 4; c++)
        r |= (u32)_mm256_movemask_pd(_mm256_castsi256_pd(_mm256_cmpeq_epi64(_mm256_load_si256((const __m256i*)(t + 4 * c)), kk))) << (4 * c);
    return r;
#else
    u32 r = 0;
    for (int i = 0; i < 16; i++) r |= (u32)(t[i] == k) << i;
    return r;
#endif
}

// ---------------------------------------------------------------- uBTB
struct UBTB {
    // stored [w][way] so the 16-way tag match of one slot is contiguous
    // Layout: pipeline registers first (a contiguous, padding-free region the BPD stall fast path snapshots and
    // restores, see BPD::latch), then the comb outputs, then the tables.  Same in BIM, BTB, TageTable, LoopCol, BPDBank.
    Pred f2[4], f3[4];
    u32 meta_r1 = 0, meta_r2 = 0;
    // comb
    Pred f1[4];
    u32 s1_meta = 0;
    // tables
    alignas(64) u64 m_tag[4][16]; bool m_isbr[4][16]; u32 m_ctr[4][16];
    u32 off[4][16];
    u32 tagfold = 0;   // XOR-fold contribution of all tags (alloc_way)
    void init() { memset(this, 0, sizeof(*this)); }
    static u32 contrib(int way, int w, u64 tag) { return rot4(fold4(tag), (IDXW + IDXW * (way * BW + w)) & 3); }
    void comb(bool s1_valid, u64 s1_idx, u64 s1_pc) {
        u32 hits = 0, oh_or = 0;
        for (int w = 0; w < 4; w++) {
            u32 oh = match16(m_tag[w], s1_idx);
            int hw = oh ? __builtin_ctz(oh) : 15;
            bool hit = oh != 0;
            oh_or |= oh;
            if (hit) hits |= 1u << w;
            Pred& p = f1[w];
            p.pv = s1_valid && hit;
            p.pc = (s1_pc + 2 * w + sext(off[w][hw], 13)) & M40;
            p.is_br = p.pv && m_isbr[w][hw];
            p.is_jal = p.pv && !m_isbr[w][hw];
            p.taken = !m_isbr[w][hw] || ((m_ctr[w][hw] >> 1) & 1);
        }
        u32 ww;
        if (hits) ww = (oh_or & 0x7FFF) ? __builtin_ctz(oh_or & 0x7FFF) : 15;
        else ww = tagfold ^ fold4(s1_idx);
        s1_meta = (hits << 4) | ww;
    }
    void set_tag(int way, int w, u64 t) {
        tagfold ^= contrib(way, w, m_tag[w][way]) ^ contrib(way, w, t);
        m_tag[w][way] = t;
    }
    void latch(bool reset, const BpdUpdate& u, u64 u_idx) {
        for (int w = 0; w < 4; w++) { f3[w] = f2[w]; f2[w] = f1[w]; }
        meta_r2 = meta_r1; meta_r1 = s1_meta;
        if (u.valid) {   // every table write below requires u.valid
        u64 m = u.meta.slice(8, 8);
        u32 wway = m & 0xF;
        bool commit = u.is_commit();
        if (u.cfi_taken && u.cfi_idx_valid && commit)
            off[u.cfi_idx][wway] = (u32)((u.target - (u.pc + (u.cfi_idx << 1))) & 0x1FFF);
        for (int w = 0; w < 4; w++) {
            if (commit && (((u.br_mask >> w) & 1) || (u.cfi_idx == (u32)w && u.cfi_taken && u.cfi_idx_valid))) {
                bool was_taken = u.cfi_idx == (u32)w && u.cfi_idx_valid && (u.cfi_taken || u.cfi_is_jal);
                bool hit = (m >> (4 + w)) & 1;
                u32 oc = m_ctr[w][wway];
                m_isbr[w][wway] = (u.br_mask >> w) & 1;
                set_tag(wway, w, u_idx);
                m_ctr[w][wway] = !hit ? (was_taken ? 3 : 0) : bim_write(oc, was_taken);
            }
        }
        }
        if (reset) { memset(m_isbr, 0, sizeof m_isbr); memset(m_tag, 0, sizeof m_tag); memset(m_ctr, 0, sizeof m_ctr); tagfold = 0; }
    }
};

// ---------------------------------------------------------------- BIM
struct BIM {
    // pipeline registers (snapshot region, see UBTB)
    RdPort rd;
    u32 s2_rdata[4];
    bool f3_taken_r[4];
    u32 f3_meta_r;
    // comb
    bool f2_taken[4];
    // reset sequencer and tables
    bool doing_reset; uint8_t pad_[3]; u32 reset_idx;
    uint8_t data[2048];   // 4 ways x 2-bit counters per row (way w at bits 2w+1:2w)
    u32 wb_idx[2]; u32 wb[2][4]; u32 wb_enq;
    void init() { memset(this, 0, sizeof(*this)); }
    void comb(bool s2_valid) {
        for (int w = 0; w < 4; w++) f2_taken[w] = s2_valid && ((s2_rdata[w] >> 1) & 1) && !doing_reset;
    }
    void latch(bool reset, bool s0_valid, u64 s0_idx, const BpdUpdate& u, u64 u_idx) {
        // registered read data
        u32 nr[4];
        { u32 row = rd.on() ? data[rd.addr_d] : 0; for (int w = 0; w < 4; w++) nr[w] = (row >> (2 * w)) & 3; }
        u32 meta = 0;
        for (int w = 0; w < 4; w++) meta |= (s2_rdata[w] & 3) << (2 * w);
        for (int w = 0; w < 4; w++) f3_taken_r[w] = f2_taken[w];
        f3_meta_r = meta;
        // update (a table / write-buffer write requires u.valid or the reset sequencer)
        if (u.valid || doing_reset) {
        u32 ui = (u32)(u_idx & 2047);
        bool h0 = !doing_reset && wb_idx[0] == ui;
        bool h1 = !doing_reset && wb_idx[1] == ui;
        bool hit = h0 || h1;
        int hidx = h0 ? 0 : 1;
        u32 wdata[4], wmask = 0;
        u64 um = u.meta.lo;
        for (int w = 0; w < 4; w++) {
            bool sel = u.cfi_idx == (u32)w;
            bool wm = ((u.br_mask >> w) & 1) || (u.cfi_idx_valid && sel);
            bool was_taken = u.cfi_idx_valid && sel && ((u.cfi_is_br && ((u.br_mask >> w) & 1) && u.cfi_taken) || u.cfi_is_jal);
            u32 old = hit ? wb[hidx][w] : (u32)((um >> (2 * w)) & 3);
            wdata[w] = bim_write(old, was_taken);
            if (wm) wmask |= 1u << w;
        }
        bool commit = u.valid && u.is_commit();
        if (doing_reset || commit) {
            u32 a = doing_reset ? reset_idx : ui;
            if (doing_reset) data[a] = 0xAA;
            else {
                u32 row = data[a];
                for (int w = 0; w < 4; w++)
                    if ((wmask >> w) & 1) row = (row & ~(3u << (2 * w))) | ((wdata[w] & 3) << (2 * w));
                data[a] = (uint8_t)row;
            }
        }
        if (wmask && commit) {
            if (hit) { for (int w = 0; w < 4; w++) wb[hidx][w] = wdata[w]; }
            else { for (int w = 0; w < 4; w++) wb[wb_enq][w] = wdata[w]; wb_idx[wb_enq] = ui; wb_enq ^= 1; }
        }
        }
        // read
        rd.read(s0_valid, (u32)(s0_idx & 2047));
        for (int w = 0; w < 4; w++) s2_rdata[w] = nr[w];
        // reset regs
        bool nd = doing_reset; u32 nri = (reset_idx + (doing_reset ? 1 : 0)) & 2047;
        if (reset_idx == 2047) nd = false;
        doing_reset = nd; reset_idx = nri;
        if (reset) { doing_reset = true; reset_idx = 0; wb_enq = 0; }
    }
};

// ---------------------------------------------------------------- BTB
struct BTB {
    // pipeline registers (snapshot region, see UBTB)
    RdPort rd;
    bool hit_r[4], rv_r[4], isbr_r[4], isjal_r[4]; u64 rpc_r[4];
    bool hit_rr[4], isjal_rr[4], f3pv[4], f3isbr[4], f3isjal[4]; uint8_t pad_[4]; u64 f3pc[4];
    u32 meta_r1, meta_r2;
    // comb
    bool s1_hits[4], s1_rv[4], s1_isbr[4], s1_isjal[4]; u64 s1_rpc[4];
    u32 s1_ww;
    // reset sequencer and tables
    bool doing_reset; uint8_t pad2_[3]; u32 reset_idx;
    u32 meta[2][128][4];   // {is_br[BTB_TAGW], tag[BTB_TAGW-1:0]}
    uint16_t btb[2][128][4]; // {offset[13:1], extended[0]}
    u64 ebtb[128];
    void init() { memset(this, 0, sizeof(*this)); }
    void comb_s1(bool s1_valid, u64 s1_idx, u64 s1_pc) {
        u32 tag = (u32)(s1_idx >> 7) & BTB_TAGM;
        u32 a = rd.addr_d; bool en = rd.on();
        u32 par = parity64(tag);
        bool any = false, any0 = false;
        for (int w = 0; w < 4; w++) {
            u32 m0 = en ? meta[0][a][w] : 0, m1 = en ? meta[1][a][w] : 0;
            bool h0 = (m0 & BTB_TAGM) == tag, h1 = (m1 & BTB_TAGM) == tag;
            par ^= parity64(m0 & BTB_TAGM) ^ parity64(m1 & BTB_TAGM);
            s1_hits[w] = h0 || h1;
            any |= s1_hits[w]; any0 |= h0;
            int hw = h0 ? 0 : 1;
            u32 mm = hw ? m1 : m0;
            u32 bb = en ? btb[hw][a][w] : 0;
            s1_rv[w] = !doing_reset && s1_valid && s1_hits[w];
            s1_rpc[w] = (bb & 1) ? (en ? ebtb[a] : 0) : ((s1_pc + 2 * w + sext(bb >> 1, 13)) & M40);
            bool isbr = (mm >> BTB_TAGW) & 1;
            s1_isbr[w] = !doing_reset && s1_rv[w] && isbr;
            s1_isjal[w] = !doing_reset && s1_rv[w] && !isbr;
        }
        s1_ww = any ? (any0 ? 0 : 1) : par;
    }
    // f2 output: the input prediction patched with the registered BTB read of lane w
    void patch_f2(int w, Pred& q) const {
        if (hit_r[w]) { q.pv = rv_r[w]; q.pc = rpc_r[w]; q.is_br = isbr_r[w]; q.is_jal = isjal_r[w]; if (isjal_r[w]) q.taken = true; }
    }
    void f3(Pred* p) const {
        for (int w = 0; w < 4; w++)
            if (hit_rr[w]) { p[w].pv = f3pv[w]; p[w].pc = f3pc[w]; p[w].is_br = f3isbr[w]; p[w].is_jal = f3isjal[w]; if (isjal_rr[w]) p[w].taken = true; }
    }
    void latch(bool reset, bool s0_valid, u64 s0_idx, const BpdUpdate& u, u64 u_idx, const Pred* f2o) {   // f2o: the bank's f2 output
        for (int w = 0; w < 4; w++) {
            hit_rr[w] = hit_r[w]; isjal_rr[w] = isjal_r[w];
            f3pv[w] = f2o[w].pv; f3pc[w] = f2o[w].pc; f3isbr[w] = f2o[w].is_br; f3isjal[w] = f2o[w].is_jal;
            hit_r[w] = s1_hits[w]; rv_r[w] = s1_rv[w]; rpc_r[w] = s1_rpc[w]; isbr_r[w] = s1_isbr[w]; isjal_r[w] = s1_isjal[w];
        }
        meta_r2 = meta_r1; meta_r1 = s1_ww;
        // update (both write masks are zero without u.valid; the reset write needs only reset_idx)
        if (u.valid || doing_reset) {
        u32 wway = (u32)u.meta.slice(16, 1);
        bool commit = u.is_commit();
        int64_t a = (int64_t)sext(u.target & M40, 40);
        int64_t b = (int64_t)sext((u.pc + (u.cfi_idx << 1)) & M40, 40);
        int64_t nov = a - b;
        bool ext = nov > 4095 || nov < -4096;
        uint16_t wbtb = (uint16_t)((((u64)nov & 0x1FFF) << 1) | (ext ? 1 : 0));
        u32 wbtb_mask = (u.cfi_idx_valid && u.valid && u.cfi_taken && commit) ? (1u << u.cfi_idx) : 0;
        u32 wmeta_mask = (wbtb_mask | u.br_mask) & (((u.valid && commit) ? 0xF : 0) | (u.valid ? u.btb_mispredicts : 0));
        u32 ui = (u32)(u_idx & 127);
        u32 utag = (u32)(u_idx >> 7) & BTB_TAGM;
        for (int way = 0; way < 2; way++) {
            if (doing_reset || wway == (u32)way) {
                u32 ad = doing_reset ? reset_idx : ui;
                for (int w = 0; w < 4; w++) {
                    if (doing_reset || ((wbtb_mask >> w) & 1)) btb[way][ad][w] = doing_reset ? 0 : wbtb;
                    if (doing_reset || ((wmeta_mask >> w) & 1)) {
                        u32 md = (((u.br_mask >> w) & 1) << BTB_TAGW) | (((u.btb_mispredicts >> w) & 1) ? 0 : utag);
                        meta[way][ad][w] = doing_reset ? 0 : md;
                    }
                }
            }
        }
        if (wbtb_mask && ext) ebtb[ui] = u.target & M40;
        }
        rd.read(s0_valid, (u32)(s0_idx & 127));
        bool nd = doing_reset; u32 nri = (reset_idx + (doing_reset ? 1 : 0)) & 127;
        if (reset_idx == 127) nd = false;
        doing_reset = nd; reset_idx = nri;
        if (reset) { doing_reset = true; reset_idx = 0; }
    }
};

// ---------------------------------------------------------------- TAGE
// Registered update controls shared by all tables (identical per table in the RTL);
// the per-table part is reduced to 4-bit way masks.
struct TageShared {
    u32 oldctr[4], newu[4];
    u32 taken_sel;     // ways w with cfi_idx_valid && cfi_idx == w && cfi_taken
    bool cfi_taken;
    u64 pc, hist;
};
struct TageTable {
    // pipeline registers (snapshot region, see UBTB)
    RdPort rd;
    u32 s2_tag;
    // f3 response (packed): hit mask, u hi/lo bit masks, ctr 3 bits per way
    u32 f3hit, f3uhi, f3ulo, f3ctr;
    // free-running counter (advanced explicitly by the fast path)
    u32 clear_u_ctr;
    // write buffers, registered update masks (bit w = way w), geometry, reset sequencer, tables
    u32 wb_tag[2], wb_idx[2], wb[2][4]; u32 wb_enq;
    u32 up_m, up_alloc, up_um, up_zero;
    int nRows, logRows, tagSz, histLen;
    bool doing_reset; uint8_t pad_[3]; u32 reset_idx;
    // table entry: valid[tagSz+3], tag[tagSz+2:3], ctr[2:0]
    alignas(8) uint16_t tbl[256][4];   // entries are tagSz+4 <= 13 bits
    uint8_t hi[256], lo[256];
    void init(int n, int t, int h) {
        memset(this, 0, sizeof(*this));
        nRows = n; logRows = n == 256 ? 8 : 7; tagSz = t; histLen = h;
    }
    u32 ctr(int w) const { return (f3ctr >> (3 * w)) & 7; }
    u32 u(int w) const { return (((f3uhi >> w) & 1) << 1) | ((f3ulo >> w) & 1); }
    // XOR-fold of the low HL history bits in L-bit chunks, as a log-depth tree (XOR is associative and commutative, so
    // folding chunk i with chunk i+k for all i and halving the chunk count each step gives the same result as the serial
    // chunk loop; checked against it on 20M random histories for every (L, HL) used here)
    template <int L, int HL> static inline u32 foldC(u64 hist) {
        u64 x = HL >= 64 ? hist : (hist & ((1ull << (HL < 64 ? HL : 0)) - 1));
        constexpr int N0 = (HL + L - 1) / L;
        int n = N0;
#pragma GCC unroll 8
        while (n > 1) { const int k = (n + 1) / 2; const int sft = k * L; x = (x ^ (x >> sft)) & (sft >= 64 ? ~0ull : ((1ull << sft) - 1)); n = k; }
        return (u32)(x & ((1u << L) - 1));
    }
    template <int LR, int TS, int HL> static inline void hashC(u64 pc, u64 hist, u32& idx, u32& tag) {
        u64 ui = pc >> LG_FETCH;
        idx = (u32)((ui ^ foldC<LR, HL>(hist)) & ((1u << LR) - 1));
        tag = (u32)(((ui >> LR) ^ foldC<TS, HL>(hist)) & ((1u << TS) - 1));
    }
    static u32 inc_ctr(u32 c, bool t) { return !t ? (c == 0 ? 0 : c - 1) : (c == 7 ? 7 : c + 1); }
    template <int LR, int TS, int HL> void latchT(bool reset, bool s1_valid, u64 s1_pc, u64 f1_ghist, const TageShared& sh) {
        constexpr int NR = 1 << LR;
        // s2 -> f3 resp
        {
            u32 a = rd.addr_d;
            u32 hm = 0, cs = 0, uh = 0, ul = 0;
            if (rd.on()) {
#if defined(__BMI2__)
                // SWAR over the 4 16-bit entries of the row: lane (valid,tag) == key  <=>  x == 0
                constexpr u64 L1 = 0x0001000100010001ull;
                const u64 key = (u64)((1u << TS) | s2_tag) * L1;
                u64 row; memcpy(&row, tbl[a], 8);
                u64 x = ((row >> 3) & ((u64)((2u << TS) - 1) * L1)) ^ key;   // < 2^(TS+1) per lane, no cross-lane bits
                u64 nz = x + 0x7FFFull * L1;                                  // bit 15 of a lane set iff lane != 0
                hm = ~(u32)_pext_u64(nz, 0x8000ull * L1) & 0xF;
                cs = (u32)_pext_u64(row, 7ull * L1);
#else
                const u32 key = (1u << TS) | s2_tag;
                for (int w = 0; w < 4; w++) {
                    u32 e = tbl[a][w];
                    hm |= (u32)(((e >> 3) & ((2u << TS) - 1)) == key) << w;
                    cs |= (e & 7) << (3 * w);
                }
#endif
                uh = hi[a] & 0xF; ul = lo[a] & 0xF;
            }
            f3hit = doing_reset ? 0 : hm; f3ctr = cs; f3uhi = uh; f3ulo = ul;
        }
        u32 s1_idx, s1_tag; hashC<LR, TS, HL>(s1_pc, f1_ghist, s1_idx, s1_tag);
        // clear u
        constexpr u32 cw = 11 + LR + 1;
        bool doing_clear_u = (clear_u_ctr & 2047) == 0;
        bool clr_hi = doing_clear_u && ((clear_u_ctr >> (11 + LR)) & 1);
        bool clr_lo = doing_clear_u && !((clear_u_ctr >> (11 + LR)) & 1);
        u32 clr_idx = (clear_u_ctr >> 11) & (u32)(NR - 1);
        if (doing_reset || up_m || up_um || doing_clear_u) {
            u32 uidx, utag; hashC<LR, TS, HL>(sh.pc, sh.hist, uidx, utag);
            bool h0 = !doing_reset && wb_tag[0] == utag && wb_idx[0] == uidx;
            bool h1 = !doing_reset && wb_tag[1] == utag && wb_idx[1] == uidx;
            bool whit = h0 || h1; int hidx = h0 ? 0 : 1;
            u32 wctr[4];
            for (int w = 0; w < 4; w++) {
                bool al = (up_alloc >> w) & 1;
                bool tk = al ? sh.cfi_taken : ((sh.taken_sel >> w) & 1);
                wctr[w] = al ? (tk ? 4 : 3) : inc_ctr(whit ? wb[hidx][w] : sh.oldctr[w], tk);
            }
            // table write
            {
                u32 ad = doing_reset ? reset_idx : uidx;
                for (int w = 0; w < 4; w++)
                    if (doing_reset || ((up_m >> w) & 1)) tbl[ad][w] = (uint16_t)(doing_reset ? 0 : ((1u << (TS + 3)) | (utag << 3) | wctr[w]));
            }
            u32 uhv = 0, ulv = 0;
            for (int w = 0; w < 4; w++) { u32 uv = ((up_zero >> w) & 1) ? 0 : sh.newu[w]; uhv |= ((uv >> 1) & 1) << w; ulv |= (uv & 1) << w; }
            {
                u32 ad = doing_reset ? reset_idx : (clr_hi ? clr_idx : uidx);
                if (doing_reset || clr_hi) hi[ad] &= 0xF0;
                else hi[ad] = (uint8_t)((hi[ad] & ~up_um) | (uhv & up_um));
            }
            {
                u32 ad = doing_reset ? reset_idx : (clr_lo ? clr_idx : uidx);
                if (doing_reset || clr_lo) lo[ad] &= 0xF0;
                else lo[ad] = (uint8_t)((lo[ad] & ~up_um) | (ulv & up_um));
            }
            if (up_m) {
                if (whit) { for (int w = 0; w < 4; w++) wb[hidx][w] = wctr[w]; }
                else { for (int w = 0; w < 4; w++) wb[wb_enq][w] = wctr[w]; wb_tag[wb_enq] = utag; wb_idx[wb_enq] = uidx; wb_enq ^= 1; }
            }
        }
        clear_u_ctr = doing_reset ? 1 : ((clear_u_ctr + 1) & ((1u << cw) - 1));
        s2_tag = s1_tag;
        rd.read(s1_valid, s1_idx);
        bool nd = doing_reset; u32 nri = (reset_idx + (doing_reset ? 1 : 0)) & (u32)(NR - 1);
        if (reset_idx == (u32)(NR - 1)) nd = false;
        doing_reset = nd; reset_idx = nri;
        if (reset) { doing_reset = true; reset_idx = 0; clear_u_ctr = 0; wb_enq = 0; }
    }
};

struct TAGE {
    TageTable t[6];
    TageShared sh;
    LFSR<6, 6, 5> lfsr;   // the RTL has one per way; all four are reset and stepped identically
    // comb
    bool taken[4];
    u64 f3_meta = 0;
    void init() {
        static const int P[6][3] = {{128, 7, 2}, {128, 7, 4}, {256, 8, 8}, {256, 8, 16}, {128, 9, 32}, {128, 9, 64}};
        for (int i = 0; i < 6; i++) t[i].init(P[i][0], P[i][1], P[i][2]);
        memset(&sh, 0, sizeof sh);
        lfsr.s = 0;
    }
    void comb(const bool* in_taken) {
        u64 m = 0;
        // per-table 4-bit way masks packed as 4 bits per table (table i at bits 4i..4i+3); per-way 6-bit table masks are
        // then one pext each (bits w, w+4, ..., w+20)
        u32 H = 0, Fm = 0;
        for (int i = 0; i < 6; i++) { H |= (t[i].f3hit & 0xF) << (4 * i); Fm |= (~(t[i].f3hit | t[i].f3uhi | t[i].f3ulo) & 0xF) << (4 * i); }
        for (int w = 0; w < 4; w++) {
#if defined(__BMI2__)
            const u32 hits = (u32)_pext_u32(H, 0x111111u << w), slots0 = (u32)_pext_u32(Fm, 0x111111u << w);
#else
            u32 hits = 0, slots0 = 0;
            for (int i = 0; i < 6; i++) { hits |= ((H >> (4 * i + w)) & 1) << i; slots0 |= ((Fm >> (4 * i + w)) & 1) << i; }
#endif
            u32 slots = slots0;
            bool in = in_taken[w];
            bool tk = in, final_alt = in, provided = hits != 0;
            u32 provider = 0;
            if (provided) {
                provider = 31 - __builtin_clz(hits);
                u32 rest = hits & ~(1u << provider);
                bool alt = rest ? ((t[31 - __builtin_clz(rest)].ctr(w) >> 2) & 1) : in;
                u32 c = t[provider].ctr(w);
                tk = (c == 3 || c == 4) ? alt : ((c >> 2) & 1);
                final_alt = alt;
                slots &= ~((2u << provider) - 1) & 0x3F;
            }
            taken[w] = tk;
            u64 pu = t[provider].u(w), pc_ = t[provider].ctr(w);
            u32 ms = slots & lfsr.s;
            auto penc = [](u32 v) -> u32 { v &= 0x3F; return v ? (u32)__builtin_ctz(v) : 7u; };   // lowest set bit of 0..5, else 7
            u32 masked = penc(ms);
            u32 first = penc(slots);
            u32 ae = ((slots >> masked) & 1) ? masked : first;
            u64 alloc = ((slots != 0) ? 8 : 0) | ae;
            m |= alloc << (4 * w);
            m |= pc_ << (16 + 3 * w);
            m |= pu << (28 + 2 * w);
            if (final_alt != tk) m |= 1ull << (36 + w);
            m |= (u64)(((provided ? 1u : 0u) << 3) | provider) << (40 + 4 * w);
        }
        f3_meta = m;
    }
    void latch(bool reset, bool s1_valid, u64 s1_pc, u64 f1_ghist, const BpdUpdate& u) {
        t[0].latchT<7, 7, 2>(reset, s1_valid, s1_pc, f1_ghist, sh);
        t[1].latchT<7, 7, 4>(reset, s1_valid, s1_pc, f1_ghist, sh);
        t[2].latchT<8, 8, 8>(reset, s1_valid, s1_pc, f1_ghist, sh);
        t[3].latchT<8, 8, 16>(reset, s1_valid, s1_pc, f1_ghist, sh);
        t[4].latchT<7, 9, 32>(reset, s1_valid, s1_pc, f1_ghist, sh);
        t[5].latchT<7, 9, 64>(reset, s1_valid, s1_pc, f1_ghist, sh);
        if (reset) lfsr.reset(); else lfsr.step();
        // compute registered update controls (from s1_update)
        if (!u.valid) {   // no update: all masks clear (other fields are only observed under a mask)
            for (int i = 0; i < 6; i++) { t[i].up_m = 0; t[i].up_um = 0; }
            return;
        }
        u64 m = u.meta.shr(17).lo;   // 56 bits of tage meta
        bool commit = u.is_commit();
        bool G84 = commit && u.cfi_mispredicted && u.cfi_idx_valid;
        u32 idx = u.cfi_idx & 3;
        bool G86 = (m >> (4 * idx + 3)) & 1;
        u32 G88 = (m >> (4 * idx)) & 7;
        bool pv_idx = (m >> (40 + 4 * idx + 3)) & 1;
        u32 pb_idx = (m >> (40 + 4 * idx)) & 7;
        u32 decr_mask = pv_idx ? (~((2u << pb_idx) - 1) & 0x3F) : 0;
        u32 sel = 1u << idx;
        u32 prov[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        for (int w = 0; w < 4; w++) {
            bool pvw = (m >> (40 + 4 * w + 3)) & 1;
            u32 pbw = (m >> (40 + 4 * w)) & 7;
            if (((u.br_mask >> w) & 1) && commit && pvw) prov[pbw] |= 1u << w;
            bool altd = (m >> (36 + w)) & 1;
            u32 pu = (m >> (28 + 2 * w)) & 3;
            sh.newu[w] = altd ? ((idx == (u32)w && u.cfi_mispredicted) ? (pu == 0 ? 0 : pu - 1) : (pu == 3 ? 3 : pu + 1)) : pu;
            sh.oldctr[w] = (m >> (16 + 3 * w)) & 7;
        }
        sh.taken_sel = (u.cfi_idx_valid && u.cfi_taken) ? sel : 0;
        sh.cfi_taken = u.cfi_taken;
        sh.pc = u.pc; sh.hist = u.ghist;
        u32 zsel_tabs = G84 ? (G86 ? (1u << G88) : decr_mask) : 0;
        u32 alloc_tabs = (G84 && G86) ? (1u << G88) : 0;
        for (int i = 0; i < 6; i++) {
            TageTable& T = t[i];
            u32 al = ((alloc_tabs >> i) & 1) ? sel : 0;
            u32 z = ((zsel_tabs >> i) & 1) ? sel : 0;
            T.up_alloc = al;
            T.up_m = al | prov[i];
            T.up_zero = z;
            T.up_um = z | prov[i];
        }
    }
};

// ---------------------------------------------------------------- Loop
struct LoopCol {
    // entry packed in a u64: tag[9:0] conf[12:10] age[15:13] p[25:16] s[35:26]
    static u32 TG(u64 e) { return (u32)(e & 1023); }
    static u32 CF(u64 e) { return (u32)((e >> 10) & 7); }
    static u32 AG(u64 e) { return (u32)((e >> 13) & 7); }
    static u32 PP(u64 e) { return (u32)((e >> 16) & 1023); }
    static u32 SS(u64 e) { return (u32)((e >> 26) & 1023); }
    static u64 PK(u32 tag, u32 conf, u32 age, u32 p, u32 s) {
        return (u64)tag | ((u64)conf << 10) | ((u64)age << 13) | ((u64)p << 16) | ((u64)s << 26);
    }
    static u64 setS(u64 e, u32 v) { return (e & ~(1023ull << 26)) | ((u64)v << 26); }
    // pipeline registers (snapshot region, see UBTB)
    u64 f3e, f4e, f3_idx, f4_idx;
    u32 f3_tag, f4_tag, f4_scnt; bool f4_fire; uint8_t pad_[3];
    // comb
    bool pred; uint8_t pad2_[3]; u32 f3_scnt;
    // reset sequencer and table
    bool doing_reset; uint8_t pad3_[3]; u32 reset_idx;
    u64 e[16];
    void comb(bool pred_in, bool upd_repair, u64 upd_idx, u32 upd_scnt) {
        f3_scnt = (upd_repair && upd_idx == f3_idx) ? upd_scnt : SS(f3e);
        pred = pred_in;
        if (TG(f3e) == f3_tag && f3_scnt == PP(f3e) && CF(f3e) == 7) pred = !pred_in;
    }
    void latch(bool reset, u64 f2_idx, bool f3_req_fire, bool upd_mis, bool upd_repair, u64 upd_idx, u32 upd_scnt) {
        f3_scnt = (upd_repair && upd_idx == f3_idx) ? upd_scnt : SS(f3e);
        u64 n3 = e[f2_idx & 15];
        if (upd_repair && upd_idx == f2_idx) n3 = setS(n3, upd_scnt);
        else if (upd_mis && upd_idx == f2_idx) n3 = setS(n3, 0);
        // update entry (pre-write values)
        u32 k = upd_idx & 15;
        bool wr = false; u64 W = 0;
        if ((upd_mis || upd_repair) && !doing_reset) {
            u64 E = e[k];
            u32 tag = (u32)((upd_idx >> 4) & 1023);
            u32 E_tag = TG(E), E_conf = CF(E), E_age = AG(E), E_p = PP(E), E_s = SS(E);
            bool tm = E_tag == tag, cm = E_p == upd_scnt;
            u32 W_tag = E_tag, W_conf = E_conf, W_age = E_age, W_p = E_p, W_s = E_s;
            if (upd_mis) {
                wr = true;
                if (E_conf == 7 && tm) { W_s = 0; W_conf = 0; }
                else if (E_conf == 7 && !tm) { }
                else if (E_conf != 0 && tm && cm) { W_conf = E_conf + 1; W_s = 0; }
                else if (E_conf != 0 && tm && !cm) { W_conf = 0; W_s = 0; W_p = upd_scnt; }
                else if (E_conf != 0 && !tm && E_age == 0) { W_tag = tag; W_conf = 1; W_s = 0; W_p = upd_scnt; }
                else if (E_conf != 0 && !tm && E_age != 0) { W_age = E_age - 1; }
                else if (E_conf == 0 && tm && cm) { W_conf = 1; W_age = 7; W_s = 0; }
                else if (E_conf == 0 && tm && !cm) { W_p = upd_scnt; W_age = 7; W_s = 0; }
                else if (E_conf == 0 && !tm) { W_tag = tag; W_conf = 1; W_age = 7; W_s = 0; W_p = upd_scnt; }
            } else {
                if (tm && !(f4_fire && upd_idx == f4_idx)) { W_s = upd_scnt; wr = true; }
            }
            W = PK(W_tag, W_conf & 7, W_age & 7, W_p, W_s);
        }
        // f4 write
        if (f4_fire && TG(f4e) == f4_tag) {
            u32 j = f4_idx & 15;
            u64 x = e[j] & ~((7ull << 13) | (1023ull << 26));
            if (f4_scnt == PP(f4e) && CF(f4e) == 7) e[j] = x | (7ull << 13);
            else { u32 ag = AG(f4e); e[j] = x | ((u64)(ag == 7 ? 7 : ((ag + 1) & 7)) << 13) | ((u64)((f4_scnt + 1) & 1023) << 26); }
        }
        if (wr) e[k] = W;
        if (doing_reset) e[reset_idx] = 0;
        // pipeline regs
        f4_fire = f3_req_fire; f4e = f3e; f4_tag = f3_tag; f4_scnt = f3_scnt; f4_idx = f3_idx;
        f3e = n3; f3_tag = (u32)((f2_idx >> 4) & 1023); f3_idx = f2_idx;
        bool nd = doing_reset; u32 nri = (reset_idx + (doing_reset ? 1 : 0)) & 15;
        if (reset_idx == 15) nd = false;
        doing_reset = nd; reset_idx = nri;
        if (reset) { doing_reset = true; reset_idx = 0; }
    }
};

struct Loop {
    LoopCol c[4];
    bool fire_reg[4];
    bool taken[4];
    u64 f3_meta = 0;
    void init() { memset(this, 0, sizeof(*this)); }
    void comb(const bool* in_taken, const BpdUpdate& u, u64 u_idx) {
        u64 m = 0;
        for (int w = 0; w < 4; w++) {
            bool rep = u.valid && ((u.br_mask >> w) & 1) && u.is_repair;
            c[w].comb(in_taken[w], rep, u_idx, (u32)u.meta.slice(73 + 10 * w, 10));
            taken[w] = c[w].pred;
            m |= (u64)c[w].f3_scnt << (10 * w);
        }
        f3_meta = m;
    }
    void latch(bool reset, u64 s2_idx, bool s3_valid, u32 s3_mask, bool f3_fire, const Pred* tage_f2, const BpdUpdate& u, u64 u_idx) {
        for (int w = 0; w < 4; w++) {
            bool fire = s3_valid && ((s3_mask >> w) & 1) && f3_fire && fire_reg[w];
            bool mis = u.valid && ((u.br_mask >> w) & 1) && u.is_mispredict && u.cfi_mispredicted;
            bool rep = u.valid && ((u.br_mask >> w) & 1) && u.is_repair;
            c[w].latch(reset, s2_idx, fire, mis, rep, u_idx, (u32)u.meta.slice(73 + 10 * w, 10));
            fire_reg[w] = tage_f2[w].pv && tage_f2[w].is_br;
        }
    }
};

// ---------------------------------------------------------------- bank (ComposedBranchPredictorBank)
struct BPDBank {
    // pipeline registers (snapshot region, see UBTB)
    u64 s1_idx, s2_idx, s1_pc, f1_ghist;
    u32 s1_mask, s2_mask, s3_mask;
    bool s1_valid, s2_valid, s3_valid; uint8_t pad_;
    // update register (written explicitly by the fast path)
    BpdUpdate s1u; u64 s1u_idx;
    UBTB ubtb; BIM bim; BTB btb; TAGE tage; Loop loop;
    // outputs (comb); f1 is ubtb.f1
    Pred f2[BW], f3[BW]; U128 f3_meta;
    void init() {
        s1_idx = s2_idx = 0; s1_valid = s2_valid = s3_valid = false; s1_mask = s2_mask = s3_mask = 0; s1_pc = 0;
        s1u = BpdUpdate(); s1u_idx = 0; f1_ghist = 0;
        ubtb.init(); bim.init(); btb.init(); tage.init(); loop.init();
    }
    void comb() {
        ubtb.comb(s1_valid, s1_idx, s1_pc);
        bim.comb(s2_valid);
        btb.comb_s1(s1_valid, s1_idx, s1_pc);
        for (int w = 0; w < BW; w++) { Pred& q = f2[w]; q = ubtb.f2[w]; q.taken = bim.f2_taken[w]; btb.patch_f2(w, q); }
    }
    void comb3() {
        for (int w = 0; w < BW; w++) { f3[w] = ubtb.f3[w]; f3[w].taken = bim.f3_taken_r[w]; }
        btb.f3(f3);
        bool tk[BW]; for (int w = 0; w < BW; w++) tk[w] = f3[w].taken;
        tage.comb(tk);
        loop.comb(tage.taken, s1u, s1u_idx);
        for (int w = 0; w < BW; w++) f3[w].taken = loop.taken[w];
        // meta {loop[39:0], tage[55:0], btb[0], ubtb[7:0], bim[7:0]}
        U128 m;
        m.lo = (u64)bim.f3_meta_r | ((u64)ubtb.meta_r2 << 8) | ((u64)btb.meta_r2 << 16) | (tage.f3_meta << 17);
        m.hi = (tage.f3_meta >> 47) | (loop.f3_meta << 9);
        m.hi &= msk(56);
        f3_meta = m;
    }
    // f0_pc: bank pc (bank aligned); f0_hist: this bank's history (registered here as f1_ghist)
    void latch(bool reset, bool f0_valid, u64 f0_pc, u32 f0_mask, u64 f0_hist, bool f3_fire, const BpdUpdate& u) {
        u64 s0_idx = f0_pc >> LG_FETCH;
        FE_PROF_BEGIN();
        ubtb.latch(reset, s1u, s1u_idx);
        FE_PROF_SECT(20, "bk_ubtb");
        bim.latch(reset, f0_valid, s0_idx, s1u, s1u_idx);
        FE_PROF_SECT(21, "bk_bim");
        btb.latch(reset, f0_valid, s0_idx, s1u, s1u_idx, f2);
        FE_PROF_SECT(22, "bk_btb");
        tage.latch(reset, s1_valid, s1_pc, f1_ghist, s1u);
        FE_PROF_SECT(23, "bk_tage");
        loop.latch(reset, s2_idx, s3_valid, s3_mask, f3_fire, f2, s1u, s1u_idx);
        FE_PROF_SECT(24, "bk_loop");
        s3_valid = s2_valid; s2_valid = s1_valid; s1_valid = f0_valid;
        s3_mask = s2_mask; s2_mask = s1_mask; s1_mask = f0_mask & (u32)msk(BW);
        s2_idx = s1_idx; s1_idx = s0_idx; s1_pc = f0_pc;
        s1u = u; s1u_idx = u.pc >> LG_FETCH;
        f1_ghist = f0_hist;
        FE_PROF_SECT(25, "bk_regs");
    }
};

// ---------------------------------------------------------------- snapshot regions
// Each component keeps its pipeline registers in one contiguous, padding-free region at its start (see UBTB); the
// region ends before the comb outputs / counters / tables.  The sizes are pinned here.
constexpr size_t UBTB_PIPE = offsetof(UBTB, meta_r2) + sizeof(UBTB::meta_r2);
constexpr size_t BIM_PIPE = offsetof(BIM, f3_meta_r) + sizeof(BIM::f3_meta_r) - offsetof(BIM, rd);
constexpr size_t BTB_PIPE = offsetof(BTB, meta_r2) + sizeof(BTB::meta_r2) - offsetof(BTB, rd);
constexpr size_t TAGE_PIPE = offsetof(TageTable, f3ctr) + sizeof(TageTable::f3ctr) - offsetof(TageTable, rd);
constexpr size_t LOOP_PIPE = offsetof(LoopCol, pad_) + sizeof(LoopCol::pad_) - offsetof(LoopCol, f3e);
constexpr size_t BANK_PIPE = offsetof(BPDBank, pad_) + sizeof(BPDBank::pad_) - offsetof(BPDBank, s1_idx);
static_assert(offsetof(UBTB, f2) == 0 && UBTB_PIPE == 2 * 4 * sizeof(Pred) + 8 && offsetof(UBTB, f1) == UBTB_PIPE, "UBTB pipe region");
static_assert(offsetof(BIM, rd) == 0 && BIM_PIPE == 8 + 16 + 4 + 4 && offsetof(BIM, f2_taken) == BIM_PIPE, "BIM pipe region");
static_assert(offsetof(BTB, rd) == 0 && BTB_PIPE == 8 + 16 + 32 + 20 + 4 + 32 + 8 && offsetof(BTB, s1_hits) == BTB_PIPE, "BTB pipe region");
static_assert(offsetof(TageTable, rd) == 0 && TAGE_PIPE == 8 + 4 + 16 && offsetof(TageTable, clear_u_ctr) == TAGE_PIPE, "TAGE pipe region");
static_assert(offsetof(LoopCol, f3e) == 0 && LOOP_PIPE == 32 + 12 + 1 + 3 && offsetof(LoopCol, pred) == LOOP_PIPE, "Loop pipe region");
static_assert(offsetof(BPDBank, s1_idx) == 0 && BANK_PIPE == 32 + 12 + 4 && offsetof(BPDBank, s1u) == BANK_PIPE, "bank pipe region");
static_assert(sizeof(RdPort) == 8 && sizeof(Loop::fire_reg) == 4, "RdPort / fire_reg layout");

// ---------------------------------------------------------------- top (BranchPredictor)
struct BpdUpdateFull {
    bool valid = 0, is_mispredict = 0, is_repair = 0;
    u32 btb_mispredicts = 0;
    u64 pc = 0;
    u32 br_mask = 0;
    bool cfi_idx_valid = 0;
    u32 cfi_idx = 0;
    bool cfi_taken = 0, cfi_mispredicted = 0, cfi_is_br = 0, cfi_is_jal = 0;
    GHist ghist; u64 target = 0;
    U128 meta[NBANKS];
};

// Stall fast path (BOOMCPP_BPD_FAST, the timed build).  During a fetch stall the frontend replays s2 every other cycle, so
// the predictor's request stream has period 2 and no update commits: the BPD then computes the same thing every other
// cycle.  Let P(t) be the pipeline-register state (the snapshot regions above: the s1/s2/s3 request registers, the
// per-predictor read ports, registered reads and f2/f3 staging registers), T(t) the tables (everything else except the
// free-running TAGE lfsr / clear_u_ctr counters and the s1u update register) and In(t) the latch inputs.  Every register
// of P is overwritten within 4 latches from the inputs and tables (the deepest chain is the loop predictor's f4 stage), so
// P(t+1) = Phi(In(t), In(t-1), In(t-2), In(t-3); T(t), ..., T(t-3)), with no dependence on older state, provided every
// request in the window is valid (a read port with FE_SRAM_HOLD keeps its address on an invalid request) and no reset
// occurs.  When In(t-k) == In(t-k-2) for k = 0..3 in the fields the banks observe (f0_valid, f0_pc, the bank histories,
// f3_fire == false) and no latch of t-5..t-1 wrote a table, P(t+1) == P(t-1): the state after this latch equals the state
// after the latch two cycles ago, which is kept as a snapshot.  The fast path restores that snapshot, steps the counters
// the slow path would step (lfsr, clear_u_ctr), stores the update register and leaves the tables alone; it is taken only
// when this latch itself provably writes no table (no pending update in s1u or the TAGE masks, no reset sequencer active,
// no TAGE clear-u due, no loop f4 write).  The next cycle's comb() outputs (f1/f2) are then the ones computed two cycles
// ago (comb is a pure function of P and T), kept in a second snapshot.  The check build (no BOOMCPP_TRUST_SCHEDULE) runs
// the slow path and aborts if the restored state would have differed from it (snapshot regions, counters, tables), so
// every lockstep trace verifies the argument.
#if defined(BOOMCPP_TRUST_SCHEDULE) && !defined(BOOMCPP_BPD_VERIFY)
#define BOOMCPP_BPD_FAST 1
#else
#define BOOMCPP_BPD_FAST 0
#endif
struct BPD {
    BPDBank bk[NBANKS];
    u64 f1_pc, f2_pc, f3_pc;   // pipeline registers (snapshot region)
    Pred f1[FW], f2[FW], f3[FW]; U128 f3_meta[NBANKS];
    // ---- stall fast path bookkeeping
    static constexpr size_t SNAP_BYTES = 3 * sizeof(u64) + NBANKS * (BANK_PIPE + UBTB_PIPE + BIM_PIPE + BTB_PIPE + 6 * TAGE_PIPE + BW * LOOP_PIPE + sizeof(Loop::fire_reg));
    static constexpr u32 RUN_MIN = 6;   // cycles of periodic requests / write-free latches required (pipeline depth 4 + margin)
    struct Req { u64 pc, old; u32 valid, flags; };
    Req req_[3];                                 // request ring: req_[t % 3] is the request of cycle t
    u64 cyc_ = 0;                                // latches so far (t)
    u32 per_run_ = 0, wf_run_ = 0;               // consecutive periodic requests (ending at t) / write-free latches (ending at t-1)
    bool fast_prev_ = false, comb_skipped_ = false;
    alignas(64) uint8_t snap_[2][SNAP_BYTES]; u64 snap_stamp_[2];   // snap_[s] holds P(c) for the latest c with (c & 1) == s
    Pred comb_f1_[2][FW], comb_f2_[2][FW]; u64 comb_stamp_[2];      // comb outputs of cycle c in slot c & 1
    u64 n_fast_ = 0, n_comb_skip_ = 0;           // statistics
#if !BOOMCPP_BPD_FAST
    static constexpr size_t TABLE_BYTES = NBANKS * ((sizeof(UBTB) - offsetof(UBTB, m_tag)) + (sizeof(BIM) - offsetof(BIM, doing_reset)) + (sizeof(BTB) - offsetof(BTB, doing_reset)) + 6 * (sizeof(TageTable) - offsetof(TageTable, wb_tag)) + sizeof(TageShared) + BW * (sizeof(LoopCol) - offsetof(LoopCol, doing_reset)));
    uint8_t tsave_[TABLE_BYTES];                 // verify: copy of the tables before a fast-eligible slow latch
#endif
    void init() {
        f1_pc = f2_pc = f3_pc = 0; for (auto& b : bk) b.init();
        memset(req_, 0, sizeof req_); cyc_ = 0; per_run_ = wf_run_ = 0; fast_prev_ = comb_skipped_ = false;
        memset(snap_, 0, sizeof snap_); snap_stamp_[0] = snap_stamp_[1] = ~0ull;
        memset(comb_f1_, 0, sizeof comb_f1_); memset(comb_f2_, 0, sizeof comb_f2_); comb_stamp_[0] = comb_stamp_[1] = ~0ull;
        n_fast_ = n_comb_skip_ = 0;
    }
    template <class F> void pipe_regions(F&& f) {
        f(&f1_pc, 3 * sizeof(u64));
        for (int b = 0; b < NBANKS; b++) {
            BPDBank& k = bk[b];
            f(&k.s1_idx, BANK_PIPE);
            f(&k.ubtb.f2, UBTB_PIPE);
            f(&k.bim.rd, BIM_PIPE);
            f(&k.btb.rd, BTB_PIPE);
            for (int i = 0; i < 6; i++) f(&k.tage.t[i].rd, TAGE_PIPE);
            for (int w = 0; w < BW; w++) f(&k.loop.c[w].f3e, LOOP_PIPE);
            f(k.loop.fire_reg, sizeof(k.loop.fire_reg));
        }
    }
    // (inline 512-bit copies / compares, kernel/copy.hh: the per-region memcpy calls were libc calls)
    void snap_save(int s) { uint8_t* o = snap_[s]; pipe_regions([&](void* p, size_t n) { boomcpp::copy_bytes(o, p, n); o += n; }); }
    void snap_restore(int s) { const uint8_t* o = snap_[s]; pipe_regions([&](void* p, size_t n) { boomcpp::copy_bytes(p, o, n); o += n; }); }
    bool snap_equal(int s) { const uint8_t* o = snap_[s]; bool eq = true; pipe_regions([&](void* p, size_t n) { eq = eq && boomcpp::equal_bytes(p, o, n); o += n; }); return eq; }
    // everything a write-free latch leaves unchanged except the pipeline regions, the counters and s1u (verify only)
    template <class F> void table_regions(F&& f) {
        for (int b = 0; b < NBANKS; b++) {
            BPDBank& k = bk[b];
            f(&k.ubtb.m_tag, sizeof(UBTB) - offsetof(UBTB, m_tag));
            f(&k.bim.doing_reset, sizeof(BIM) - offsetof(BIM, doing_reset));
            f(&k.btb.doing_reset, sizeof(BTB) - offsetof(BTB, doing_reset));
            for (int i = 0; i < 6; i++) f(&k.tage.t[i].wb_tag, sizeof(TageTable) - offsetof(TageTable, wb_tag));
            f(&k.tage.sh, sizeof(TageShared));
            for (int w = 0; w < BW; w++) f(&k.loop.c[w].doing_reset, sizeof(LoopCol) - offsetof(LoopCol, doing_reset));
        }
    }
    // physical bank serving fetch-packet half h for a packet starting at pc
    static int phys(u64 pc, int h) { return NBANKS == 1 ? 0 : (int)(bank_of(pc) ^ (u32)h); }
    void comb_full() {
        for (auto& b : bk) b.comb();
        for (int h = 0; h < NBANKS; h++) {
            const BPDBank& b1 = bk[phys(f1_pc, h)]; const BPDBank& b2 = bk[phys(f2_pc, h)];
            for (int w = 0; w < BW; w++) { f1[h * BW + w] = b1.ubtb.f1[w]; f2[h * BW + w] = b2.f2[w]; }
        }
        comb_skipped_ = false;
    }
    void comb() {
        const int s = (int)(cyc_ & 1);
        const bool reuse = fast_prev_ && comb_stamp_[s] == cyc_ - 2;   // P(t) == P(t-2) and the outputs of t-2 are at hand
#if BOOMCPP_BPD_FAST
        if (reuse) { memcpy(f1, comb_f1_[s], sizeof f1); memcpy(f2, comb_f2_[s], sizeof f2); comb_stamp_[s] = cyc_; comb_skipped_ = true; ++n_comb_skip_; 
#ifdef BOOMCPP_TIMING
            boomcpp::iter_stats()["bpd n_comb_skip"]++;
#endif
            return; }

#endif
        comb_full();
#if !BOOMCPP_BPD_FAST
        if (reuse && (memcmp(f1, comb_f1_[s], sizeof f1) != 0 || memcmp(f2, comb_f2_[s], sizeof f2) != 0)) {
            fprintf(stderr, "BPD stall fast path: comb outputs differ from two cycles ago (cycle %llu)\n", (unsigned long long)cyc_); abort(); }
#endif
        // the outputs are only reused at t+2 after a fast path at t+1, which needs per_run_(t+1) >= RUN_MIN, i.e. the
        // previous latch's per_run_ >= RUN_MIN - 2 (and wf_run_ likewise); otherwise the slot keeps its stale stamp
        if (per_run_ >= RUN_MIN - 2 && wf_run_ >= RUN_MIN - 2) { memcpy(comb_f1_[s], f1, sizeof f1); memcpy(comb_f2_[s], f2, sizeof f2); comb_stamp_[s] = cyc_; }
    }
    void comb3() {
        for (auto& b : bk) b.comb3();
        for (int h = 0; h < NBANKS; h++) {
            const BPDBank& b3 = bk[phys(f3_pc, h)];
            for (int w = 0; w < BW; w++) f3[h * BW + w] = b3.f3[w];
        }
        for (int b = 0; b < NBANKS; b++) f3_meta[b] = bk[b].f3_meta;
    }
    // sufficient condition for "this latch writes no table" (see the comment above): checked on the state before the latch
    bool write_free(bool reset) const {
        if (reset) return false;
        for (int b = 0; b < NBANKS; b++) {
            const BPDBank& k = bk[b];
            if (k.s1u.valid || k.bim.doing_reset || k.btb.doing_reset) return false;
            for (int i = 0; i < 6; i++) { const TageTable& T = k.tage.t[i]; if ((T.up_m | T.up_um) != 0 || T.doing_reset || (T.clear_u_ctr & 2047) == 0) return false; }
            for (int w = 0; w < BW; w++) { const LoopCol& c = k.loop.c[w]; if (c.doing_reset || c.f4_fire) return false; }
        }
        return true;
    }
    void latch(bool reset, bool f0_valid, u64 f0_pc, const GHist& f0_ghist, bool f3_fire, const BpdUpdateFull& u) {
        f0_pc &= M40;
        const u64 t = cyc_;
        FE_PROF_BEGIN();
        // ---- periodicity of the request stream (the fields the banks observe) and write-freedom of this latch
        {
            Req& cur = req_[t % 3]; cur.pc = f0_pc; cur.old = f0_ghist.old; cur.valid = f0_valid; cur.flags = (u32)f0_ghist.nst | ((u32)f0_ghist.nsnt << 1);
            const Req& p2 = req_[(t + 1) % 3];   // request of cycle t-2
            const bool per = !reset && f0_valid && !f3_fire && t >= 2 && cur.pc == p2.pc && cur.old == p2.old && cur.valid == p2.valid && cur.flags == p2.flags;
            per_run_ = per ? per_run_ + 1 : 0;
        }
        // write_free() is only evaluated while a periodic run is building up (a run of RUN_MIN needs it for its last
        // RUN_MIN latches); outside runs the latch is simply not counted as write-free, which only delays a fast path
        const bool wf = per_run_ != 0 && write_free(reset);
        const int slot = (int)((t + 1) & 1);
        const bool fast = wf && wf_run_ >= RUN_MIN && per_run_ >= RUN_MIN && snap_stamp_[slot] == t - 1;
        // ---- per-bank requests
        bool v[NBANKS]; u64 pc[NBANKS]; u32 m[NBANKS]; u64 h[NBANKS];
        u64 aligned = bank_align(f0_pc), nxt = (aligned + bankBytes) & M40;
        u32 fm = fetch_mask(f0_pc);
        if (NBANKS == 1) { v[0] = f0_valid; pc[0] = aligned; m[0] = fm; h[0] = ghist_hist(f0_ghist, 0); }
        else {
            int b = (int)bank_of(f0_pc);
            // bank b serves the first half, bank b^1 the second
            v[b] = f0_valid; pc[b] = aligned; m[b] = fm; h[b] = ghist_hist(f0_ghist, 0);
            v[b ^ 1] = f0_valid && (b == 0 || !is_last_bank(f0_pc)); pc[b ^ 1] = nxt; m[b ^ 1] = (u32)msk(BW);
            h[b ^ 1] = ghist_hist(f0_ghist, 1);
        }
        // ---- per-bank updates
        BpdUpdate bu[NBANKS];
        if (!u.valid) { for (int b = 0; b < NBANKS; b++) bu[b].valid = false; }   // the other fields of s1u are only read under s1u.valid
        else {
            int b = NBANKS == 1 ? 0 : (int)bank_of(u.pc);
            u64 ua = bank_align(u.pc & M40);
            for (int h2 = 0; h2 < NBANKS; h2++) {
                int pb = b ^ h2;
                BpdUpdate& x = bu[pb];
                x.is_mispredict = u.is_mispredict; x.is_repair = u.is_repair;
                x.meta = u.meta[pb];
                x.cfi_idx = u.cfi_idx & (BW - 1); x.cfi_taken = u.cfi_taken; x.cfi_mispredicted = u.cfi_mispredicted;
                x.cfi_is_br = u.cfi_is_br; x.cfi_is_jal = u.cfi_is_jal; x.target = u.target;
                x.br_mask = (u.br_mask >> (h2 * BW)) & (u32)msk(BW);
                x.btb_mispredicts = (u.btb_mispredicts >> (h2 * BW)) & (u32)msk(BW);
                x.ghist = ghist_hist(u.ghist, h2);
                if (h2 == 0) {
                    x.valid = u.valid; x.pc = ua;
                    x.cfi_idx_valid = u.cfi_idx_valid && u.cfi_idx < (u32)BW;
                } else {
                    x.valid = u.valid && (b == 0 || !is_last_bank(u.pc)) && (!u.cfi_idx_valid || u.cfi_idx >= (u32)BW);
                    x.pc = (ua + bankBytes) & M40;
                    x.cfi_idx_valid = u.cfi_idx_valid && u.cfi_idx >= (u32)BW;
                }
            }
        }
#if BOOMCPP_BPD_FAST
        if (fast) {
            snap_restore(slot);   // P(t+1) = P(t-1)
            for (int b = 0; b < NBANKS; b++) {
                BPDBank& k = bk[b];
                k.tage.lfsr.step();
                for (int i = 0; i < 6; i++) { TageTable& T = k.tage.t[i]; T.clear_u_ctr = (T.clear_u_ctr + 1) & ((1u << (12 + T.logRows)) - 1); }
                k.s1u = bu[b]; k.s1u_idx = bu[b].pc >> LG_FETCH;
            }
            snap_stamp_[slot] = t + 1;   // the slot already holds P(t+1)
            wf_run_++; fast_prev_ = true; ++n_fast_; cyc_ = t + 1;
#ifdef BOOMCPP_TIMING
            boomcpp::iter_stats()["bpd n_fast"]++;
#endif
            return;
        }
        if (comb_skipped_) comb_full();   // the slow path's predictor latches read this cycle's comb outputs
        FE_PROF_SECT(30, "bpd_pre");
#else
        u32 exp_lfsr[NBANKS]; u32 exp_ctr[NBANKS][6];
        if (fast) {
            uint8_t* o = tsave_; table_regions([&](void* p, size_t n) { memcpy(o, p, n); o += n; });
            if ((size_t)(o - tsave_) != TABLE_BYTES) abort();
            for (int b = 0; b < NBANKS; b++) {
                LFSR<6, 6, 5> l = bk[b].tage.lfsr; l.step(); exp_lfsr[b] = l.s;
                for (int i = 0; i < 6; i++) { const TageTable& T = bk[b].tage.t[i]; exp_ctr[b][i] = (T.clear_u_ctr + 1) & ((1u << (12 + T.logRows)) - 1); }
            }
        }
#endif
        for (int b = 0; b < NBANKS; b++) {
            bool bf = f3_fire && (NBANKS == 1 || bk[b].s3_valid);
            bk[b].latch(reset, v[b], pc[b], m[b], h[b], bf, bu[b]);
        }
        FE_PROF_SECT(31, "bpd_banks");
        f3_pc = f2_pc; f2_pc = f1_pc; f1_pc = f0_pc;
#if !BOOMCPP_BPD_FAST
        if (fast) {   // verify: the slow path produced exactly what the fast path would have restored / stepped / left alone
            bool ok = snap_equal(slot);
            for (int b = 0; b < NBANKS; b++) {
                const BPDBank& k = bk[b];
                ok = ok && k.tage.lfsr.s == exp_lfsr[b] && k.s1u.valid == bu[b].valid;
                for (int i = 0; i < 6; i++) ok = ok && k.tage.t[i].clear_u_ctr == exp_ctr[b][i] && k.tage.t[i].up_m == 0 && k.tage.t[i].up_um == 0;
            }
            const uint8_t* o = tsave_; table_regions([&](void* p, size_t n) { ok = ok && memcmp(o, p, n) == 0; o += n; });
            if (!ok) { fprintf(stderr, "BPD stall fast path: slow-path state differs from the predicted state (cycle %llu)\n", (unsigned long long)t); abort(); }
            ++n_fast_;
        }
#endif
        // the snapshot of P(t+1) is only needed by a fast path at t+2, which requires per_run_ and wf_run_ >= RUN_MIN there,
        // i.e. per_run_ >= RUN_MIN - 2 and wf && wf_run_ >= RUN_MIN - 2 now; otherwise the slot keeps its stale stamp
        if (wf && wf_run_ >= RUN_MIN - 2 && per_run_ >= RUN_MIN - 2) { snap_save(slot); snap_stamp_[slot] = t + 1; }
        wf_run_ = wf ? wf_run_ + 1 : 0;
        FE_PROF_SECT(32, "bpd_post");
        fast_prev_ = fast;   // fast-path semantics in the timed build; in the check build only the statistic / comb verification
        cyc_ = t + 1;
    }
};

} // namespace fe
