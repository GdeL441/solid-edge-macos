#!/usr/bin/env python3
"""PTX (as KeyShot 2025.1 uses it for OptiX) -> Metal Shading Language.

  ptx2msl.py --luxoptix <luxoptix.so> <outdir> [<luxtextures2.so> ...]   translate every module found in the files
  ptx2msl.py --ptx <file.ptx> <out.metal>

Every OptiX program becomes a [[visible]] function  void NAME(thread Ctx&, thread uchar *params, thread uchar *ret).
Pointers stay raw 64-bit GPU addresses. .local memory lives on a per-thread stack in a device buffer, because its
address is handed to other programs. Doubles (about 40 operations, never stored) are computed as float.
Anything not understood raises an error with the line; nothing is skipped silently."""
import re, sys, os, zlib, collections, threading

class Bad(Exception):
    pass
SIZE = {'8': 1, '16': 2, '32': 4, '64': 8}
MT = {'f32': 'float', 'f64': 'float', 'u8': 'uchar', 's8': 'char', 'b8': 'uchar', 'u16': 'ushort', 's16': 'short',
    'b16': 'ushort', 'u32': 'uint', 's32': 'int', 'b32': 'uint', 'u64': 'ulong', 's64': 'long', 'b64': 'ulong',
    'pred': 'bool'}
REGT = {'f32': 'float', 'f64': 'float', 'b32': 'uint', 'b16': 'ushort', 'b64': 'ulong', 'pred': 'bool', 'b8': 'ushort'}

def tsize(t): return SIZE[t[1:]]

def split_args(s):
    out, depth, cur = [], 0, ''
    for ch in s:
        if ch in '{[(': depth += 1
        if ch in '}])': depth -= 1
        if ch == ',' and depth == 0:
            out.append(cur.strip())
            cur = ''
        else: cur += ch
    if cur.strip(): out.append(cur.strip())
    return out

def layout(params):
    """[(name, type, align, count)] -> {name: offset}, total"""
    off, r = 0, {}
    for name, t, al, n in params:
        al = al or tsize(t)
        off = (off + al - 1) // al * al
        r[name] = off
        off += tsize(t) * (n or 1)
    return r, (off + 7) // 8 * 8

PARAM = re.compile(r'\.param\s+(?:\.align\s+(\d+)\s+)?\.(\w+)\s+([\w$]+)(?:\[(\d+)\])?')

def parse_params(s): return [(m[3], m[2], int(m[1] or 0), int(m[4] or 0)) for m in PARAM.finditer(s)]

class Module:
    def __init__(self, text, prefix):
        self.prefix, self.globals, self.gsize, self.gdata, self.funcs = prefix, {}, 0, bytearray(), []
        text = re.sub(r'//[^\n]*', '', re.sub(r'/\*.*?\*/', '', text.replace('\r', ''), flags=re.S))
        pos = 0
        head = re.compile(r'\s*(?:\.(?:version|target|address_size)[^\n]*|(?P<g>(?:\.(?:weak|visible|extern)\s+)*\.(?:global|const)\b[^;]*;)'
            r'|(?P<f>(?:\.(?:weak|visible|extern)\s+)*\.(?:func|entry)\b))')
        while text[pos:].strip():
            m = head.match(text, pos)
            if not m: raise Bad('module level: ' + text[pos:pos+120].strip())
            pos = m.end()
            if m['g']: self.add_global(m['g'])
            elif m['f']:
                b = text.index('{', pos)
                sig = text[pos:b]
                depth, e = 1, b + 1
                while depth:
                    n = min(x for x in (text.find('{', e), text.find('}', e)) if x >= 0)
                    depth += 1 if text[n] == '{' else -1
                    e = n + 1
                self.funcs.append(Func(self, sig, text[b+1:e-1]))
                pos = e

    def add_global(self, s):
        m = re.match(r'(.*?)\.(global|const)\s+(?:\.align\s+(\d+)\s+)?\.(\w+)\s+([\w$]+)(?:\[(\d*)\])?\s*(?:=\s*(.*))?;$',
            s.strip(), re.S)
        if not m: raise Bad('global: ' + s[:100])
        if m[5] == 'gpu_scene': return
        if '.extern' in m[1]: raise Bad('extern global ' + m[5])
        al, sz = int(m[3] or tsize(m[4])), tsize(m[4])
        n = int(m[6] or 1)
        while len(self.gdata) % al: self.gdata.append(0)
        self.globals[m[5]] = len(self.gdata)
        data = bytearray(sz * n)
        if m[7]:
            # floats are given by their bits
            if re.fullmatch(r'\{?\s*0[fF][0-9a-fA-F]{8}(\s*,\s*0[fF][0-9a-fA-F]{8})*\s*\}?', m[7].strip()):
                m7 = re.sub(r'0[fF]', '0x', m[7])
            else: m7 = m[7]
            vals = [int(v, 0) for v in re.findall(r'-?\b(?:0x[0-9a-fA-F]+|\d+)\b', m7)]
            if re.search(r'[A-Za-z_]{2,}', re.sub(r'0x[0-9a-fA-F]+', '', m7)) or len(vals) > n:
                raise Bad('global value: ' + s[:100])
            for i, v in enumerate(vals): data[i*sz:i*sz+sz] = (v % (1 << 8*sz)).to_bytes(sz, 'little')
        self.gdata += data

    def msl(self): return '\n'.join(f.msl() for f in self.funcs)

class Func:
    def __init__(self, mod, sig, body):
        self.mod = mod
        m = re.match(r'\s*(?:\((.*?)\)\s*)?([\w$]+)\s*(?:\((.*)\))?\s*$', sig, re.S)
        if not m: raise Bad('signature ' + sig[:100])
        self.name = m[2]
        self.ret, self.retsize = layout(parse_params(m[1] or ''))
        self.par, self.parsize = layout(parse_params(m[3] or ''))
        self.regs, self.depot, self.depsize = [], None, 0
        self.parse(body)

    # ---- split into basic blocks
    def parse(self, body):
        body = re.sub(r'(\$?L__BB\w+):', r'@@LABEL \1;', body)
        body = re.sub(r'prototype_\d+\s*:\s*\.callprototype[^;]*;', '', body)
        st = [s.strip() for s in re.split(r';', self.braces(body))]
        blocks, cur, n = [], None, 0
        def new(name=None):
            nonlocal n
            b = {'name': name or '#%d' % n, 'code': [], 'end': None}
            n += 1
            blocks.append(b)
            return b
        cur = new('entry')
        self.seq = None
        for s in st:
            s = ' '.join(s.split())
            if not s: continue
            if s.startswith('@@LABEL'):
                nm = s.split()[1]
                b = new(nm)
                if cur['end'] is None: cur['end'] = ('jmp', nm)
                cur = b
                continue
            if cur['end'] is not None: cur = new()  # after a branch
            m = re.match(r'(?:@(!?)(%\w+)\s+)?(bra(?:\.uni)?)\s+(\S+)$', s)
            if m:
                if m[2]:
                    nx = '#%d' % n
                    b = new(nx)
                    cur['end'] = ('br', ('!' if m[1] else '') + self.reg(m[2]), m[4], nx)
                    cur = b
                else: cur['end'] = ('jmp', m[4])
                continue
            if s == 'ret':
                cur['end'] = ('ret',)
                continue
            m = re.match(r'@(!?)(%\w+)\s+(.*)$', s)
            code = self.stmt(m[3] if m else s)
            if code: cur['code'].append(('if(%s%s){%s}' % (m[1], self.reg(m[2]), code)) if m else code)
        if cur['end'] is None: cur['end'] = ('ret',)
        self.blocks = {b['name']: b for b in blocks}

    @staticmethod
    def braces(b):
        # callseq braces are only grouping; keep braces of vector operands
        b = re.sub(r'\{\s*(?=\.reg\s+\.b32\s+temp_param_reg)', '@@SEQ;', b)
        out, depth = [], 0
        for ch in b:
            if ch == '{': depth += 1
            elif ch == '}':
                if depth == 0:
                    out.append('@@ENDSEQ;')
                    continue
                depth -= 1
            out.append(ch)
        return ''.join(out)

    # ---- operands
    def reg(self, r):
        if r == '%SP' or r == '%SPL': return r[1:]
        return r[1:].replace('$', '_')

    def val(self, o, t):
        o = o.strip()
        neg = ''
        if o.startswith('%'): return self.cast(self.reg(o), self.rtype(o), t)
        if o.startswith('0f'): return 'as_type<float>(0x%su)' % o[2:] if t[0] == 'f' else self.bad('float imm ' + o)
        if o.startswith('0d'):
            import struct
            return repr(struct.unpack('>d', bytes.fromhex(o[2:]))[0]) + 'f'
        if re.match(r'-?(0x[0-9a-fA-F]+|\d+)$', o):
            v = int(o, 0)
            if t[0] == 'f': return '%d.0f' % v
            w = 8 * tsize(t)
            v %= 1 << w
            return '%s(%d%s)' % (MT[t], v, 'ul' if w == 64 else 'u')
        if t[1:] == '64': return self.sym(o)
        self.bad('operand ' + o)

    def sym(self, o):
        if o == 'gpu_scene': return 'c.scene'
        if o in self.mod.globals: return '(c.globals+GBASE_%s+%dul)' % (self.mod.prefix, self.mod.globals[o])
        if o == self.depot: return 'fp'
        self.bad('symbol ' + o)

    def rtype(self, r):
        if r in ('%SP', '%SPL'): return 'b64'
        p = re.match(r'%([a-z]+)\d', r)
        return {'p': 'pred', 'f': 'f32', 'fd': 'f64', 'r': 'b32', 'rs': 'b16',
            'rd': 'b64'}[p[1]] if p else self.bad('register ' + r)

    def cast(self, e, frm, to):
        a, b = REGT[frm], MT[to]
        if a == b: return e
        if frm == 'pred' or to == 'pred': self.bad('predicate cast')
        if (frm[0] == 'f') != (to[0] == 'f'):
            if tsize(frm) == tsize(to) == 4: return 'as_type<%s>(%s)' % (b, e)
            self.bad('cast %s %s' % (frm, to))
        return '%s(%s)' % (b, e)

    def put(self, d, e, t):
        """assign expression e of type t to register d (integers widen by the type's sign)"""
        rt = self.rtype(d)
        if rt[0] == 'f' or t[0] == 'f':
            if rt[0] == t[0]: return '%s=%s;' % (self.reg(d), e)
            if tsize(rt) == tsize(t) == 4: return '%s=as_type<%s>(%s);' % (self.reg(d), REGT[rt], e)
            self.bad('assign %s to %s' % (t, d))
        return '%s=%s(%s);' % (self.reg(d), REGT[rt], e)

    def bad(self, why):
        raise Bad('%s.%s: %s   [%s]' % (self.mod.prefix, self.name, why, getattr(self, 'line', '')[:160]))

    def addr(self, a):
        m = re.match(r'\[\s*([%\w$.]+)\s*(?:\+\s*(-?\d+))?\s*\]$', a)
        if not m: self.bad('address ' + a)
        return m[1], int(m[2] or 0)

    # ---- one instruction
    def stmt(self, s):
        self.line = s
        if s in ('@@SEQ', '@@ENDSEQ'):
            if s == '@@SEQ':
                self.seq = []
                self.pending = []
            else: self.seq = None
            return ''
        if s.startswith('.reg'):
            m = re.match(r'\.reg \.(\w+) (%?[\w$]+)(?:<(\d+)>)?$', s)
            if not m: self.bad('.reg')
            if m[2] != 'temp_param_reg': self.regs.append((m[1], m[2][1:], int(m[3] or 0)))
            return ''
        if s.startswith('.local'):
            m = re.match(r'\.local \.align (\d+) \.b8 (\w+)\[(\d+)\]$', s)
            if not m or self.depot: self.bad('.local')
            self.depot, self.depsize = m[2], (int(m[3]) + 15) // 16 * 16
            return ''
        if s.startswith('.pragma'): return '' if re.search('nounroll|used_bytes_mask', s) else self.bad('pragma')
        if s.startswith('.param'):
            if self.seq is None: self.bad('.param outside a call')
            self.seq += parse_params(s)
            return ''
        op, _, rest = s.partition(' ')
        if op == 'call' or op.startswith('call(') or op.startswith('call.'): return self.call(s)
        a = split_args(rest)
        p = op.split('.')
        if p[0] in ('ld', 'st'): return self.mem(p, a)
        if p[0] == 'tex': return self.tex(p, a)
        if p[0] in ('atom', 'red'): return self.atomic(p, a)
        t = p[-1]
        d = a[0]
        v = lambda i, ty=None: self.val(a[i], ty or t)
        b = p[0]
        if b == 'mov':
            if t == 'pred':
                return '%s=%s;' % (self.reg(d), {'0': 'false', '1': 'true', '-1': 'true'}.get(a[1]) or self.reg(a[1]))
            if t == 'b64' and a[1][0] == '{':
                q = split_args(a[1][1:-1])
                return self.put(d, '(ulong(%s)|(ulong(%s)<<32))' % (self.val(q[0], 'u32'), self.val(q[1], 'u32')), t)
            if t == 'b64' and d[0] == '{':
                q = split_args(d[1:-1])
                return ''.join(self.put(r, 'uint(%s%s)' % (v(1), '>>32' if i else ''), 'u32') for i, r in enumerate(q)
                    if r != '_')
            return self.put(d, v(1), t)
        if b == 'cvta':
            return '%s=%s;' % (self.reg(d), self.val(a[1], 'u64'))  # one flat address space
        if t == 'pred':
            q = ['true' if x == '-1' or x == '1' else 'false' if x == '0' else self.reg(x) for x in a[1:]]
            return '%s=%s;' % (self.reg(d), {'and': '%s&&%s', 'or': '%s||%s', 'xor': '%s!=%s',
                'not': '!%s'}[b] % tuple(q))
        if b == 'setp': return self.setp(p, a)
        if b == 'selp': return self.put(d, '(%s?%s:%s)' % (self.reg(a[3]), v(1), v(2)), t)
        if b == 'cvt': return self.cvt(p, a)
        F = t[0] == 'f'
        M = MT[t]
        if not F and t[0] == 's' and (b in ('add', 'sub', 'neg') or b == 'mul' and p[1] == 'lo' or b == 'mad'
            and p[1] == 'lo'):
            # wraps in PTX, undefined when signed in C++
            t = 'u' + t[1:]
            M = MT[t]
        if b in ('add', 'sub'): return self.put(d, '%s(%s%s%s)' % (M, v(1), '+' if b == 'add' else '-', v(2)), t)
        if b == 'neg': return self.put(d, '%s(-%s)' % (M, v(1)), t)
        if b == 'not': return self.put(d, '%s(~%s)' % (M, v(1)), t)
        if b in ('and', 'or', 'xor'):
            return self.put(d, '%s(%s%s%s)' % (M, v(1), {'and': '&', 'or': '|', 'xor': '^'}[b], v(2)), t)
        if b in ('min', 'max'): return self.put(d, '%s%s(%s,%s)' % ('f' if F else '', b, v(1), v(2)), t)
        if b == 'abs': return self.put(d, ('fabs(%s)' if F else 'abs(%s)') % v(1), t)
        if F:
            if b == 'mul': return self.put(d, '(%s*%s)' % (v(1), v(2)), t)
            if b == 'fma': return self.put(d, 'fma(%s,%s,%s)' % (v(1), v(2), v(3)), t)
            if b == 'div': return self.put(d, '(%s/%s)' % (v(1), v(2)), t)
            if b == 'rcp': return self.put(d, '(1.0f/%s)' % v(1), t)
            fn = {'sqrt': 'sqrt', 'rsqrt': 'rsqrt', 'sin': 'sin', 'cos': 'cos', 'lg2': 'log2', 'ex2': 'exp2'}.get(b)
            if fn: return self.put(d, '%s(%s)' % (fn, v(1)), t)
            self.bad('float op')
        w = 8 * tsize(t)
        if b in ('mul', 'mad'):
            add = '+' + self.val(a[3], t if p[1] != 'wide' else t[0] + str(2*w)) if b == 'mad' else ''
            if p[1] == 'lo': return self.put(d, '%s(%s*%s%s)' % (M, v(1), v(2), add), t)
            if p[1] == 'hi' and not add: return self.put(d, 'mulhi(%s,%s)' % (v(1), v(2)), t)
            if p[1] == 'wide' and w < 64:
                W = t[0] + str(2*w)
                return self.put(d, '%s(%s)*%s(%s)%s' % (MT[W], v(1), MT[W], v(2), add), W)
            self.bad('mul kind')
        if b in ('div', 'rem'): return self.put(d, 'p_%s(%s,%s)' % (b, v(1), v(2)), t)
        if b in ('shl', 'shr'):
            if re.match(r'\d+$', a[2]) and int(a[2]) < w:
                return self.put(d, '%s(%s%s%s)' % (M, v(1), '<<' if b == 'shl' else '>>', a[2]), t)
            return self.put(d, 'p_%s(%s,%s)' % (b, v(1), self.val(a[2], 'u32')), t)
        if b == 'brev': return self.put(d, 'reverse_bits(%s)' % v(1), t)
        if b == 'bfe' and t[0] == 'u':
            return self.put(d, 'p_bfe(%s,%s,%s)' % (v(1), self.val(a[2], 'u32'), self.val(a[3], 'u32')), t)
        if b == 'bfi':
            return self.put(d, 'p_bfi(%s,%s,%s,%s)' % (v(1), v(2), self.val(a[3], 'u32'), self.val(a[4], 'u32')), t)
        if b == 'prmt' and len(p) == 2: return self.put(d, 'p_prmt(%s,%s,%s)' % (v(1), v(2), v(3)), t)
        self.bad('instruction')

    def setp(self, p, a):
        if len(p) != (4 if 'ftz' in p else 3) or '|' in a[0]: self.bad('setp form')
        c, t = p[1], p[-1]
        x, y = self.val(a[1], t), self.val(a[2], t)
        r = self.reg(a[0])
        cmp = {'eq': '==', 'ne': '!=', 'lt': '<', 'le': '<=', 'gt': '>', 'ge': '>='}
        if t[0] != 'f': return '%s=(%s%s%s);' % (r, x, cmp[c], y)
        inv = {'equ': '(%s<%s||%s>%s)', 'ltu': '>=', 'leu': '>', 'gtu': '<=', 'geu': '<'}
        if c == 'ne': e = '(%s<%s||%s>%s)' % (x, y, x, y)
        elif c == 'neu': e = '(%s!=%s)' % (x, y)
        elif c in cmp: e = '(%s%s%s)' % (x, cmp[c], y)
        elif c == 'equ': e = '!' + inv[c] % (x, y, x, y)
        elif c in inv: e = '!(%s%s%s)' % (x, inv[c], y)
        elif c in ('num', 'nan'): e = '%s(isnan(%s)||isnan(%s))' % ('!' if c == 'num' else '', x, y)
        else: self.bad('setp ' + c)
        return '%s=%s;' % (r, e)

    def cvt(self, p, a):
        frm, to = p[-1], p[-2]
        mods = [x for x in p[1:-2] if x != 'ftz']
        x = self.val(a[1], frm)
        if 'sat' in mods or len(mods) > 1: self.bad('cvt')
        mode = mods[0] if mods else ''
        if frm[0] == 'f' and to[0] == 'f':
            if mode in ('', 'rn'): e = x
            else: e = {'rmi': 'floor', 'rpi': 'ceil', 'rzi': 'trunc', 'rni': 'rint'}[mode] + '(%s)' % x
        elif frm[0] == 'f':
            e = {'rmi': 'floor', 'rpi': 'ceil', 'rzi': '', 'rni': 'rint'}[mode] + '(%s)' % x
            if to not in ('s32', 'u32', 's64', 'u64'): self.bad('cvt')
            e = 'p_f2%s%s(%s)' % (to[0], '64' if to[1:] == '64' else '', e)
        elif to[0] == 'f':
            if mode == 'rn': e = 'float(%s)' % x
            elif mode == 'rz' and frm == 'u32': e = 'p_u2f_rz(%s)' % x
            # doubles are floats here: the nearest float is what the later cvt.rn.f32.f64 gives
            elif mode == 'rz' and frm == 'u64' and to == 'f64': e = 'float(%s)' % x
            else: self.bad('cvt')
        else: e = '%s(%s)' % (MT[to], x)
        return self.put(a[0], e, to)

    def mem(self, p, a):
        t = p[-1]
        vec = next((int(x[1:]) for x in p if re.match(r'v[24]$', x)), 1)
        load = p[0] == 'ld'
        reg, mem = (a[0], a[1]) if load else (a[1], a[0])
        regs = split_args(reg.strip()[1:-1]) if reg.startswith('{') else [reg]
        if len(regs) != vec: self.bad('vector size')
        base, off = self.addr(mem)
        out = []
        if 'param' in p:
            if base in self.par and load: ptr = 'p+%d' % self.par[base]
            elif base in self.ret and not load: ptr = 'r+%d' % self.ret[base]
            elif self.seq is not None:
                o, _ = layout([x for x in self.seq if not x[0].startswith('retval')])
                if base in o: ptr = 'a+%d' % o[base]
                elif base.startswith('retval'): ptr = 'v'
                else: self.bad('param ' + base)
                if base in o and not load:
                    self.pending.append((base, off, t, regs))
                    return ''
            else: self.bad('param ' + base)
            sp = 'thread'
        else: ptr, sp = self.val(base, 'u64') if base[0] == '%' else self.sym(base), 'device'
        for i, r in enumerate(regs):
            o = off + i * tsize(t)
            q = '*(%s %s*)(%s%s)' % (sp, MT[t], ptr, '+%d' % o if sp == 'thread'
                else ('+%dul' % o if o > 0 else '-%dul' % -o if o < 0 else ''))
            if r == '_': continue
            out.append(('%s' % self.put(r, q, t)) if load else '%s=%s;' % (q, self.val(r, t)))
        if load and vec > 1 and any(self.reg(r) == ptr for r in regs): self.bad('load overwrites its address')
        return ''.join(out)
    pending = []

    def call(self, s):
        m = re.match(r'call(?:\.uni)?\s*\((.*?)\)\s*,\s*(_optix_\w+)\s*,\s*\((.*)\)$',
            s) or re.match(r'call(?:\.uni)?()\s+(_optix_\w+)\s*,\s*\((.*)\)$', s)
        if m: return self.optix(split_args(m[1]), m[2][7:], split_args(m[3]))
        m = re.match(r'call(?:\.uni)?\s+(?:\((\w+)\)\s*,\s*)?(%\w+)\s*,\s*\((.*?)\)\s*,\s*prototype_\d+$', s)
        if not m or self.seq is None: self.bad('call')
        o, n = layout([x for x in self.seq if not x[0].startswith('retval')])
        out = []
        self.maxargs = max(getattr(self, 'maxargs', 8), n)
        for base, off, t, regs in self.pend():
            for i, r in enumerate(regs):
                out.append('*(thread %s*)(a+%d)=%s;' % (MT[t], o[base] + off + i * tsize(t), self.val(r, t)))
        out.append('c.sp=fp+%dul;c.vt[uint(%s)](c,a,v);c.sp=fp;' % (self.depsize, self.reg(m[2])))
        self.calls = True
        return '{' + ''.join(out) + '}'

    def pend(self):
        r, self.pending = self.pending, []
        return r

    def optix(self, res, name, a):
        R = lambda t, e: self.put(res[0], e, t)
        simple = {'get_launch_index_x': ('u32', 'c.idx.x'), 'get_launch_index_y': ('u32', 'c.idx.y'),
            'get_launch_dimension_x': ('u32', 'c.dim.x'), 'get_hit_kind': ('u32', 'c.h.kind'),
            'get_sbt_data_ptr_64': ('u64', 'c.h.sbt+32ul'), 'get_ray_tmax': ('f32', 'c.h.t'),
            'get_ray_tmin': ('f32', 'c.h.tmin'), 'get_ray_time': ('f32', 'c.h.time'),
            'read_primitive_idx': ('u32', 'c.h.prim'), 'get_attribute_0': ('u32', 'c.h.a0'),
            'get_attribute_1': ('u32', 'c.h.a1'), 'get_transform_list_size': ('u32', 'c.h.depth')}
        for k, v in (('world', 'o'), ('object', 'oo')):
            for i in 'xyz':
                simple['get_%s_ray_origin_%s' % (k, i)] = ('f32', 'c.h.%s.%s' % (v, i))
                simple['get_%s_ray_direction_%s' % (k, i)] = ('f32',
                    'c.h.%s.%s' % (v.replace('o', 'd') if k == 'world' else 'od', i))
        if name in simple: return R(*simple[name])
        u = lambda i, t='u32': self.val(a[i], t)
        if name == 'get_triangle_barycentrics':
            return self.put(res[0], 'as_type<float>(c.h.a0)', 'f32') + self.put(res[1], 'as_type<float>(c.h.a1)', 'f32')
        if name == 'get_payload': return R('u32', 'c.pl[%s]' % u(0))
        if name == 'set_payload': return 'c.pl[%s]=%s;' % (u(0), u(1))
        if name == 'call_direct_callable': return R('u64', 'rt_callable(c,%s)' % u(0))
        if name == 'get_transform_list_handle': return R('u64', 'c.h.inst')
        m = re.match(r'get_(transform_type|static_transform|matrix_motion_transform|srt_motion_transform|'
            r'instance_transform|instance_inverse_transform)_from_handle$', name)
        if m: return R('u32' if m[1] == 'transform_type' else 'u64', 'rt_%s(%s)' % (m[1], u(0, 'u64')))
        if name == 'report_intersection_2':
            return R('u32', 'rt_report(c,%s,%s,%s,%s)' % (self.val(a[0], 'f32'), u(1), u(2), u(3)))
        if name == 'trace_typed_32':
            if len(a) != 49 or len(res) != 32: self.bad('trace operands')
            f = [self.val(x, 'f32') for x in a[2:11]]
            self.calls = True
            return ('{thread uint *q=(thread uint*)pb;%s c.sp=fp+%dul;'
                'rt_trace(c,%s,float3(%s),float3(%s),%s,%s,%s,q);c.sp=fp;%s}' % (
                ''.join('q[%d]=%s;' % (i, u(17 + i)) for i in range(32)), self.depsize, u(1, 'u64'), ','.join(f[:3]), ','.join(f[3:6]), ','.join(f[6:]),
                ','.join((u(11), u(12))), ','.join((u(13), u(14), u(15))),
                ''.join(self.put(r, 'q[%d]' % i, 'u32') for i, r in enumerate(res))))
        self.bad('optix ' + name)

    def tex(self, p, a):
        lod = p[1] == 'level'
        q = p[2:] if lod else p[1:]
        if q[0] not in ('1d', '2d', '3d') or q[1] != 'v4' or q[3] != 'f32': self.bad('tex form')
        regs = split_args(a[0][1:-1])
        m = re.match(r'\[(%\w+),\s*\{(.*)\}\]$', a[1])
        co = [self.val(x, 'f32') for x in split_args(m[2])][:int(q[0][0])]
        e = 'rt_tex%s_%s(%s,%s,%s)' % (q[0], q[2], self.reg(m[1]),
            'float%s(%s)' % ('' if len(co) == 1 else len(co), ','.join(co)), self.val(a[2], 'f32') if lod else '0.0f')
        return '{auto x=%s;%s}' % (e, ''.join(self.put(r, 'x[%d]' % i, q[2]) for i, r in enumerate(regs) if r != '_'))

    def atomic(self, p, a):
        if p[1:3] != ['global', 'add']: self.bad('atomic')
        red = p[0] == 'red'
        mem, val = (a[0], a[1]) if red else (a[1], a[2])
        base, off = self.addr(mem)
        t = p[-1]
        e = 'atomic_fetch_add_explicit((device atomic_%s*)(%s+%dul),%s,memory_order_relaxed)' % (MT[t], self.reg(base),
            off, self.val(val, t))
        return e + ';' if red else self.put(a[0], e, t)

    # ---- control flow: structured code from the dominator tree (Ramsey, "Beyond Relooper", 2022)
    def msl(self):
        B = self.blocks
        succ = {}
        for n, b in B.items():
            e = b['end']
            succ[n] = [] if e[0] == 'ret' else [e[1]] if e[0] == 'jmp' else list(dict.fromkeys(e[2:]))
        order, seen, stack = [], {'entry'}, [('entry', iter(succ['entry']))]
        while stack:
            n, it = stack[-1]
            for s in it:
                if s not in B: raise Bad('label ' + s)
                if s not in seen:
                    seen.add(s)
                    stack.append((s, iter(succ[s])))
                    break
            else:
                order.append(n)
                stack.pop()
        order.reverse()
        rpo = {n: i for i, n in enumerate(order)}
        pred = collections.defaultdict(list)
        for n in order:
            for s in succ[n]: pred[s].append(n)
        idom, ch = {'entry': 'entry'}, True
        def meet(x, y):
            while x != y:
                while rpo[x] > rpo[y]: x = idom[x]
                while rpo[y] > rpo[x]: y = idom[y]
            return x
        while ch:
            ch = False
            for n in order[1:]:
                ps = [q for q in pred[n] if q in idom]
                d = ps[0]
                for q in ps[1:]: d = meet(d, q)
                if idom.get(n) != d:
                    idom[n] = d
                    ch = True
        def dom(x, y):
            while rpo[y] > rpo[x]: y = idom[y]
            return x == y
        loops, merge = set(), set()
        for n in order:
            fwd = 0
            for q in pred[n]:
                if rpo[q] >= rpo[n]:
                    if not dom(n, q): raise Bad('%s: irreducible loop at %s' % (self.name, n))
                    loops.add(n)
                else: fwd += 1
            if fwd > 1: merge.add(n)
        kids = collections.defaultdict(list)
        for n in order[1:]: kids[idom[n]].append(n)
        out, ids = [], {n: i + 1 for i, n in enumerate(order)}
        crossed = set()
        def goto(tgt, ctx, ind):
            """ctx: list of (kind, label), innermost last. 'loop' continues to label, 'block' breaks to label."""
            for d, (k, l) in enumerate(reversed(ctx)):
                if l == tgt:
                    if d == 0: out.append(ind + ('continue;' if k == 'loop' else 'break;'))
                    else:
                        for i in range(d): crossed.add(id(ctx[len(ctx)-1-i]))
                        out.append(ind + 'br=%d;break;' % ids[tgt])
                    return
            raise Bad('no scope for ' + tgt)
        def branch(src, tgt, ctx, ind):
            if tgt in merge or rpo[tgt] <= rpo[src]: goto(tgt, ctx, ind)
            else: tree(tgt, ctx, ind)
        def close(scope, ctx, ind):
            """after an inner scope ended: pass on jumps that go further out"""
            if id(scope) in crossed and ctx:
                k, l = ctx[-1]
                out.append(ind + 'if(br){if(br==%d){br=0;%s}break;}' % (ids[l], 'continue;' if k == 'loop' else ''))
        keep = []
        def tree(n, ctx, ind):
            ms = sorted((k for k in kids[n] if k in merge), key=lambda x: -rpo[x])
            if n in loops:
                s = ('loop', n)
                keep.append(s)
                out.append(ind + 'while(true){')
                within(n, ms, ctx + [s], ind + ' ')
                out.append(ind + '}')
                close(s, ctx, ind)
            else: within(n, ms, ctx, ind)
        def within(n, ms, ctx, ind):
            if ms:
                m = ms[0]
                s = ('block', m)
                keep.append(s)
                out.append(ind + 'do{')
                within(n, ms[1:], ctx + [s], ind + ' ')
                out.append(ind + '}while(false);')
                close(s, ctx, ind)
                tree(m, ctx, ind)
                return
            out.extend(ind + c for c in B[n]['code'])
            e = B[n]['end']
            if e[0] == 'ret': out.append(ind + 'return;')
            elif e[0] == 'jmp': branch(n, e[1], ctx, ind)
            elif e[2] == e[3]: branch(n, e[2], ctx, ind)
            else:
                out.append(ind + 'if(%s){' % e[1])
                branch(n, e[2], ctx, ind + ' ')
                out.append(ind + '}else{')
                branch(n, e[3], ctx, ind + ' ')
                out.append(ind + '}')
        tree('entry', [], ' ')
        body = '\n'.join(out)
        used = set(re.findall(r'\b(?:p|f|fd|r|rs|rd)\d+\b|\bSPL?\b', body))
        decl = collections.defaultdict(list)
        for u in sorted(used, key=lambda x: (len(x), x)): decl[REGT[self.rtype('%' + u)]].append(u)
        d = ''.join(' %s %s;\n' % (t, ','.join(v)) for t, v in decl.items())
        if getattr(self, 'calls', 0):
            d += ' ulong ab[%d],vb[2]; thread uchar *a=(thread uchar*)ab,*v=(thread uchar*)vb;\n' % (getattr(self,
                'maxargs', 8) // 8)
        if 'pb;' in body: d += ' uint pb[32];\n'
        if 'br=' in body: d += ' int br=0;\n'
        return '[[visible]] void %s_%s(thread Ctx &c, thread uchar *p, thread uchar *r){\n ulong fp=c.sp;\n%s%s\n}\n' % (
            self.mod.prefix, self.name, d, body)

def modules(path, letter='m'):
    d = open(path, 'rb').read()
    for m in re.finditer(rb'\x78[\x01\x5e\x9c\xda]', d):
        z = zlib.decompressobj()
        try: r = z.decompress(d[m.start():], 1 << 26)
        except zlib.error: continue
        if z.eof and b'NVIDIA NVVM' in r[:80]: yield '%s%x' % (letter, m.start()), r.decode('latin1')

def fnv(text):
    h = 0xcbf29ce484222325
    for b in text.replace('\r', '').encode('latin1'): h = (h ^ b) * 0x100000001b3 & 0xffffffffffffffff
    return h

def main():
    here = os.path.dirname(os.path.abspath(__file__))
    rt = open(os.path.join(here, 'runtime.h.metal')).read()
    ok = bad = 0
    gall = bytearray()
    index = []
    hashes = []
    if sys.argv[1] == '--ptx':
        items = [('m0', open(sys.argv[2]).read())]
        os.makedirs(sys.argv[3], exist_ok=True)
    else:
        items = [x for i, p in enumerate([sys.argv[2]] + sys.argv[4:]) for x in modules(p, 'mtuvw'[i])]
        os.makedirs(sys.argv[3], exist_ok=True)
    for name, text in items:
        try:
            m = Module(text, name)
            code = m.msl()
            hashes.append('%016x %s' % (fnv(text), name))
            while len(gall) % 16: gall.append(0)
            base = len(gall)
            gall += m.gdata
            index += ['%s_%s %s' % (name, f.name, name) for f in m.funcs]
            with open(os.path.join(sys.argv[3], name + '.metal'), 'w') as f:
                f.write(rt + '\n#define GBASE_%s %dul\n' % (name, base) + code)
            ok += 1
            print('ok   %s  %7d -> %7d  %s' % (name, len(text), len(code), ' '.join(f.name for f in m.funcs)))
        except (Bad, KeyError, TypeError, IndexError) as e:
            bad += 1
            print('FAIL %s  %s: %s' % (name, type(e).__name__, e))
    out = sys.argv[3]
    open(os.path.join(out, 'modules.txt'), 'w').write('\n'.join(hashes) + '\n')
    open(os.path.join(out, 'globals.bin'), 'wb').write(gall)
    open(os.path.join(out, 'programs.txt'), 'w').write('\n'.join(index) + '\n')
    open(os.path.join(out, 'launch.metal'), 'w').write(rt + open(os.path.join(here, 'launch.metal')).read())
    print('%d translated, %d failed' % (ok, bad))
    return bad

if __name__ == '__main__':
    sys.setrecursionlimit(200000)
    threading.stack_size(512 << 20)
    rc = []
    t = threading.Thread(target=lambda: rc.append(main()))
    t.start()
    t.join()
    sys.exit(1 if not rc or rc[0] else 0)
