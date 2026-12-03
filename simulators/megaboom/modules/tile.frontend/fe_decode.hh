// RVC expansion (rocket RVCDecoder, RV64, fLen 64) and BOOM BranchDecode.
#pragma once
#include "fe_common.hh"

namespace fe {

static inline u32 rvc_expand(u32 x) {
    auto B = [&](int hi, int lo) -> u32 { return (u32)bits(x, hi, lo); };
    auto b = [&](int i) -> u32 { return (u32)bit(x, i); };
    u32 rs1p = 8 | B(9, 7);
    u32 rs2p = 8 | B(4, 2);
    u32 rs2 = B(6, 2);
    u32 rd = B(11, 7);
    u32 addi4spnImm = (B(10, 7) << 6) | (B(12, 11) << 4) | (b(5) << 3) | (b(6) << 2);
    u32 lwImm = (b(5) << 6) | (B(12, 10) << 3) | (b(6) << 2);
    u32 ldImm = (B(6, 5) << 6) | (B(12, 10) << 3);
    u32 lwspImm = (B(3, 2) << 6) | (b(12) << 5) | (B(6, 4) << 2);
    u32 ldspImm = (B(4, 2) << 6) | (b(12) << 5) | (B(6, 5) << 3);
    u32 swspImm = (B(8, 7) << 6) | (B(12, 9) << 2);
    u32 sdspImm = (B(9, 7) << 6) | (B(12, 10) << 3);
    u32 luiImm = (b(12) ? 0xFFFE0000u : 0u) | (B(6, 2) << 12);          // 32 bits
    u32 addi16spImm = ((b(12) ? 7u : 0u) << 9) | (B(4, 3) << 7) | (b(5) << 6) | (b(2) << 5) | (b(6) << 4); // 12 bits
    u32 addiImm = ((b(12) ? 0x7Fu : 0u) << 5) | B(6, 2);               // 12 bits
    u32 jImm = ((b(12) ? 0x3FFu : 0u) << 11) | (b(8) << 10) | (B(10, 9) << 8) | (b(6) << 7) | (b(7) << 6) |
               (b(2) << 5) | (b(11) << 4) | (B(5, 3) << 1);            // 21 bits
    u32 bImm = ((b(12) ? 0x1Fu : 0u) << 8) | (B(6, 5) << 6) | (b(2) << 5) | (B(11, 10) << 3) | (B(4, 3) << 1); // 13 bits
    u32 shamt = (b(12) << 5) | B(6, 2);
    const u32 x0 = 0, ra = 1, sp = 2;
    u32 sel = (B(1, 0) << 3) | B(15, 13);
    auto jbits = [&](u32 rdv) -> u32 {
        return (((jImm >> 20) & 1) << 31) | (((jImm >> 1) & 0x3FF) << 21) | (((jImm >> 11) & 1) << 20) |
               (((jImm >> 12) & 0xFF) << 12) | (rdv << 7) | 0x6F;
    };
    switch (sel) {
    // q0
    case 0: { u32 opc = B(12, 5) ? 0x13 : 0x1F; return (addi4spnImm << 20) | (sp << 15) | (0 << 12) | (rs2p << 7) | opc; }
    case 1: return (ldImm << 20) | (rs1p << 15) | (3 << 12) | (rs2p << 7) | 0x07;   // fld
    case 2: return (lwImm << 20) | (rs1p << 15) | (2 << 12) | (rs2p << 7) | 0x03;   // lw
    case 3: return (ldImm << 20) | (rs1p << 15) | (3 << 12) | (rs2p << 7) | 0x03;   // ld
    case 4: return ((lwImm >> 5) << 25) | (rs2p << 20) | (rs1p << 15) | (2 << 12) | ((lwImm & 31) << 7) | 0x3F; // unimp
    case 5: return ((ldImm >> 5) << 25) | (rs2p << 20) | (rs1p << 15) | (3 << 12) | ((ldImm & 31) << 7) | 0x27; // fsd
    case 6: return ((lwImm >> 5) << 25) | (rs2p << 20) | (rs1p << 15) | (2 << 12) | ((lwImm & 31) << 7) | 0x23; // sw
    case 7: return ((ldImm >> 5) << 25) | (rs2p << 20) | (rs1p << 15) | (3 << 12) | ((ldImm & 31) << 7) | 0x23; // sd
    // q1
    case 8: return (addiImm << 20) | (rd << 15) | (0 << 12) | (rd << 7) | 0x13;  // addi
    case 9: { u32 opc = rd ? 0x1B : 0x1F; return (addiImm << 20) | (rd << 15) | (rd << 7) | opc; } // addiw
    case 10: return (addiImm << 20) | (x0 << 15) | (rd << 7) | 0x13;          // li
    case 11: {
        if (rd == x0 || rd == sp) {
            u32 opc = addiImm ? 0x13 : 0x1F;
            return (addi16spImm << 20) | (rd << 15) | (rd << 7) | opc;
        }
        u32 opc = addiImm ? 0x37 : 0x3F;
        return (luiImm & 0xFFFFF000u) | (rd << 7) | opc;
    }
    case 12: {
        u32 srli = (shamt << 20) | (rs1p << 15) | (5 << 12) | (rs1p << 7) | 0x13;
        u32 srai = srli | (1u << 30);
        u32 andi = (addiImm << 20) | (rs1p << 15) | (7 << 12) | (rs1p << 7) | 0x13;
        static const u32 fn[8] = {0, 4, 6, 7, 0, 0, 2, 3};
        u32 funct = fn[(b(12) << 2) | B(6, 5)];
        u32 sub = B(6, 5) == 0 ? (1u << 30) : 0;
        u32 opc = b(12) ? 0x3B : 0x33;
        u32 rtype = ((rs2p << 20) | (rs1p << 15) | (funct << 12) | (rs1p << 7) | opc) | sub;
        switch (B(11, 10)) { case 0: return srli; case 1: return srai; case 2: return andi; default: return rtype; }
    }
    case 13: return jbits(x0);
    case 14: case 15: {
        u32 f3 = sel == 14 ? 0 : 1;
        return (((bImm >> 12) & 1) << 31) | (((bImm >> 5) & 0x3F) << 25) | (x0 << 20) | (rs1p << 15) | (f3 << 12) |
               (((bImm >> 1) & 0xF) << 8) | (((bImm >> 11) & 1) << 7) | 0x63;
    }
    // q2
    case 16: return (shamt << 20) | (rd << 15) | (1 << 12) | (rd << 7) | 0x13;   // slli
    case 17: return (ldspImm << 20) | (sp << 15) | (3 << 12) | (rd << 7) | 0x07; // fldsp
    case 18: { u32 lo = rd ? 0x03 : 0x1F; return (lwspImm << 20) | (sp << 15) | (2 << 12) | (rd << 7) | lo; } // lwsp
    case 19: { u32 lo = rd ? 0x03 : 0x1F; return (ldspImm << 20) | (sp << 15) | (3 << 12) | (rd << 7) | lo; } // ldsp
    case 20: {
        u32 mv = (rs2 << 20) | (x0 << 15) | (0 << 12) | (rd << 7) | 0x33;
        u32 add = (rs2 << 20) | (rd << 15) | (0 << 12) | (rd << 7) | 0x33;
        u32 jr = (rs2 << 20) | (rd << 15) | (0 << 12) | (x0 << 7) | 0x67;
        u32 reserved = ((jr >> 7) << 7) | 0x1F;
        u32 jr_reserved = rd ? jr : reserved;
        u32 jr_mv = rs2 ? mv : jr_reserved;
        u32 jalr = (rs2 << 20) | (rd << 15) | (0 << 12) | (ra << 7) | 0x67;
        u32 ebreak = (((jr >> 7) << 7) | 0x73) | (1u << 20);
        u32 jalr_ebreak = rd ? jalr : ebreak;
        u32 jalr_add = rs2 ? add : jalr_ebreak;
        return b(12) ? jalr_add : jr_mv;
    }
    case 21: return ((sdspImm >> 5) << 25) | (rs2 << 20) | (sp << 15) | (3 << 12) | ((sdspImm & 31) << 7) | 0x27; // fsdsp
    case 22: return ((swspImm >> 5) << 25) | (rs2 << 20) | (sp << 15) | (2 << 12) | ((swspImm & 31) << 7) | 0x23; // swsp
    case 23: return ((sdspImm >> 5) << 25) | (rs2 << 20) | (sp << 15) | (3 << 12) | ((sdspImm & 31) << 7) | 0x23; // sdsp
    default: return x;
    }
}
// ExpandRVC: Mux(rvc, expanded, inst)
static inline u32 expand_rvc(u32 inst) { return (inst & 3) != 3 ? rvc_expand(inst) : inst; }

enum { CFI_X = 0, CFI_BR = 1, CFI_JAL = 2, CFI_JALR = 3 };
struct BrSig {
    bool is_ret, is_call;
    u64 target;
    u32 cfi_type;
    bool sfb_valid;
    u32 sfb_bits;
    bool shadowable;
};
static inline BrSig branch_decode(u32 inst, u64 pc) {
    BrSig o;
    u32 opc = inst & 0x7F, f3 = (inst >> 12) & 7, f7 = inst >> 25;
    bool is_br = opc == 0x63 && f3 != 2 && f3 != 3;
    bool is_jal = opc == 0x6F;
    bool is_jalr = opc == 0x67 && f3 == 0;
    bool shad = false, has_rs2 = false;
    switch (opc) {
    case 0x13: // OP-IMM
        if (f3 == 1) shad = (inst >> 26) == 0;                         // SLLI (RV64: imm[11:6]=0)
        else if (f3 == 5) shad = (inst >> 26) == 0 || (inst >> 26) == 0x10; // SRLI/SRAI
        else shad = true;                                               // ADDI SLTI SLTIU XORI ORI ANDI
        break;
    case 0x1B: // OP-IMM-32
        if (f3 == 0) shad = true;
        else if (f3 == 1) shad = f7 == 0;
        else if (f3 == 5) shad = f7 == 0 || f7 == 0x20;
        break;
    case 0x3B: // OP-32
        has_rs2 = true;
        if (f3 == 0) shad = f7 == 0 || f7 == 0x20;
        else if (f3 == 1) shad = f7 == 0;
        else if (f3 == 5) shad = f7 == 0 || f7 == 0x20;
        break;
    case 0x37: shad = true; break; // LUI
    case 0x33: // OP
        has_rs2 = true;
        if (f7 == 0) shad = true;
        else if (f7 == 0x20) shad = f3 == 0 || f3 == 5;
        break;
    default: break;
    }
    u32 rd = (inst >> 7) & 31, rs1 = (inst >> 15) & 31;
    o.is_call = (is_jal || is_jalr) && rd == 1;
    o.is_ret = is_jalr && (rs1 & 0x1B) == 1 && rd == 0;
    if (is_br) {
        u64 imm = ((u64)bit(inst, 31) << 12) | ((u64)bit(inst, 7) << 11) | ((u64)bits(inst, 30, 25) << 5) | ((u64)bits(inst, 11, 8) << 1);
        o.target = (pc + sext(imm, 13)) & M40 & ~1ull;
    } else {
        u64 imm = ((u64)bit(inst, 31) << 20) | ((u64)bits(inst, 19, 12) << 12) | ((u64)bit(inst, 20) << 11) | ((u64)bits(inst, 30, 21) << 1);
        o.target = (pc + sext(imm, 21)) & M40 & ~1ull;
    }
    o.cfi_type = is_jalr ? CFI_JALR : is_jal ? CFI_JAL : is_br ? CFI_BR : CFI_X;
    u32 br_offset = (bit(inst, 7) << 11) | (bits(inst, 30, 25) << 5) | (bits(inst, 11, 8) << 1);
    o.sfb_valid = is_br && !bit(inst, 31) && br_offset != 0 && (br_offset >> 6) == 0;
    o.sfb_bits = br_offset & 0x3F;
    bool is_add = opc == 0x33 && f3 == 0 && f7 == 0;
    o.shadowable = shad && (!has_rs2 || rs1 == rd || (is_add && rs1 == 0));
    return o;
}


// Pure memo of expand_rvc + branch_decode keyed on the 32-bit fetch word; the target is
// stored as the sign-extended pc-relative offset (target = (pc + rel) & M40 & ~1).
struct DecEnt { u32 key; u32 exp; int32_t rel; uint8_t valid, cfi_type, flags, sfb_bits; };
struct DecodeCache {
    enum { N = 512 };
    DecEnt e[N];
    DecodeCache() { memset(e, 0, sizeof e); }
    static u32 slot(u32 x) { return (x ^ (x >> 10) ^ (x >> 20)) & (N - 1); }
    const DecEnt& get(u32 inst) {
        DecEnt& d = e[slot(inst)];
        if (__builtin_expect(d.valid && d.key == inst, 1)) return d;
        u32 x = expand_rvc(inst);
        BrSig b = branch_decode(x, 0);
        d.key = inst; d.exp = x; d.valid = 1; d.cfi_type = (uint8_t)b.cfi_type;
        d.flags = (uint8_t)((b.is_call ? 1 : 0) | (b.is_ret ? 2 : 0) | (b.sfb_valid ? 4 : 0));
        d.sfb_bits = (uint8_t)b.sfb_bits;
        u32 opc = x & 0x7F, f3 = (x >> 12) & 7;
        bool is_br = opc == 0x63 && f3 != 2 && f3 != 3;
        if (is_br) {
            u64 imm = ((u64)bit(x, 31) << 12) | ((u64)bit(x, 7) << 11) | ((u64)bits(x, 30, 25) << 5) | ((u64)bits(x, 11, 8) << 1);
            d.rel = (int32_t)sext(imm, 13);
        } else {
            u64 imm = ((u64)bit(x, 31) << 20) | ((u64)bits(x, 19, 12) << 12) | ((u64)bit(x, 20) << 11) | ((u64)bits(x, 30, 21) << 1);
            d.rel = (int32_t)sext(imm, 21);
        }
        return d;
    }
    // same result as { exp = expand_rvc(inst); dec = branch_decode(exp, pc); } for the fields the frontend uses
    void decode(u32 inst, u64 pc, u32& exp, BrSig& o) {
        const DecEnt& d = get(inst);
        exp = d.exp;
        o.cfi_type = d.cfi_type; o.is_call = d.flags & 1; o.is_ret = (d.flags >> 1) & 1; o.sfb_valid = (d.flags >> 2) & 1;
        o.sfb_bits = d.sfb_bits; o.target = (pc + (u64)(int64_t)d.rel) & M40 & ~1ull; o.shadowable = false;
    }
};

} // namespace fe
