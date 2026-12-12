#!/usr/bin/env python3
"""A small assembler for the ADSP-2147x SHARC (the IC-705's main DSP), own code.

It writes 48-bit ISA instructions. The syntax is the one the upstream
disassembler prints (.upstream/reference/tools/sharc_dis.py), and the field
layouts are those it decodes (from the SHARC Processor Programming Reference,
rev 2.4, chapters 10 and 12). tools/sharc/test_sharc_asm.py checks the
assembler against that disassembler: every 48-bit instruction of a SHARC
image is decoded to text and must assemble back to the same word.

Source:
    ; comment             // comment too
    name:                  a label: the address of the next instruction or word
    .equ NAME, expr        a constant
    .code ADDR             instructions from instruction address ADDR (block 0
                           starts at 0x8C000)
    .data ADDR             32-bit words from normal-word address ADDR
    .word expr, ...        data words (in .data)
    .zero N                N zero words (in .data)
    .float x, ...          IEEE single data words (in .data)
    .ins expr              a raw 48-bit instruction word (in .code)
    instruction            one per line; a ";" between instructions on a line
                           is a comment, so put each on its own line

Expressions are Python expressions over numbers, labels and .equ names.

Instructions (all as the disassembler prints them), with IF cond where the
type takes one:
    Ureg = expr                          type 17
    Ureg = DM(expr) / DM(expr) = Ureg    type 14 (PM too; (LW))
    Ureg = Ureg                          type 5 (+ compute)
    compute                              type 2
    compute, Ureg = DM(Ii,Mm)            type 3 (DM(Mm,Ii) post-modify order
                                         as the disassembler shows it)
    compute, R = DM(Ii,Mm), R = PM(Ij,Mk)  type 1
    R = DM(Ii,expr6) / DM(Ii,expr6) = R  type 4
    DM(Ii,Mm) = expr                     type 16
    Ureg = DM(expr,Ii) / DM(expr,Ii) = Ureg  type 15
    R = LSHIFT R BY expr (and the other immediate shifts)  type 6
    MODIFY(Ii,Mm), compute               type 7
    MODIFY(Ii,expr) / BITREV(Ii,expr)    type 19
    JUMP / CALL expr [(DB, LA, CI)]      type 8 (absolute)
    JUMP / CALL (Mm,Ii) [(DB)]           type 9
    RTS / RTI [(DB)] [, compute]         type 11
    LCNTR = expr|Ureg, DO label UNTIL LCE  type 12
    DO label UNTIL cond                  type 13
    BIT SET|CLR|TGL|TST|XOR Sreg expr    type 18
    PUSH LOOP, POP STS, ... FLUSH CACHE  type 20
    NOP, IDLE                            types 21, 22

Output: a list of (address, kind, value) records, kind 'i' (48-bit
instruction at an instruction address) or 'd' (32-bit word at a normal-word
address); sharc_boot.py turns them into a boot stream.
"""
import re
import struct
import sys

COND = ['EQ', 'LT', 'LE', 'AC', 'AV', 'MV', 'MS', 'SV', 'SZ', 'FLAG0_IN', 'FLAG1_IN',
        'FLAG2_IN', 'FLAG3_IN', 'TF', 'BM', 'NOT LCE',
        'NE', 'GE', 'GT', 'NOT AC', 'NOT AV', 'NOT MV', 'NOT MS', 'NOT SV', 'NOT SZ',
        'NOT FLAG0_IN', 'NOT FLAG1_IN', 'NOT FLAG2_IN', 'NOT FLAG3_IN', 'NOT TF', 'NOT BM',
        'TRUE']
TERM = COND[:15] + ['LCE'] + COND[16:31] + ['FOREVER']
UREG_G6 = ['FADDR', 'DADDR', '?6.2', 'PC', 'PCSTK', 'PCSTKP', 'LADDR', 'CURLCNTR', 'LCNTR',
           'EMUCLK', 'EMUCLK2', 'PX', 'PX1', 'PX2', 'TPERIOD', 'TCOUNT']
UREG_G7 = ['USTAT1', 'USTAT2', 'MODE1', 'MMASK', 'MODE2', 'FLAGS', 'ASTATX', 'ASTATY',
           'STKYX', 'STKYY', 'IRPTL', 'IMASK', 'IMASKP', 'LIRPTL', 'USTAT3', 'USTAT4']


class AsmError(Exception):
    pass


def ureg_code(name):
    """The 7-bit universal register code of name, or None."""
    name = name.strip().upper()
    m = re.fullmatch(r'([RIMLBSF])(\d+)', name)
    if m and int(m.group(2)) < 16:
        g = 'RIMLBS'.find(m.group(1)) if m.group(1) != 'F' else 0
        return g << 4 | int(m.group(2))
    if name in UREG_G6:
        return 0x60 | UREG_G6.index(name)
    if name in UREG_G7:
        return 0x70 | UREG_G7.index(name)
    return None


# ------------------------------------------------------------------ compute field
# templates as the disassembler prints them; {n} {x} {y} register numbers
ALU = {0x01: 'R{n} = R{x} + R{y}', 0x02: 'R{n} = R{x} - R{y}', 0x05: 'R{n} = R{x} + R{y} + CI',
       0x06: 'R{n} = R{x} - R{y} + CI - 1', 0x09: 'R{n} = (R{x} + R{y})/2',
       0x0A: 'COMP(R{x}, R{y})', 0x0B: 'COMPU(R{x}, R{y})', 0x25: 'R{n} = R{x} + CI',
       0x26: 'R{n} = R{x} + CI - 1', 0x29: 'R{n} = R{x} + 1', 0x2A: 'R{n} = R{x} - 1',
       0x22: 'R{n} = -R{x}', 0x30: 'R{n} = ABS R{x}', 0x21: 'R{n} = PASS R{x}',
       0x40: 'R{n} = R{x} AND R{y}', 0x41: 'R{n} = R{x} OR R{y}', 0x42: 'R{n} = R{x} XOR R{y}',
       0x43: 'R{n} = NOT R{x}', 0x61: 'R{n} = MIN(R{x}, R{y})', 0x62: 'R{n} = MAX(R{x}, R{y})',
       0x63: 'R{n} = CLIP R{x} BY R{y}',
       0x81: 'F{n} = F{x} + F{y}', 0x82: 'F{n} = F{x} - F{y}', 0x91: 'F{n} = ABS (F{x} + F{y})',
       0x92: 'F{n} = ABS (F{x} - F{y})', 0x89: 'F{n} = (F{x} + F{y})/2', 0x8A: 'COMP(F{x}, F{y})',
       0xA2: 'F{n} = -F{x}', 0xB0: 'F{n} = ABS F{x}', 0xA1: 'F{n} = PASS F{x}',
       0xA5: 'F{n} = RND F{x}', 0xBD: 'F{n} = SCALB F{x} BY R{y}', 0xAD: 'R{n} = MANT F{x}',
       0xC1: 'R{n} = LOGB F{x}', 0xD9: 'R{n} = FIX F{x} BY R{y}', 0xC9: 'R{n} = FIX F{x}',
       0xDD: 'R{n} = TRUNC F{x} BY R{y}', 0xCD: 'R{n} = TRUNC F{x}',
       0xDA: 'F{n} = FLOAT R{x} BY R{y}', 0xCA: 'F{n} = FLOAT R{x}', 0xC4: 'F{n} = RECIPS F{x}',
       0xC5: 'F{n} = RSQRTS F{x}', 0xE0: 'F{n} = F{x} COPYSIGN F{y}',
       0xE1: 'F{n} = MIN(F{x}, F{y})', 0xE2: 'F{n} = MAX(F{x}, F{y})',
       0xE3: 'F{n} = CLIP F{x} BY F{y}'}
SHIFT = {0x00: 'R{n} = LSHIFT R{x} BY {y}', 0x20: 'R{n} = R{n} OR LSHIFT R{x} BY {y}',
         0x04: 'R{n} = ASHIFT R{x} BY {y}', 0x24: 'R{n} = R{n} OR ASHIFT R{x} BY {y}',
         0x08: 'R{n} = ROT R{x} BY {y}', 0xC4: 'R{n} = BCLR R{x} BY {y}',
         0xC0: 'R{n} = BSET R{x} BY {y}', 0xC8: 'R{n} = BTGL R{x} BY {y}',
         0xCC: 'BTST R{x} BY {y}', 0x44: 'R{n} = FDEP R{x} BY {y}',
         0x4C: 'R{n} = FDEP R{x} BY {y} (SE)', 0x64: 'R{n} = R{n} OR FDEP R{x} BY {y}',
         0x6C: 'R{n} = R{n} OR FDEP R{x} BY {y} (SE)', 0x40: 'R{n} = FEXT R{x} BY {y}',
         0x48: 'R{n} = FEXT R{x} BY {y} (SE)', 0x80: 'R{n} = EXP R{x}',
         0x84: 'R{n} = EXP R{x} (EX)', 0x88: 'R{n} = LEFTZ R{x}', 0x8C: 'R{n} = LEFTO R{x}',
         0x90: 'R{n} = FPACK F{x}', 0x94: 'F{n} = FUNPACK R{x}'}
MF = {0x04: ('R{m} = R{xm} * R{ym} (SSFR)', 'R{a} = R{xa} + R{ya}'),
      0x05: ('R{m} = R{xm} * R{ym} (SSFR)', 'R{a} = R{xa} - R{ya}'),
      0x06: ('R{m} = R{xm} * R{ym} (SSFR)', 'R{a} = (R{xa} + R{ya})/2'),
      0x08: ('MRF = MRF + R{xm} * R{ym} (SSF)', 'R{a} = R{xa} + R{ya}'),
      0x09: ('MRF = MRF + R{xm} * R{ym} (SSF)', 'R{a} = R{xa} - R{ya}'),
      0x0A: ('MRF = MRF + R{xm} * R{ym} (SSF)', 'R{a} = (R{xa} + R{ya})/2'),
      0x0C: ('R{m} = MRF + R{xm} * R{ym} (SSFR)', 'R{a} = R{xa} + R{ya}'),
      0x0D: ('R{m} = MRF + R{xm} * R{ym} (SSFR)', 'R{a} = R{xa} - R{ya}'),
      0x0E: ('R{m} = MRF + R{xm} * R{ym} (SSFR)', 'R{a} = (R{xa} + R{ya})/2'),
      0x10: ('MRF = MRF - R{xm} * R{ym} (SSF)', 'R{a} = R{xa} + R{ya}'),
      0x11: ('MRF = MRF - R{xm} * R{ym} (SSF)', 'R{a} = R{xa} - R{ya}'),
      0x12: ('MRF = MRF - R{xm} * R{ym} (SSF)', 'R{a} = (R{xa} + R{ya})/2'),
      0x14: ('R{m} = MRF - R{xm} * R{ym} (SSFR)', 'R{a} = R{xa} + R{ya}'),
      0x15: ('R{m} = MRF - R{xm} * R{ym} (SSFR)', 'R{a} = R{xa} - R{ya}'),
      0x16: ('R{m} = MRF - R{xm} * R{ym} (SSFR)', 'R{a} = (R{xa} + R{ya})/2'),
      0x18: ('F{m} = F{xm} * F{ym}', 'F{a} = F{xa} + F{ya}'),
      0x19: ('F{m} = F{xm} * F{ym}', 'F{a} = F{xa} - F{ya}'),
      0x1A: ('F{m} = F{xm} * F{ym}', 'F{a} = FLOAT R{xa} BY R{ya}'),
      0x1B: ('F{m} = F{xm} * F{ym}', 'R{a} = FIX F{xa} BY R{ya}'),
      0x1C: ('F{m} = F{xm} * F{ym}', 'F{a} = (F{xa} + F{ya})/2'),
      0x1D: ('F{m} = F{xm} * F{ym}', 'F{a} = ABS F{xa}'),
      0x1E: ('F{m} = F{xm} * F{ym}', 'F{a} = MAX(F{xa}, F{ya})'),
      0x1F: ('F{m} = F{xm} * F{ym}', 'F{a} = MIN(F{xa}, F{ya})')}


def template_re(t, groups):
    """A regex for template t; each {name} in groups becomes (?P<name>\\d+)."""
    out, i = '', 0
    for m in re.finditer(r'\{(\w+)\}', t):
        out += re.escape(t[i:m.start()]).replace(r'\ ', r'\s*')
        name = m.group(1)
        out += f'(?P<{name}>\\d+)' if name in groups else re.escape('{' + name + '}')
        i = m.end()
    out += re.escape(t[i:]).replace(r'\ ', r'\s*')
    return re.compile(out.replace(r'\s*\s*', r'\s*') + '$', re.I)


def _norm(s):
    return re.sub(r'\s+', ' ', s.strip())


# a few names templates do not use twice: a template that names n twice (R{n} OR ...)
# must have both the same; the regex repeats the group name, so rename the second
def _dedupe(t):
    seen, out, i = set(), '', 0
    for m in re.finditer(r'\{(\w+)\}', t):
        name = m.group(1)
        out += t[i:m.start()]
        if name in seen:
            out += '{' + name + '_2}'
        else:
            out += '{' + name + '}'
            seen.add(name)
        i = m.end()
    return out + t[i:]


SINGLE = []                                       # (regex, encoder) for single-function ops
for op, t in ALU.items():
    t2 = _dedupe(t)
    SINGLE.append((template_re(t2, {'n', 'x', 'y', 'n_2'}), (0, op)))
for op, t in SHIFT.items():
    t2 = _dedupe(t.replace('{y}', 'R{y}'))
    SINGLE.append((template_re(t2, {'n', 'x', 'y', 'n_2'}), (2, op)))
# longer templates first, so "R1 = R2 + R3 + CI" is not taken for "R1 = R2 + R3"
SINGLE.sort(key=lambda e: -len(e[0].pattern))

MFS = []
for op, (p, q) in MF.items():
    r = template_re(p + ', ' + q, {'m', 'xm', 'ym', 'a', 'xa', 'ya'})
    MFS.append((r, op))
DUAL_MUL = template_re('R{m} = R{xm} * R{ym} (SSFR), R{a} = R{xa} + R{ya}, R{s} = R{xa_2} - R{ya_2}',
                       {'m', 'xm', 'ym', 'a', 'xa', 'ya', 's', 'xa_2', 'ya_2'})
DUAL_MUL_F = template_re('F{m} = F{xm} * F{ym}, F{a} = F{xa} + F{ya}, F{s} = F{xa_2} - F{ya_2}',
                         {'m', 'xm', 'ym', 'a', 'xa', 'ya', 's', 'xa_2', 'ya_2'})
DUAL = template_re('R{a} = R{x} + R{y}, R{s} = R{x_2} - R{y_2}', {'a', 'x', 'y', 's', 'x_2', 'y_2'})
DUAL_F = template_re('F{a} = F{x} + F{y}, F{s} = F{x_2} - F{y_2}', {'a', 'x', 'y', 's', 'x_2', 'y_2'})


def _mul_encode(s):
    """The multiplier op (CU 1) for s, as (op, n, x, y), or None."""
    s = _norm(s).upper()
    m = re.fullmatch(r'F(\d+) = F(\d+) \* F(\d+)', s)
    if m:
        return 0x30, int(m.group(1)), int(m.group(2)), int(m.group(3))
    if s == 'MRF = 0':
        return 0x14, 0, 0, 0
    if s == 'MRB = 0':
        return 0x16, 0, 0, 0
    m = re.fullmatch(r'(R\d+|MRF|MRB) = (?:(MRF|MRB) ([+-]) )?R(\d+) \* R(\d+) \(([SU])([SU])([FI])(R?)\)', s)
    if m:
        d, acc, sign, x, y, xs, ys, fi, rnd = m.groups()
        op = (1 << 6 if not acc else (2 if sign == '+' else 3) << 6)
        op |= (ys == 'S') << 5 | (xs == 'S') << 4 | (fi == 'F') << 3 | (rnd == 'R')
        if d.startswith('R'):
            dst, n = (0 if not acc else (0 if acc == 'MRF' else 1)), int(d[1:])
        else:
            dst, n = (2 if d == 'MRF' else 3), 0
            if acc and acc != d:
                raise AsmError('multiply-accumulate into the other MR')
        return op | dst << 1, n, int(x), int(y)
    m = re.fullmatch(r'(R\d+|MRF|MRB) = (SAT|RND) (MRF|MRB)', s)
    if m:
        d, kind, acc = m.groups()
        base = 0x00 if kind == 'SAT' else 0x10
        if d.startswith('R'):
            dst, n = (0 if acc == 'MRF' else 1), int(d[1:])
        else:
            dst, n = (2 if d == 'MRF' else 3), 0
        return base | dst << 1, n, 0, 0
    return None


def compute(s):
    """The 23-bit COMPUTE field of s ('' = none)."""
    s = _norm(s)
    if not s:
        return 0
    for rx, fl in ((DUAL_MUL, 0), (DUAL_MUL_F, 1)):
        m = rx.match(s)
        if m:
            g = {k: int(v) for k, v in m.groupdict().items()}
            if g['xa'] != g['xa_2'] or g['ya'] != g['ya_2']:
                raise AsmError(f'dual add/subtract needs the same operands: {s}')
            return _mf_regs(g, 1 << 22 | (2 | fl) << 20 | g['s'] << 16)
    for rx, op in MFS:
        m = rx.match(s)
        if m:
            g = {k: int(v) for k, v in m.groupdict().items()}
            return _mf_regs(g, 1 << 22 | op << 16)
    for rx, fl in ((DUAL, 0), (DUAL_F, 1)):
        m = rx.match(s)
        if m:
            g = {k: int(v) for k, v in m.groupdict().items()}
            if g['x'] != g['x_2'] or g['y'] != g['y_2']:
                raise AsmError(f'dual add/subtract needs the same operands: {s}')
            return (0xF if fl else 0x7) << 16 | g['s'] << 12 | g['a'] << 8 | g['x'] << 4 | g['y']
    mul = _mul_encode(s)
    if mul:
        op, n, x, y = mul
        return 1 << 20 | op << 12 | n << 8 | x << 4 | y
    for rx, (cu, op) in SINGLE:
        m = rx.match(s)
        if m:
            g = {k: int(v) for k, v in m.groupdict().items()}
            if 'n_2' in g and g['n_2'] != g['n']:
                raise AsmError(f'{s}: both registers must be the same')
            return cu << 20 | op << 12 | g.get('n', 0) << 8 | g.get('x', 0) << 4 | g.get('y', 0)
    raise AsmError(f'unknown compute: {s}')


def _mf_regs(g, c):
    xm, ym, xa, ya = g['xm'], g['ym'], g['xa'], g['ya']
    if not (xm < 4 and 4 <= ym < 8 and 8 <= xa < 12 and 12 <= ya < 16):
        raise AsmError('multifunction inputs: Xm R0-3, Ym R4-7, Xa R8-11, Ya R12-15')
    return c | g['m'] << 12 | g['a'] << 8 | xm << 6 | (ym - 4) << 4 | (xa - 8) << 2 | (ya - 12)


# ------------------------------------------------------------------ instructions
def split_top(s):
    """Split on commas outside parentheses."""
    out, depth, cur = [], 0, ''
    for ch in s:
        if ch == '(':
            depth += 1
        elif ch == ')':
            depth -= 1
        if ch == ',' and depth == 0:
            out.append(cur.strip())
            cur = ''
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


class Assembler:
    def __init__(self):
        self.sym = {}
        self.out = []                                 # (addr, kind, value, line)

    def value(self, e, pc=0):
        e = e.strip()
        env = dict(self.sym)
        env['__pc'] = pc
        try:
            return int(eval(e, {'__builtins__': {}}, env))
        except Exception as ex:
            raise AsmError(f'bad expression {e!r}: {ex}')

    def ins(self, text, pc):
        """The 48-bit word for one instruction at instruction address pc."""
        s = _norm(text)
        u = s.upper()
        cond = 31
        m = re.match(r'IF ((?:NOT )?[A-Z0-9_]+) (.*)$', u)
        if m and m.group(1) in COND:
            cond = COND.index(m.group(1))
            s = s[m.start(2):]
            u = s.upper()
        cbits = cond << 33

        if u == 'NOP':
            return 0
        if u == 'IDLE':
            return 0x008000000000
        # type 20
        names = {'PUSH LOOP': 39, 'POP LOOP': 38, 'PUSH STS': 37, 'POP STS': 36,
                 'PUSH PCSTK': 35, 'POP PCSTK': 34, 'FLUSH CACHE': 33}
        parts = [p.strip() for p in u.split(',')]
        if all(p in names for p in parts):
            w = 0b10111 << 40
            for p in parts:
                w |= 1 << names[p]
            return w
        # type 18: BIT op Sreg data
        m = re.fullmatch(r'BIT (SET|CLR|TGL|TST|XOR) (\w+) (.+)', u)
        if m:
            bop = {'SET': 0, 'CLR': 1, 'TGL': 2, 'TST': 4, 'XOR': 5}[m.group(1)]
            if m.group(2) not in UREG_G7:
                raise AsmError(f'not a system register: {m.group(2)}')
            return (0b10100 << 40 | bop << 37 | UREG_G7.index(m.group(2)) << 32
                    | self.value(s[m.start(3):], pc) & 0xFFFFFFFF)
        # type 12/13: loops
        m = re.fullmatch(r'LCNTR = (.+), DO (.+) UNTIL LCE', s, re.I)
        if m:
            end = self.value(m.group(2), pc) - pc
            r = ureg_code(m.group(1))
            if r is not None:
                return 0b01101 << 40 | r << 32 | end & 0xFFFFFF
            n = self.value(m.group(1), pc)
            if not 0 <= n < 0x10000:
                raise AsmError('LCNTR immediate is 16 bits')
            return 0b01100 << 40 | n << 24 | end & 0xFFFFFF
        m = re.fullmatch(r'DO (.+) UNTIL ((?:NOT )?\w+)', s, re.I)
        if m:
            t = m.group(2).upper()
            return 0b01110 << 40 | TERM.index(t) << 33 | (self.value(m.group(1), pc) - pc) & 0xFFFFFF
        # types 8 / 9: jumps and calls
        m = re.fullmatch(r'(JUMP|CALL) (\(M(\d+),\s*I(\d+)\)|[^(]+?)\s*(\((?:DB|LA|CI)(?:, ?(?:DB|LA|CI))*\))?'
                         r'(?:, (ELSE )?(.*))?', s, re.I)
        if m:
            call = m.group(1).upper() == 'CALL'
            fl = (m.group(5) or '').upper()
            j, a, ci = 'DB' in fl, 'LA' in fl, 'CI' in fl
            c = compute(m.group(7) or '')
            if m.group(3):                              # (Mm,Ii): type 9 indirect
                mm, ii = int(m.group(3)), int(m.group(4))
                if not (8 <= mm < 16 and 8 <= ii < 16):
                    raise AsmError('indirect jumps use M8-15, I8-15')
                return (0b01000 << 40 | call << 39 | a << 38 | cbits | (ii - 8) << 30
                        | (mm - 8) << 27 | j << 26 | bool(m.group(6)) << 25 | ci << 24 | c)
            if c or m.group(6):                         # type 9 relative: 6-bit offset
                off = self.value(m.group(2), pc) - pc
                if not -32 <= off < 32:
                    raise AsmError('a jump with a compute reaches only 32 instructions')
                return (0b01001 << 40 | call << 39 | a << 38 | cbits | (off & 63) << 27
                        | j << 26 | bool(m.group(6)) << 25 | ci << 24 | c)
            return (0b00110 << 40 | call << 39 | a << 38 | cbits | j << 26 | ci << 24
                    | self.value(m.group(2), pc) & 0xFFFFFF)
        m = re.fullmatch(r'(RTS|RTI)\s*(\((?:DB|LR)(?:, ?(?:DB|LR))*\))?(?:, (ELSE )?(.*))?', s, re.I)
        if m:
            fl = (m.group(2) or '').upper()
            return ((0b01010 if m.group(1).upper() == 'RTS' else 0b01011) << 40 | cbits
                    | ('DB' in fl) << 26 | bool(m.group(3)) << 25 | ('LR' in fl) << 24
                    | compute(m.group(4) or ''))
        # type 19: MODIFY / BITREV with an immediate
        m = re.fullmatch(r'(?:I(\d+) = )?(MODIFY|BITREV)\(I(\d+),\s*([^M].*)\)', s, re.I)
        if m and not re.fullmatch(r'M\d+', m.group(4).strip(), re.I):
            isrc = int(m.group(3))
            idst = int(m.group(1)) if m.group(1) else isrc
            g = isrc >= 8
            if (idst >= 8) != g:
                raise AsmError('MODIFY keeps to one DAG')
            return (0b10110 << 40 | (m.group(2).upper() == 'BITREV') << 39 | g << 38
                    | ((isrc ^ idst) & 7) << 35 | (isrc & 7) << 32
                    | self.value(m.group(4), pc) & 0xFFFFFFFF)

        parts = split_top(s)
        # type 7: MODIFY(Ii,Mm) with an optional compute
        mods = [p for p in parts if re.fullmatch(r'(?:I\d+ = )?MODIFY\(I\d+,\s*M\d+\)', p, re.I)]
        if mods:
            m = re.fullmatch(r'(?:I(\d+) = )?MODIFY\(I(\d+),\s*M(\d+)\)', mods[0], re.I)
            isrc, mm = int(m.group(2)), int(m.group(3))
            idst = int(m.group(1)) if m.group(1) else isrc
            g = isrc >= 8
            if (mm >= 8) != g or (idst >= 8) != g:
                raise AsmError('MODIFY keeps to one DAG')
            rest = [p for p in parts if p is not mods[0]]
            return (0b00100 << 40 | g << 38 | cbits | (isrc & 7) << 30 | (mm & 7) << 27
                    | ((isrc ^ idst) & 7) << 24 | compute(', '.join(rest)))

        moves = []
        others = []
        for p in parts:
            if re.search(r'\b(DM|PM)\(', p, re.I):
                moves.append(p)
            else:
                others.append(p)
        if moves:
            return self.move(moves, others, cbits, cond, pc, s)

        # immediate data: Ureg = expr (type 17) or Ureg = Ureg (type 5) or shift-imm (type 6)
        if len(parts) == 1:
            m = re.fullmatch(r'(\w+) = (.+)', s)
            if m and ureg_code(m.group(1)) is not None:
                src = ureg_code(m.group(2))
                dst = ureg_code(m.group(1))
                if src is not None:
                    return self.ureg_move(dst, src, 0, cbits)
                # an expression, unless it reads like a compute
                try:
                    v = self.value(m.group(2), pc)
                except AsmError:
                    v = None
                if v is not None:
                    if cond != 31:
                        raise AsmError('Ureg = data takes no condition')
                    return 0b01111 << 40 | dst << 32 | v & 0xFFFFFFFF
            w = self.shift_imm(s, cbits, pc)
            if w is not None:
                return w
        # Rn <-> Sm (type 5 swap) with an optional compute
        sw = [p for p in parts if re.fullmatch(r'R\d+ <-> S\d+', p, re.I)]
        if sw:
            r, sr = [int(x) for x in re.findall(r'\d+', sw[0])]
            rest = [p for p in parts if p is not sw[0]]
            return (0b011 << 45 | 1 << 44 | 1 << 43 | sr << 38 | cbits | r << 23
                    | compute(', '.join(rest)))
        # Ureg = Ureg with a compute
        uu =[p for p in parts if re.fullmatch(r'(\w+) = (\w+)', p)
              and ureg_code(p.split('=')[0]) is not None and ureg_code(p.split('=')[1]) is not None]
        if uu and len(parts) > 1:
            d, sr = [ureg_code(x) for x in uu[0].split('=')]
            rest = [p for p in parts if p is not uu[0]]
            return self.ureg_move(d, sr, compute(', '.join(rest)), cbits)
        # type 2: compute
        return 0b00001 << 40 | cbits | compute(s)

    def ureg_move(self, dst, src, c, cbits):
        return 0b011 << 45 | 1 << 44 | (src >> 2) << 38 | cbits | (src & 3) << 31 | dst << 23 | c

    def shift_imm(self, s, cbits, pc):
        m = re.fullmatch(r'(?:R(\d+) = )?(?:R\d+ OR )?(LSHIFT|ASHIFT|ROT|BCLR|BSET|BTGL|BTST|FDEP|FEXT) R(\d+) BY (.+?)( \(SE\))?', s, re.I)
        if not m:
            return None
        if re.fullmatch(r'R\d+', m.group(4).strip(), re.I):
            return None
        txt = re.sub(r'R(\d+) BY .+?( \(SE\))?$', lambda mm: f'R{mm.group(1)} BY R0' + (mm.group(2) or ''), s)
        try:
            c = compute(txt)
        except AsmError:
            return None
        op = (c >> 12) & 0xFF
        if (c >> 20) & 3 != 2:
            return None
        rn, rx = (c >> 8) & 15, (c >> 4) & 15
        v = self.value(m.group(4), pc)
        if op in (0, 0x20, 4, 0x24, 8):
            if not -128 <= v < 128:
                raise AsmError('shift count is 8 bits')
            data, ex = v & 0xFF, (v >> 8) & 0xF       # sign into bits 30..27, as ADI's tools
        else:
            data, ex = v & 0xFF, (v >> 8) & 0xF
        return (0b00010 << 40 | cbits | ex << 27 | (op >> 2) << 16 | data << 8 | rn << 4 | rx)

    def move(self, moves, others, cbits, cond, pc, s):
        c = compute(', '.join(others)) if others else 0
        # type 1: dual move, R = DM(Ii,Mm), R = PM(Ii,Mm)
        if len(moves) == 2:
            dm = [p for p in moves if re.search(r'\bDM\(', p, re.I)]
            pm = [p for p in moves if re.search(r'\bPM\(', p, re.I)]
            if len(dm) != 1 or len(pm) != 1 or cond != 31:
                raise AsmError(f'a dual move is one DM and one PM, no condition: {s}')
            d1 = self._rmove(dm[0], 'DM')
            d2 = self._rmove(pm[0], 'PM')
            if not (d1[1] < 8 and d1[2] < 8 and 8 <= d2[1] and 8 <= d2[2]):
                raise AsmError('dual move: DM with I0-7/M0-7, PM with I8-15/M8-15')
            return (0b001 << 45 | d1[0] << 44 | d1[1] << 41 | d1[2] << 38 | d2[0] << 37
                    | d1[3] << 33 | (d2[1] - 8) << 30 | (d2[2] - 8) << 27 | d2[3] << 23 | c)
        mv = moves[0]
        lw = bool(re.search(r'\(LW\)\s*$', mv, re.I))
        mv = re.sub(r'\s*\(LW\)\s*$', '', mv, flags=re.I)
        lhs, rhs = [x.strip() for x in mv.split('=', 1)]
        store = bool(re.match(r'(DM|PM)\(', lhs, re.I))
        mem, reg = (lhs, rhs) if store else (rhs, lhs)
        m = re.fullmatch(r'(DM|PM)\((.*)\)', mem, re.I)
        g = m.group(1).upper() == 'PM'
        inner = m.group(2)
        args = split_top(inner)
        # type 14: direct address
        if len(args) == 1:
            if c or cond != 31:
                raise AsmError(f'direct moves take no compute or condition: {s}')
            r = ureg_code(reg)
            if r is None:
                raise AsmError(f'not a register: {reg}')
            return (0b100 << 42 | g << 41 | store << 40 | lw << 39 | r << 32
                    | self.value(args[0], pc) & 0xFFFFFFFF)
        a0, a1 = args
        ia, ma = re.fullmatch(r'I(\d+)', a0, re.I), re.fullmatch(r'M(\d+)', a1, re.I)
        mb, ib = re.fullmatch(r'M(\d+)', a0, re.I), re.fullmatch(r'I(\d+)', a1, re.I)
        if (ia and ma) or (mb and ib):                 # type 3 (or 16: immediate store)
            i, mm = (int(ia.group(1)), int(ma.group(1))) if ia else (int(ib.group(1)), int(mb.group(1)))
            post = bool(ia)                            # DM(I,M): u = 1 as the disassembler shows it
            if g:
                if i < 8 or mm < 8:
                    raise AsmError('PM uses I8-15/M8-15')
                i, mm = i - 8, mm - 8
            elif i >= 8 or mm >= 8:
                raise AsmError('DM uses I0-7/M0-7 here')
            r = ureg_code(reg) if store else ureg_code(reg)
            if r is None and store:
                if c or cond != 31 or not post:
                    raise AsmError('immediate store: DM(Ii,Mm) = data, nothing else')
                return (0b100 << 45 | 1 << 44 | i << 41 | mm << 38 | g << 37
                        | self.value(reg, pc) & 0xFFFFFFFF)
            if r is None:
                raise AsmError(f'not a register: {reg}')
            return (0b010 << 45 | post << 44 | i << 41 | mm << 38 | cbits | g << 32
                    | store << 31 | lw << 30 | r << 23 | c)
        ii = re.fullmatch(r'I(\d+)', a0, re.I)
        if ii:                                         # type 4: DM(Ii, imm6)
            i = int(ii.group(1))
            if g:
                i -= 8
            r = re.fullmatch(r'R(\d+)', reg, re.I)
            if not r or not 0 <= i < 8:
                raise AsmError(f'DM(Ii,imm6) moves R registers: {s}')
            v = self.value(a1, pc)
            if not -32 <= v < 32:
                raise AsmError('6-bit modifier')
            return (0b011 << 45 | i << 41 | g << 40 | store << 39 | 1 << 38 | cbits
                    | (v & 63) << 27 | int(r.group(1)) << 23 | c)
        ib = re.fullmatch(r'I(\d+)', a1, re.I)
        if ib:                                         # type 15 (data, I) or type 4 (imm6, I)
            i = int(ib.group(1))
            if g:
                i -= 8
            v = self.value(a0, pc)
            r = ureg_code(reg)
            short = (-32 <= v < 32 and reg.upper()[0] == 'R' and not lw
                     and (c or cond != 31 or '0x' not in a0.lower()))
            if not short:
                if c or cond != 31:
                    raise AsmError(f'DM(data,Ii) with a compute or condition: 6-bit data, R registers: {s}')
                return (0b101 << 45 | g << 44 | i << 41 | store << 40 | lw << 39 | r << 32
                        | v & 0xFFFFFFFF)
            return (0b011 << 45 | i << 41 | g << 40 | store << 39 | 0 << 38 | cbits
                    | (v & 63) << 27 | (r & 15) << 23 | c)
        raise AsmError(f'unknown memory operand: {mem}')

    def _rmove(self, p, mem):
        lhs, rhs = [x.strip() for x in p.split('=', 1)]
        store = bool(re.match(mem + r'\(', lhs, re.I))
        a, r = (lhs, rhs) if store else (rhs, lhs)
        m = re.fullmatch(mem + r'\(I(\d+),\s*M(\d+)\)', a, re.I)
        rr = re.fullmatch(r'R(\d+)', r, re.I)
        if not m or not rr:
            raise AsmError(f'dual move: {p}')
        return store, int(m.group(1)), int(m.group(2)), int(rr.group(1))

    # -------------------------------------------------------------- source files
    def assemble(self, text):
        lines = []
        for n, raw in enumerate(text.splitlines(), 1):
            line = re.split(r';|//', raw, 1)[0].strip()
            if line:
                lines.append((n, line))
        for pas in (1, 2):
            self.out = []
            kind, pc = None, None
            for n, line in lines:
                try:
                    while True:
                        m = re.match(r'([A-Za-z_]\w*):\s*(.*)$', line)
                        if not m or m.group(1).upper() in ('DM', 'PM'):
                            break
                        if pc is None:
                            raise AsmError('a label before .code or .data')
                        self.sym[m.group(1)] = pc
                        line = m.group(2)
                    if not line:
                        continue
                    d = line.split(None, 1)
                    op, arg = d[0].lower(), (d[1] if len(d) > 1 else '')
                    if op == '.equ':
                        name, e = [x.strip() for x in arg.split(',', 1)]
                        self.sym[name] = self.value(e)
                    elif op == '.code':
                        kind, pc = 'i', self.value(arg)
                    elif op == '.data':
                        kind, pc = 'd', self.value(arg)
                    elif op == '.ins':                    # a raw 48-bit instruction word
                        if kind != 'i':
                            raise AsmError('.ins outside .code')
                        self.out.append((pc, 'i', self.value(arg, pc) & 0xFFFFFFFFFFFF, n))
                        pc += 1
                    elif op in ('.word', '.float', '.zero'):
                        if kind != 'd':
                            raise AsmError(f'{op} outside .data')
                        if op == '.zero':
                            vals = [0] * self.value(arg)
                        elif op == '.float':
                            vals = [struct.unpack('<I', struct.pack('<f', float(eval(x, {'__builtins__': {}}, dict(self.sym)))))[0]
                                    for x in split_top(arg)]
                        else:
                            vals = [(self.value(x, pc) if pas == 2 else 0) & 0xFFFFFFFF for x in split_top(arg)]
                        for v in vals:
                            self.out.append((pc, 'd', v, n))
                            pc += 1
                    else:
                        if kind != 'i':
                            raise AsmError('an instruction outside .code')
                        w = self.ins(line, pc) if pas == 2 else 0
                        self.out.append((pc, 'i', w, n))
                        pc += 1
                except AsmError as e:
                    if pas == 2 or 'bad expression' not in str(e):
                        raise AsmError(f'line {n}: {line}: {e}') from None
                    self.out.append((pc, kind, 0, n))
                    pc += 1
        return self.out


def assemble(text):
    return Assembler().assemble(text)


if __name__ == '__main__':
    src = open(sys.argv[1]).read()
    for a, k, v, n in assemble(src):
        print(f'{a:06x} {k} {v:012x}' if k == 'i' else f'{a:06x} {k} {v:08x}')
