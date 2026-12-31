"""VU1 instruction pairs: which registers they read and write, and how long the results take.

The same tables as decodeUpperUsage / decodeLowerUsage / decodeInstructionPair in
src/ps2xRuntime/src/lib/vu/ps2_vu1_core.cpp. The translated programs count cycles with them, so the two
must agree. Lane masks: x = 8, y = 4, z = 2, w = 1.
"""
from types import SimpleNamespace

NONE, FMAC, FDIV, EFU, LSU, IALU, BRANCH, XGKICK = range(8)
NOP_LOWER = 0x8000033C


def dest(i): return (i >> 21) & 0xF
def ft(i): return (i >> 16) & 0x1F
def fs(i): return (i >> 11) & 0x1F
def fd(i): return (i >> 6) & 0x1F
def vit(i): return (i >> 16) & 0xF
def vis(i): return (i >> 11) & 0xF
def vid(i): return (i >> 6) & 0xF
def special(i): return (i & 3) | ((i >> 4) & 0x7C)
def lane(component): return 8 >> component


def imm11(i):
    v = i & 0x7FF
    return v - 0x800 if v & 0x400 else v


class Usage:
    def __init__(self):
        self.vf_read = []       # [register, lanes], at most two
        self.vf_write = (0, 0)  # register, lanes
        self.vi_read = self.vi_write = 0  # register bits
        self.acc_read = self.acc_write = 0  # lanes
        self.latency = self.vf_latency = self.vi_latency = 0
        self.pipeline = NONE
        self.wait_q = self.wait_p = False
        self.delays_branch_read = False
        self.reserved = False

    def read_vf(self, reg, lanes):
        if not lanes:
            return
        for entry in self.vf_read:
            if entry[0] == reg:
                entry[1] |= lanes
                return
        if len(self.vf_read) < 2:
            self.vf_read.append([reg, lanes])

    def write_vf(self, reg, lanes):
        if reg and lanes:
            self.vf_write = (reg, lanes)

    def read_vi(self, reg):
        self.vi_read |= (1 << reg) & 0xFFFE

    def write_vi(self, reg):
        self.vi_write |= (1 << reg) & 0xFFFE

    def vf_read_lanes(self, reg):
        return next((lanes for r, lanes in self.vf_read if r == reg), 0)

    def set(self, pipeline, latency=0):
        self.pipeline, self.latency = pipeline, latency


ACC_READERS = {*range(0x08, 0x10), 0x21, 0x23, 0x25, 0x27, 0x29, 0x2D}


def decode_upper(up):
    u = Usage()
    u.set(FMAC, 4)
    op, d, s, t = up & 0x3F, dest(up), fs(up), ft(up)
    if op <= 0x2F:
        u.read_vf(s, d)
        u.write_vf(fd(up), d)
        if op <= 0x1B:
            u.read_vf(t, lane(op & 3))
        elif op >= 0x28:
            u.read_vf(t, 0xE if op == 0x2E else d)
        if op in ACC_READERS or op == 0x2E:
            u.acc_read = d
    elif op >= 0x3C:
        op = special(up)
        if op <= 0x0F or 0x18 <= op <= 0x1C or op == 0x1E or 0x20 <= op <= 0x2A or 0x2C <= op <= 0x2E:
            u.read_vf(s, d)
            if op <= 0x1B:
                u.read_vf(t, lane(op & 3))
            elif op >= 0x28:
                u.read_vf(t, 0xE if op == 0x2E else d)
            u.acc_write = d
            if op in ACC_READERS:
                u.acc_read = d
        elif 0x10 <= op <= 0x17 or op == 0x1D:
            u.read_vf(s, d)
            u.write_vf(t, d)
        elif op == 0x1F:  # CLIP
            u.read_vf(s, 0xE)
            u.read_vf(t, 0x1)
        elif op not in (0x2F, 0x30):
            u.reserved = True
    else:
        u.reserved = True
    return u


EFU_LATENCY = {0x70: 11, 0x71: 18, 0x72: 18, 0x73: 24, 0x74: 54, 0x75: 54, 0x76: 12, 0x77: 18, 0x78: 12,
               0x79: 29, 0x7A: 12, 0x7C: 54, 0x7D: 44}
EFU_LANES = {0x70: 0xE, 0x71: 0xE, 0x72: 0xE, 0x73: 0xE, 0x74: 0xC, 0x75: 0xA, 0x76: 0xF}


def decode_lower(lo):
    u = Usage()
    if lo in (0, NOP_LOWER):
        return u
    hi, d = (lo >> 25) & 0x7F, dest(lo)
    vf_t, vf_s, vi_t, vi_s = ft(lo), fs(lo), vit(lo), vis(lo)
    lane_s, lane_t = lane((lo >> 21) & 3), lane((lo >> 23) & 3)
    if hi != 0x40:
        if hi == 0x00:  # LQ
            u.set(LSU, 4); u.read_vi(vi_s); u.write_vf(vf_t, d)
        elif hi == 0x01:  # SQ
            u.set(LSU, 1); u.read_vi(vi_t); u.read_vf(vf_s, d)
        elif hi == 0x04:  # ILW
            u.set(LSU, 4); u.read_vi(vi_s); u.write_vi(vi_t)
        elif hi == 0x05:  # ISW
            u.set(LSU, 1); u.read_vi(vi_s); u.read_vi(vi_t)
        elif hi in (0x08, 0x09):  # IADDIU ISUBIU
            u.set(IALU, 1); u.delays_branch_read = True; u.read_vi(vi_s); u.write_vi(vi_t)
        elif hi in (0x10, 0x12, 0x13):  # FCEQ FCAND FCOR
            u.set(IALU, 1); u.write_vi(1)
        elif hi in (0x11, 0x15):  # FCSET FSSET
            u.set(FMAC, 4)
        elif hi in (0x14, 0x16, 0x17, 0x1C):  # FSEQ FSAND FSOR FCGET
            u.set(IALU, 1); u.write_vi(vi_t)
        elif hi in (0x18, 0x1A, 0x1B):  # FMEQ FMAND FMOR
            u.set(IALU, 1); u.read_vi(vi_s); u.write_vi(vi_t)
        elif hi == 0x20:  # B
            u.set(BRANCH)
        elif hi == 0x21:  # BAL
            u.set(BRANCH, 1); u.write_vi(vi_t)
        elif hi == 0x24:  # JR
            u.set(BRANCH); u.read_vi(vi_s)
        elif hi == 0x25:  # JALR
            u.set(BRANCH, 1); u.read_vi(vi_s); u.write_vi(vi_t)
        elif hi in (0x28, 0x29):  # IBEQ IBNE
            u.set(BRANCH); u.read_vi(vi_s); u.read_vi(vi_t)
        elif 0x2C <= hi <= 0x2F:  # IBLTZ IBGTZ IBLEZ IBGEZ
            u.set(BRANCH); u.read_vi(vi_s)
        else:
            u.reserved = True
        return u
    op = lo & 0x3F
    if op in (0x30, 0x31, 0x34, 0x35):  # IADD ISUB IAND IOR
        u.set(IALU, 1); u.delays_branch_read = True; u.read_vi(vi_s); u.read_vi(vi_t); u.write_vi(vid(lo))
        return u
    if op == 0x32:  # IADDI
        u.set(IALU, 1); u.delays_branch_read = True; u.read_vi(vi_s); u.write_vi(vi_t)
        return u
    if op < 0x3C:
        u.reserved = True
        return u
    op = special(lo)
    if op in (0x30, 0x31):  # MOVE MR32
        u.set(FMAC, 4); u.read_vf(vf_s, 0xF if op == 0x31 else d); u.write_vf(vf_t, d)
    elif op in (0x34, 0x36):  # LQI LQD
        u.set(LSU, 4); u.vi_latency = 1; u.delays_branch_read = True
        u.read_vi(vi_s); u.write_vi(vi_s); u.write_vf(vf_t, d)
    elif op in (0x35, 0x37):  # SQI SQD
        u.set(LSU, 1); u.delays_branch_read = True; u.read_vi(vi_t); u.write_vi(vi_t); u.read_vf(vf_s, d)
    elif op == 0x38:  # DIV
        u.set(FDIV, 7); u.read_vf(vf_s, lane_s); u.read_vf(vf_t, lane_t)
    elif op == 0x39:  # SQRT
        u.set(FDIV, 7); u.read_vf(vf_t, lane_t)
    elif op == 0x3A:  # RSQRT
        u.set(FDIV, 13); u.read_vf(vf_s, lane_s); u.read_vf(vf_t, lane_t)
    elif op == 0x3B:  # WAITQ
        u.set(FDIV); u.wait_q = True
    elif op == 0x3C:  # MTIR
        u.set(IALU, 1); u.delays_branch_read = True; u.read_vf(vf_s, lane_s); u.write_vi(vi_t)
    elif op == 0x3D:  # MFIR
        u.set(FMAC, 4); u.read_vi(vi_s); u.write_vf(vf_t, d)
    elif op == 0x3E:  # ILWR
        u.set(LSU, 4); u.read_vi(vi_s); u.write_vi(vi_t)
    elif op == 0x3F:  # ISWR
        u.set(LSU, 1); u.read_vi(vi_s); u.read_vi(vi_t)
    elif op in (0x40, 0x41, 0x64):  # RNEXT RGET MFP
        u.set(FMAC, 4); u.write_vf(vf_t, d)
    elif op in (0x42, 0x43):  # RINIT RXOR
        u.set(IALU, 1); u.read_vf(vf_s, lane_s)
    elif op in (0x68, 0x69):  # XTOP XITOP
        u.set(IALU, 1); u.write_vi(vi_t)
    elif op == 0x6C:  # XGKICK
        u.set(XGKICK, 2); u.read_vi(vi_s)
    elif op in EFU_LATENCY:
        u.set(EFU, EFU_LATENCY[op]); u.read_vf(vf_s, EFU_LANES.get(op, lane_s))
    elif op == 0x7B:  # WAITP
        u.set(EFU); u.wait_p = True
    else:
        u.reserved = True
    return u


def decode_pair(lower, upper):
    p = SimpleNamespace(lower=lower, upper=upper, i=bool(upper >> 31), e=bool(upper & 1 << 30),
                        d=bool(upper & 1 << 28), t=bool(upper & 1 << 27))
    p.U = decode_upper(upper)
    p.L = Usage() if p.i else decode_lower(lower)
    # Both halves write the same VF register: the upper one wins.
    p.lower_vf = p.L.vf_write[0]
    if p.lower_vf == p.U.vf_write[0]:
        p.lower_vf = 0
    return p


def is_fmac(upper):
    """Upper instructions that calculate with the flags (fmacKind in vu1_aot_rt.h)."""
    op = upper & 0x3F
    if op >= 0x3C:
        op = special(upper)
    return op <= 0x0F or 0x18 <= op <= 0x1C or op == 0x1E or 0x20 <= op <= 0x2A or 0x2C <= op <= 0x2E
