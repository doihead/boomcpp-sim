#pragma once
#include "kernel/module.hh"
#include "FPUExeUnit_1_ports.hh"
#include "hf.hh"
#include "muladd.hh"

namespace fpux {
using hf::u128;
// ---- configuration (MediumBoomV3 "mega"); everything below derives from these
namespace params {
constexpr int maxBrCount = 20;        // br_mask width
constexpr int numRobEntries = 128;    // rob_idx width = log2Up(numRobEntries)
constexpr int numFpPhysRegisters = 128;
constexpr int dfmaLatency = 4;        // FPUUnit numStages
constexpr bool hasFDiv = false;       // FPUExeUnit(hasFDiv, hasFpiu) for this instance
constexpr bool hasFpiu = false;
}
struct Uop {
  uint16_t uopc = 0, fu_code = 0; uint32_t br_mask = 0;
  uint8_t rob_idx = 0, pdst = 0, dst_rtype = 0;
  bool is_amo = 0, uses_ldq = 0, uses_stq = 0, fp_val = 0;
};
static_assert(params::maxBrCount <= 32 && params::numRobEntries <= 256 && params::numFpPhysRegisters <= 256);
static inline u128 get65(const std::array<uint64_t, 2>& a) { return (u128)a[0] | ((u128)(a[1] & 1) << 64); }
static inline void set65(std::array<uint64_t, 2>& a, u128 v) { a[0] = (uint64_t)v; a[1] = (uint64_t)(v >> 64) & 1; }

// FPU ctrl decode (fpu.scala UOPCodeFPUDecoder, X=0)
struct Ctrl { bool ren2 = 0, ren3 = 0, swap23 = 0, toint = 0, fastpipe = 0, fma = 0, wflags = 0; int tin = 0, tout = 0; bool hit = 0; };
static inline Ctrl decode(unsigned u) {
  Ctrl c; c.hit = true;
  // tags: S=0 D=1
  switch (u) {
    case 82: c.toint = 1; break;                                   // FCLASS_S
    case 68: c.tout = 1; break;                                    // FMV_W_X
    case 70: c.tin = 1; c.toint = 1; break;                        // FMV_X_W
    case 76: break;                                                // FCVT_S_X
    case 78: c.toint = 1; c.wflags = 1; break;                     // FCVT_X_S
    case 80: c.ren2 = 1; c.toint = 1; c.wflags = 1; break;         // CMPR_S
    case 72: c.ren2 = 1; c.fastpipe = 1; break;                    // FSGNJ_S
    case 84: c.ren2 = 1; c.fastpipe = 1; c.wflags = 1; break;      // FMINMAX_S
    case 87: case 88: c.ren2 = 1; c.swap23 = 1; c.fma = 1; c.wflags = 1; break;
    case 89: c.ren2 = 1; c.fma = 1; c.wflags = 1; break;
    case 93: case 94: case 95: case 96: c.ren2 = 1; c.ren3 = 1; c.fma = 1; c.wflags = 1; break;
    case 83: c.tin = c.tout = 1; c.toint = 1; break;               // FCLASS_D
    case 69: c.tin = c.tout = 1; break;                            // FMV_D_X
    case 71: c.tin = c.tout = 1; c.toint = 1; break;               // FMV_X_D
    case 74: c.tin = 1; c.tout = 0; c.fastpipe = 1; c.wflags = 1; break; // FCVT_S_D
    case 75: c.tin = 0; c.tout = 1; c.fastpipe = 1; c.wflags = 1; break; // FCVT_D_S
    case 77: c.tin = c.tout = 1; c.wflags = 1; break;              // FCVT_D_X
    case 79: c.tin = c.tout = 1; c.toint = 1; c.wflags = 1; break; // FCVT_X_D
    case 81: c.tin = c.tout = 1; c.ren2 = 1; c.toint = 1; c.wflags = 1; break; // CMPR_D
    case 73: c.tin = c.tout = 1; c.ren2 = 1; c.fastpipe = 1; break; // FSGNJ_D
    case 85: c.tin = c.tout = 1; c.ren2 = 1; c.fastpipe = 1; c.wflags = 1; break;
    case 90: case 91: c.tin = c.tout = 1; c.ren2 = 1; c.swap23 = 1; c.fma = 1; c.wflags = 1; break;
    case 92: c.tin = c.tout = 1; c.ren2 = 1; c.fma = 1; c.wflags = 1; break;
    case 97: case 98: case 99: case 100: c.tin = c.tout = 1; c.ren2 = 1; c.ren3 = 1; c.fma = 1; c.wflags = 1; break;
    default: c.hit = false;
  }
  return c;
}
static inline unsigned fmaCmd(unsigned u) {
  switch (u) { case 88: case 91: case 94: case 98: return 1; case 95: case 99: return 3; case 96: case 100: return 2; default: return 0; }
}

} // namespace fpux

// FPUExeUnit without FDiv/FPIU (params::hasFDiv/hasFpiu false): fresp is the FPUUnit response.
struct FPUExeUnit_1Model : boomcpp::Module<FPUExeUnit_1Ports> {
  static_assert(!fpux::params::hasFDiv && !fpux::params::hasFpiu, "this model covers the FPU-only exe unit");
  static constexpr int NS = fpux::params::dfmaLatency;
  using u128 = hf::u128;
  using Uop = fpux::Uop;
  // ---- FPUUnit outer pipeline
  bool r_valid[NS];
  Uop r_uop[NS];
  // inner FPU result pipe: kind 0 none, 1 dfma, 2 sfma, 3 fpiu
  uint8_t ip_kind[NS]; u128 ip_data[NS]; uint8_t ip_exc[NS];
  // fpmu Pipe: valid + held bits
  bool mu_v[NS]; u128 mu_data[NS]; uint8_t mu_exc[NS]; bool mu_dbl[NS];

  void init() override {
    for (int i = 0; i < NS; i++) { r_valid[i] = 0; r_uop[i] = Uop(); ip_kind[i] = 0; ip_data[i] = 0; ip_exc[i] = 0; mu_v[i] = 0; mu_data[i] = 0; mu_exc[i] = 0; mu_dbl[i] = 0; }
  }

  Uop inUop() const {
    auto& i = ports.in; Uop u;
    u.uopc = i.io_req_bits_uop_uopc; u.fu_code = i.io_req_bits_uop_fu_code; u.br_mask = i.io_req_bits_uop_br_mask;
    u.rob_idx = i.io_req_bits_uop_rob_idx; u.pdst = i.io_req_bits_uop_pdst;
    u.dst_rtype = i.io_req_bits_uop_dst_rtype; u.is_amo = i.io_req_bits_uop_is_amo; u.uses_ldq = i.io_req_bits_uop_uses_ldq;
    u.uses_stq = i.io_req_bits_uop_uses_stq; u.fp_val = i.io_req_bits_uop_fp_val;
    return u;
  }
  bool killed(uint32_t m) const { return (ports.in.io_brupdate_b1_mispredict_mask & m) != 0; }
  uint32_t newMask(uint32_t m) const { return m & ~(uint32_t)ports.in.io_brupdate_b1_resolve_mask; }

  void evaluate() override {
    auto& o = ports.out;
    constexpr int L = NS - 1;
    bool fpu_valid = r_valid[L] && !killed(r_uop[L].br_mask);
    const Uop& fu = r_uop[L];
    u128 fpu_data; uint8_t fpu_exc;
    if (ip_kind[L] == 1) { fpu_data = hf::box(ip_data[L], true); fpu_exc = ip_exc[L]; }
    else if (ip_kind[L] == 2) { fpu_data = hf::box(ip_data[L], false); fpu_exc = ip_exc[L]; }
    else if (ip_kind[L] == 3) { fpu_data = ip_data[L]; fpu_exc = ip_exc[L]; }
    else { fpu_data = hf::box(mu_data[L], mu_dbl[L]); fpu_exc = mu_exc[L]; }
    bool fpu_fflags_valid = ip_kind[L] != 0 || mu_v[L];
    o.io_fresp_valid = fpu_valid && !(fu.fu_code >> 9 & 1);
    o.io_fresp_bits_uop_rob_idx = fu.rob_idx; o.io_fresp_bits_uop_pdst = fu.pdst; o.io_fresp_bits_uop_is_amo = fu.is_amo;
    o.io_fresp_bits_uop_uses_ldq = fu.uses_ldq; o.io_fresp_bits_uop_uses_stq = fu.uses_stq; o.io_fresp_bits_uop_dst_rtype = fu.dst_rtype;
    o.io_fresp_bits_uop_fp_val = fu.fp_val;
    fpux::set65(o.io_fresp_bits_data, fpu_data);
    // fflags = Mux(fpu_resp_val, fpu fflags, fdiv fflags (DontCare -> 0, valid false))
    o.io_fresp_bits_fflags_valid = fpu_valid && fpu_fflags_valid;
    o.io_fresp_bits_fflags_bits_uop_rob_idx = fpu_valid ? fu.rob_idx : 0;
    o.io_fresp_bits_fflags_bits_flags = fpu_valid ? fpu_exc : 0;
  }

  void latch() override {
    auto& i = ports.in;
    bool rst = i.reset;
    bool kill = i.io_req_bits_kill;
    Uop iu = inUop();
    // ---- inner FPU pipes (compute new stage-0 values)
    bool fpu_req = i.io_req_valid && ((i.io_req_bits_uop_fu_code >> 6 & 1) || (i.io_req_bits_uop_fu_code >> 9 & 1));
    uint8_t nk = 0; u128 nd = 0; uint8_t ne = 0;
    bool mv = false; u128 md = 0; uint8_t me = 0; bool mdbl = false;
    if (i.io_req_valid) {
      fpux::Ctrl c = fpux::decode(iu.uopc);
      unsigned rmf = i.io_req_bits_uop_imm_packed & 7;
      unsigned rm = rmf == 7 ? (unsigned)i.io_fcsr_rm : rmf;
      unsigned typ = (i.io_req_bits_uop_imm_packed >> 8) & 3;
      u128 rs1 = fpux::get65(i.io_req_bits_rs1_data), rs2 = fpux::get65(i.io_req_bits_rs2_data), rs3 = fpux::get65(i.io_req_bits_rs3_data);
      if (c.fma) {
        bool isD = c.tout == 1;
        hf::FT t = isD ? hf::D : hf::S;
        int ex = isD ? 1 : 0;
        u128 a = hf::unbox(rs1, c.tin, ex), b = hf::unbox(rs2, c.tin, ex), cc = hf::unbox(rs3, c.tin, ex);
        if (c.swap23) cc = b;
        if (c.swap23) b = (u128)1 << (t.sig + t.exp - 1);
        if (!(c.ren3 || c.swap23)) cc = (a ^ b) & ((u128)1 << (t.sig + t.exp));
        hf::RoundOut r = hf::mulAdd(a, b, cc, fpux::fmaCmd(iu.uopc), rm, t);
        nk = isD ? 1 : 2; nd = isD ? hf::sanitizeNaN_D(r.out) : r.out; ne = r.flags;
      }
      u128 in1 = hf::unbox(rs1, c.tin, -1), in2 = hf::unbox(rs2, c.tin, -1);
      if (c.toint && !c.fastpipe) {
        // FPToInt
        nk = 3;
        unsigned fmt = (c.tin == 0 ? 0 : 1); if (iu.uopc == 70) fmt = 0;
        u128 store;
        if (c.tout == 1) store = hf::ieeeBox(in1);
        else { u128 s = hf::ieeeBox(in1) & hf::mask(32); store = s | (s << 32); }
        uint64_t toint = (uint64_t)store; unsigned intType = fmt & 1; ne = 0;
        if (rm & 1) {
          uint64_t cl = c.tout == 1 ? hf::classify(in1, hf::D) : hf::classify(hf::unsafeConvert(in1, hf::D, hf::S), hf::S);
          toint = cl | ((toint >> 32) << 32);
          intType = 0;
        }
        if (c.wflags) {
          intType = 0;
          hf::Cmp cm = hf::compare(in1, in2, !(rm & 2));
          toint = (((~rm) & (((unsigned)cm.lt << 1) | (unsigned)cm.eq) & 3) ? 1 : 0) | ((toint >> 32) << 32);
          ne = cm.flags;
          if (!c.ren2) {
            unsigned cvtType = (typ >> 1) & 1; intType = cvtType;
            bool signedOut = !(typ & 1);
            hf::IntOut cv = hf::recToIN(in1, rm, signedOut, 64);
            toint = cv.out;
            ne = (((cv.flags >> 1) & 3) ? 0x10 : 0) | (cv.flags & 1);
            if (cvtType == 0) {
              hf::IntOut nw = hf::recToIN(in1, rm, signedOut, 32);
              bool excSign = hf::bit(in1, 64) && !hf::isNaN(in1, hf::D);
              uint64_t excOut = ((uint64_t)(signedOut == excSign) << 31) | (!excSign ? 0x7fffffffull : 0);
              bool invalid = (cv.flags >> 2 & 1) || (nw.flags >> 1 & 1);
              if (invalid) toint = ((cv.out >> 32) << 32) | excOut;
              ne = (invalid ? 0x10 : 0) | ((!invalid && (cv.flags & 1)) ? 1 : 0);
            }
          }
        }
        uint64_t r = intType ? toint : (uint64_t)(int64_t)(int32_t)(uint32_t)toint;
        nd = r;
      }
      if (c.fastpipe) {
        mv = true; mdbl = c.tout == 1;
        // FPToFP
        u128 signNum = (rm & 2) ? (in1 ^ in2) : ((rm & 1) ? ~in2 : in2);
        u128 fsg = ((u128)hf::bit(signNum, 64) << 64) | (in1 & hf::mask(64));
        u128 fdata = fsg; uint8_t fexc = 0;
        if (c.wflags) {
          hf::Cmp cm = hf::compare(in1, in2, !(rm & 2));
          bool lt = cm.lt || (hf::bit(in1, 64) && !hf::bit(in2, 64));
          bool n1 = hf::isNaN(in1, hf::D), n2 = hf::isNaN(in2, hf::D);
          bool inv = hf::isSNaN(in1, hf::D) || hf::isSNaN(in2, hf::D);
          bool isLHS = n2 || (((rm & 1) != (unsigned)lt) && !n1);
          fexc = inv ? 0x10 : 0;
          fdata = (n1 && n2) ? hf::qNaN(hf::D) : (isLHS ? in1 : in2);
        }
        u128 mdata = fdata; uint8_t mexc = fexc;
        if (c.tout == 0) mdata = ((fdata >> 33) << 33) | hf::unsafeConvert(fdata, hf::D, hf::S);
        if (c.wflags && !c.ren2) {
          u128 widened = hf::isNaN(in1, hf::D) ? hf::qNaN(hf::D) : in1;
          fdata = widened; fexc = hf::isSNaN(in1, hf::D) ? 0x10 : 0;
          mdata = fdata; mexc = fexc;
          if (c.tout == 0) mdata = ((fdata >> 33) << 33) | hf::unsafeConvert(fdata, hf::D, hf::S);
          if (c.tout == 0) {
            hf::RoundOut nr = hf::recDtoS(in1, rm, true);
            mdata = ((fdata >> 33) << 33) | nr.out; mexc = nr.flags;
          }
        }
        md = mdata; me = mexc;
      }
    }
    if (!fpu_req) { nk = 0; }
    // shift inner pipes (inner valids are not gated by the FPUUnit's kill; gated only by req.valid)
    for (int k = NS - 1; k > 0; k--) {
      ip_kind[k] = ip_kind[k - 1]; if (ip_kind[k - 1]) { ip_data[k] = ip_data[k - 1]; ip_exc[k] = ip_exc[k - 1]; }
      if (mu_v[k - 1]) { mu_data[k] = mu_data[k - 1]; mu_exc[k] = mu_exc[k - 1]; mu_dbl[k] = mu_dbl[k - 1]; }
      mu_v[k] = mu_v[k - 1];
    }
    ip_kind[0] = nk; if (nk) { ip_data[0] = nd; ip_exc[0] = ne; }
    mv = mv && fpu_req;
    mu_v[0] = mv; if (mv) { mu_data[0] = md; mu_exc[0] = me; mu_dbl[0] = mdbl; }

    // outer pipeline
    for (int k = NS - 1; k > 0; k--) {
      r_valid[k] = r_valid[k - 1] && !killed(r_uop[k - 1].br_mask) && !kill;
      r_uop[k] = r_uop[k - 1]; r_uop[k].br_mask = newMask(r_uop[k - 1].br_mask);
    }
    r_valid[0] = fpu_req && !killed(iu.br_mask) && !kill;
    r_uop[0] = iu; r_uop[0].br_mask = newMask(iu.br_mask);
    if (rst) for (int k = 0; k < NS; k++) r_valid[k] = 0;

  }
};
