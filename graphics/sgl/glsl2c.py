#!/usr/bin/env python3
"""GLSL ES 1.00 -> C translator for the sgl software renderer.

Each shader becomes a C function plus tables of its attributes / uniforms / varyings:
   vertex:   void main_N(const sgl_sctx *x, const float *U, const sgl_v4 *A, sgl_v4 *V, sgl_v4 *pos, float *psize)
   fragment: int  main_N(const sgl_sctx *x, const float *U, const sgl_v4 *V, sgl_v4 *color)   (0 = discard)
U is the shader's uniform block (layout in its table), A attribute slots, V varying slots (one sgl_v4 each).
Types: float/int/bool are C scalars, vecN/ivecN/bvecN are sgl_v4 (GCC vector, unused lanes 0), matN are sgl_m4.
   glsl2c.py OUT.c NAME=FILE.vert|FILE.frag ...
"""
import re, sys

def preprocess(src):
    src = src.replace('\r', '')
    src = re.sub(r'/\*.*?\*/', lambda m: '\n' * m.group().count('\n'), src, flags=re.S)
    src = re.sub(r'//[^\n]*', '', src)
    out, defs, fdefs, stack = [], {}, {}, []
    active = lambda: all(stack)
    def call_args(line, i):
        # line[i] == '(' ; return (args, end) with balanced parentheses
        depth, cur, args = 0, '', []
        while i < len(line):
            c = line[i]
            if c == '(':
                depth += 1
                if depth > 1: cur += c
            elif c == ')':
                depth -= 1
                if depth == 0: args.append(cur); return args, i + 1
                cur += c
            elif c == ',' and depth == 1: args.append(cur); cur = ''
            else: cur += c
            i += 1
        return None, i
    def expand(line):
        for _ in range(20):
            new = re.sub(r'\b[A-Za-z_]\w*\b', lambda m: defs.get(m.group(), m.group()), line)
            out2, i = '', 0
            for m in re.finditer(r'\b([A-Za-z_]\w*)\s*\(', new):
                if m.start() < i or m.group(1) not in fdefs: continue
                args, end = call_args(new, m.end() - 1)
                if args is None: continue
                params, body = fdefs[m.group(1)]
                rep = body
                for pn, av in zip(params, args):
                    rep = re.sub(r'\b%s\b' % re.escape(pn), lambda _m, av=av: '(' + av.strip() + ')', rep)
                out2 += new[i:m.start()] + '(' + rep + ')'; i = end
            new = out2 + new[i:]
            if new == line: break
            line = new
        return line
    def cond(expr):
        expr = re.sub(r'defined\s*\(\s*(\w+)\s*\)', lambda m: '1' if m.group(1) in defs else '0', expr)
        expr = re.sub(r'defined\s+(\w+)', lambda m: '1' if m.group(1) in defs else '0', expr)
        expr = expand(expr).replace('&&', ' and ').replace('||', ' or ')
        expr = re.sub(r'!(?!=)', ' not ', expr)
        expr = re.sub(r'\b[A-Za-z_]\w*\b', lambda m: m.group() if m.group() in ('and', 'or', 'not') else '0', expr)
        try: return bool(eval(expr))
        except Exception: return False
    for line in src.split('\n'):
        s = line.strip()
        if s.startswith('#'):
            d = s[1:].strip(); kw = d.split()[0] if d.split() else ''
            rest = d[len(kw):].strip()
            if kw == 'ifdef': stack.append(rest.split()[0] in defs)
            elif kw == 'ifndef': stack.append(rest.split()[0] not in defs)
            elif kw == 'if': stack.append(cond(rest))
            elif kw == 'elif': stack[-1] = (not stack[-1]) and cond(rest)
            elif kw == 'else': stack[-1] = not stack[-1]
            elif kw == 'endif': stack.pop()
            elif kw == 'define' and active():
                fm = re.match(r'(\w+)\(([^)]*)\)\s*(.*)', rest)
                if fm: fdefs[fm.group(1)] = ([x.strip() for x in fm.group(2).split(',') if x.strip()], fm.group(3))
                else:
                    m = re.match(r'(\w+)\s*(.*)', rest)
                    if m: defs[m.group(1)] = m.group(2)
            elif kw == 'undef' and active(): defs.pop(rest.split()[0], None)
            out.append(''); continue
        out.append(expand(line) if active() else '')
    return '\n'.join(out)

TOK = re.compile(r'\s*(?:(\d+\.\d*(?:[eE][-+]?\d+)?|\.\d+(?:[eE][-+]?\d+)?|\d+[eE][-+]?\d+|0[xX][0-9a-fA-F]+|\d+)|([A-Za-z_]\w*)|(\+\+|--|\+=|-=|\*=|/=|==|!=|<=|>=|&&|\|\||\^\^|[-+*/%<>=!?:;,.(){}\[\]~&|^]))')
def lex(src):
    toks, i = [], 0
    while True:
        m = TOK.match(src, i)
        if not m or m.end() == i:
            if src[i:].strip(): raise SyntaxError('bad char near %r' % src[i:i + 20])
            break
        i = m.end()
        if m.group(1): toks.append(('num', m.group(1)))
        elif m.group(2): toks.append(('id', m.group(2)))
        else: toks.append(('op', m.group(3)))
    toks.append(('eof', ''))
    return toks

VEC = {'float': ('f', 1), 'vec2': ('f', 2), 'vec3': ('f', 3), 'vec4': ('f', 4),
       'int': ('i', 1), 'ivec2': ('i', 2), 'ivec3': ('i', 3), 'ivec4': ('i', 4),
       'bool': ('b', 1), 'bvec2': ('b', 2), 'bvec3': ('b', 3), 'bvec4': ('b', 4)}
MAT = {'mat2': 2, 'mat3': 3, 'mat4': 4}
def is_vec(t): return t in VEC and VEC[t][1] > 1
def is_scalar(t): return t in VEC and VEC[t][1] == 1
def comps(t):
    if t in VEC: return VEC[t][1]
    if t in MAT: return MAT[t] * MAT[t]
    return 1
def vec_of(base, n):
    if n == 1: return {'f': 'float', 'i': 'int', 'b': 'bool'}[base]
    return {'f': 'vec', 'i': 'ivec', 'b': 'bvec'}[base] + str(n)
def ctype(t, structs):
    if is_scalar(t): return {'float': 'float', 'int': 'int', 'bool': 'int'}[t]
    if t in VEC: return 'sgl_v4'
    if t in MAT: return 'sgl_m4'
    if t in ('sampler2D', 'samplerCube'): return 'int'
    if t in structs: return 'struct ' + structs['__prefix__'] + t
    raise TypeError('unknown type ' + t)
def slots(t):     # sgl_v4 slots a varying of type t occupies
    return MAT[t] if t in MAT else 1
SWZ = {c: i for s in ('xyzw', 'rgba', 'stpq') for i, c in enumerate(s)}

class Shader:
    def __init__(self, src, name, kind):
        self.toks = lex(preprocess(src)); self.p = 0
        self.name, self.kind = name, kind
        self.structs = {'__prefix__': 's_%s_' % name}      # name -> [(field, type, alen)]
        self.globals = {}      # name -> dict(storage, type, alen, off, init)
        self.attrs, self.unis, self.vars = [], [], []
        self.funcs = {}        # name -> [(ret, [(ptype, qual, alen)], cname)]
        self.code = []
        self.ulen = 0; self.vlen = 0; self.tmp = 0
        self.scopes = []; self.cur_main = False; self.cur_ret = 'void'
        self.uses_fragcoord = False

    def peek(self, k=0): return self.toks[self.p + k]
    def next(self): t = self.toks[self.p]; self.p += 1; return t
    def accept(self, v):
        if self.peek()[1] == v and self.peek()[0] != 'num': self.p += 1; return True
        return False
    def expect(self, v):
        t = self.next()
        if t[1] != v: raise SyntaxError('expected %r got %r (token %d)' % (v, t[1], self.p))
        return t
    def ident(self):
        t = self.next()
        if t[0] != 'id': raise SyntaxError('expected identifier got %r' % t[1])
        return t[1]
    def newtmp(self): self.tmp += 1; return '_t%d' % self.tmp
    def is_type(self, w): return w in VEC or w in MAT or (w in self.structs and w != '__prefix__') or w in ('sampler2D', 'samplerCube', 'void')
    def skip_prec(self):
        while self.peek()[1] in ('lowp', 'mediump', 'highp', 'invariant'): self.p += 1
    def array_size(self):
        e = self.cond_expr()
        try: return int(eval(re.sub(r'[fF]\b', '', e[0])))
        except Exception: raise SyntaxError('array size must be constant: ' + e[0])

    # ---------------- top level
    def parse(self):
        while self.peek()[0] != 'eof':
            if self.accept(';'): continue
            if self.accept('precision'):
                while not self.accept(';'): self.p += 1
                continue
            storage = None
            while self.peek()[1] in ('attribute', 'uniform', 'varying', 'const', 'invariant', 'lowp', 'mediump', 'highp'):
                w = self.next()[1]
                if w in ('attribute', 'uniform', 'varying', 'const'): storage = w
            t = self.parse_struct() if self.peek()[1] == 'struct' else self.next()[1]
            if self.accept(';'): continue
            name = self.ident()
            if self.peek()[1] == '(' and storage is None:
                self.parse_function(t, name); continue
            while True:
                alen = None
                if self.accept('['): alen = self.array_size(); self.expect(']')
                init = None
                if self.accept('='): init = self.skip_initializer()
                self.add_global(storage or 'global', t, name, alen, init)
                if self.accept(','): name = self.ident(); continue
                self.expect(';'); break
        return self

    def skip_initializer(self):
        start = self.p; depth = 0
        while True:
            v = self.peek()[1]
            if self.peek()[0] == 'op' and v in '([': depth += 1
            elif self.peek()[0] == 'op' and v in ')]': depth -= 1
            elif v in (',', ';') and depth == 0 and self.peek()[0] == 'op': break
            self.p += 1
        return start

    def parse_struct(self):
        self.expect('struct'); sname = self.ident(); self.expect('{'); fields = []
        while not self.accept('}'):
            self.skip_prec(); ft = self.next()[1]
            while True:
                fn = self.ident(); alen = None
                if self.accept('['): alen = self.array_size(); self.expect(']')
                fields.append((fn, ft, alen))
                if self.accept(','): continue
                self.expect(';'); break
        self.structs[sname] = fields
        return sname

    def add_global(self, storage, t, name, alen, init):
        n = alen or 1
        g = {'storage': storage, 'type': t, 'alen': alen, 'init': init}
        if storage == 'attribute':
            g['off'] = len(self.attrs); self.attrs.append((name, t))
        elif storage == 'varying':
            g['off'] = self.vlen; self.vlen += slots(t) * n; self.vars.append((name, t, n, g['off']))
        elif storage == 'uniform' and t in self.structs:
            if alen: raise TypeError('arrays of struct uniforms unsupported')
            g['fields'] = {}
            for fn, ft, fa in self.structs[t]:
                if ft in self.structs: raise TypeError('nested struct uniforms unsupported')
                stride = MAT[ft] * 4 if ft in MAT else (4 if is_vec(ft) else 1)
                g['fields'][fn] = (ft, fa, self.ulen, stride)
                self.unis.append((name + '.' + fn, ft, fa or 1, self.ulen)); self.ulen += stride * (fa or 1)
        elif storage == 'uniform':
            stride = MAT[t] * 4 if t in MAT else (4 if is_vec(t) else 1)
            g['off'] = self.ulen; g['stride'] = stride; self.ulen += stride * n
            self.unis.append((name, t, n, g['off']))
        self.globals[name] = g

    # ---------------- functions
    def fparams(self):
        if self.kind == 'vert': return 'const sgl_sctx *x, const float *U, const sgl_v4 *A, sgl_v4 *V'
        return 'const sgl_sctx *x, const float *U, const sgl_v4 *V'
    def fargs(self): return 'x, U, A, V' if self.kind == 'vert' else 'x, U, V'

    def parse_function(self, ret, name):
        self.expect('('); params = []
        if not self.accept(')'):
            while True:
                qual = 'in'
                while self.peek()[1] in ('in', 'out', 'inout', 'const', 'lowp', 'mediump', 'highp'):
                    q = self.next()[1]
                    if q in ('out', 'inout'): qual = q
                if self.peek()[1] == 'void' and self.peek(1)[1] == ')': self.p += 2; break
                pt = self.next()[1]
                pn = self.ident() if self.peek()[0] == 'id' else '_p%d' % len(params)
                alen = None
                if self.accept('['): alen = self.array_size(); self.expect(']')
                params.append((pt, pn, qual, alen))
                if self.accept(','): continue
                self.expect(')'); break
        sig = [(p[0], p[2], p[3]) for p in params]
        lst = self.funcs.setdefault(name, [])
        ent = [e for e in lst if [s[0] for s in e[1]] == [s[0] for s in sig]]
        if ent: cname = ent[0][2]
        else:
            cname = 'main_' + self.name if name == 'main' else 'f_%s_%s%d' % (self.name, name, len(lst))
            lst.append((ret, sig, cname))
        if self.accept(';'): return          # prototype
        self.scopes = [{}]
        for pt, pn, qual, alen in params:
            self.scopes[-1][pn] = (pt, alen, ('(*p_%s)' % pn) if (qual != 'in' and not alen) else 'p_' + pn)
        self.cur_ret, self.cur_main = ret, name == 'main'
        body = self.parse_block(False)
        if name == 'main':
            if self.kind == 'vert':
                sig_c = 'static void %s(const sgl_sctx *x, const float *U, const sgl_v4 *A, sgl_v4 *V, sgl_v4 *gl_Position, float *gl_PointSize)' % cname
            else:
                sig_c = 'static int %s(const sgl_sctx *x, const float *U, const sgl_v4 *V, sgl_v4 *gl_FragColor)' % cname
            self.code.append(sig_c + ' {\n  reinit_%s();\n%s%s}\n' % (self.name, body, '  return 1;\n' if self.kind == 'frag' else ''))
        else:
            ps = [self.fparams()] + ['%s %s%s%s' % (ctype(pt, self.structs), '*' if (q != 'in' and not al) else '', 'p_' + pn, '[%d]' % al if al else '')
                                     for pt, pn, q, al in params]
            rt = 'void' if ret == 'void' else ctype(ret, self.structs)
            self.code.append('static %s %s(%s) {\n%s}\n' % (rt, cname, ', '.join(ps), body))
        self.scopes = []

    # ---------------- statements
    def parse_block(self, newscope=True):
        self.expect('{')
        if newscope: self.scopes.append({})
        out = ''
        while not self.accept('}'): out += self.statement()
        if newscope: self.scopes.pop()
        return out

    def sub_statement(self):
        if self.peek()[1] == '{': return self.parse_block()
        self.scopes.append({}); s = self.statement(); self.scopes.pop(); return s

    def zero(self, ty, alen):
        if alen or ty in self.structs or ty in MAT: return '{0}'
        if is_scalar(ty) or ty.startswith('sampler'): return '0'
        return '(sgl_v4){0,0,0,0}'

    def statement(self):
        v = self.peek()[1]
        if self.peek()[0] == 'op' and v == '{': return '  {\n' + self.parse_block() + '  }\n'
        if v == ';': self.p += 1; return ''
        if v == 'if':
            self.p += 1; self.expect('('); c = self.expr(); self.expect(')')
            s = '  if (%s) {\n%s  }' % (c[0], self.sub_statement())
            if self.accept('else'): s += ' else {\n%s  }' % self.sub_statement()
            return s + '\n'
        if v == 'for':
            self.p += 1; self.expect('('); self.scopes.append({})
            init = self.statement().strip()
            cond = '1' if self.peek()[1] == ';' else self.expr()[0]; self.expect(';')
            step = '' if self.peek()[1] == ')' else self.expr()[0]; self.expect(')')
            body = self.sub_statement(); self.scopes.pop()
            return '  { %s for (; %s; %s) {\n%s  } }\n' % (init, cond, step, body)
        if v == 'while':
            self.p += 1; self.expect('('); c = self.expr(); self.expect(')')
            return '  while (%s) {\n%s  }\n' % (c[0], self.sub_statement())
        if v == 'do':
            self.p += 1; body = self.sub_statement(); self.expect('while'); self.expect('(')
            c = self.expr(); self.expect(')'); self.expect(';')
            return '  do {\n%s  } while (%s);\n' % (body, c[0])
        if v == 'return':
            self.p += 1
            if self.accept(';'): return '  return%s;\n' % (' 1' if (self.kind == 'frag' and self.cur_main) else '')
            e = self.expr(); self.expect(';')
            return '  return %s;\n' % self.convert(e, self.cur_ret)
        if v == 'discard': self.p += 1; self.expect(';'); return '  return 0;\n'
        if v in ('break', 'continue'): self.p += 1; self.expect(';'); return '  %s;\n' % v
        save = self.p
        while self.peek()[1] in ('const', 'lowp', 'mediump', 'highp'): self.p += 1
        if self.peek()[0] == 'id' and self.is_type(self.peek()[1]) and self.peek(1)[0] == 'id':
            ty = self.next()[1]; out = ''
            while True:
                name = self.ident(); alen = None
                if self.accept('['): alen = self.array_size(); self.expect(']')
                cname = 'l_%s_%d' % (name, len(self.scopes))
                decl = '%s %s%s' % (ctype(ty, self.structs), cname, '[%d]' % alen if alen else '')
                if self.accept('='):
                    e = self.assign_expr(); out += '  %s = %s;\n' % (decl, self.convert(e, ty))
                else:
                    out += '  %s = %s;\n' % (decl, self.zero(ty, alen))
                self.scopes[-1][name] = (ty, alen, cname)
                if self.accept(','): continue
                self.expect(';'); return out
        self.p = save
        e = self.expr(); self.expect(';')
        return '  %s;\n' % e[0]

    # ---------------- expressions -> (ccode, type, lvalue)
    def expr(self):
        e = self.assign_expr()
        while self.accept(','):
            e2 = self.assign_expr(); e = ('(%s, %s)' % (e[0], e2[0]), e2[1], None)
        return e

    def assign_expr(self):
        lhs = self.cond_expr()
        op = self.peek()[1]
        if self.peek()[0] == 'op' and op in ('=', '+=', '-=', '*=', '/='):
            self.p += 1
            rhs = self.assign_expr()
            if op != '=': rhs = self.binop(op[0], lhs, rhs)
            return self.store(lhs, rhs)
        return lhs

    def store(self, lhs, rhs):
        code, ty, lv = lhs
        if lv is None: raise SyntaxError('assignment to non-lvalue ' + code)
        val = self.convert(rhs, ty)
        if lv[0] == 'swz':
            base, idx = lv[1], lv[2]; t = self.newtmp()
            if len(idx) == 1: return ('(%s[%d] = %s)' % (base, idx[0], val), ty, None)
            parts = ''.join(' %s[%d] = %s[%d];' % (base, i, t, k) for k, i in enumerate(idx))
            return ('({ sgl_v4 %s = %s;%s %s; })' % (t, val, parts, t), ty, None)
        return ('(%s = %s)' % (code, val), ty, None)

    def cond_expr(self):
        c = self.binary(0)
        if self.accept('?'):
            a = self.assign_expr(); self.expect(':'); b = self.assign_expr()
            return ('(%s ? %s : %s)' % (c[0], a[0], self.convert(b, a[1])), a[1], None)
        return c

    PREC = [('||',), ('^^',), ('&&',), ('==', '!='), ('<', '>', '<=', '>='), ('+', '-'), ('*', '/', '%')]
    def binary(self, lvl):
        if lvl == len(self.PREC): return self.unary()
        a = self.binary(lvl + 1)
        while self.peek()[0] == 'op' and self.peek()[1] in self.PREC[lvl]:
            op = self.next()[1]; b = self.binary(lvl + 1)
            a = self.binop(op, a, b)
        return a

    def binop(self, op, a, b):
        ta, tb = a[1], b[1]
        if op in ('&&', '||'): return ('(%s %s %s)' % (a[0], op, b[0]), 'bool', None)
        if op == '^^': return ('(!(%s) != !(%s))' % (a[0], b[0]), 'bool', None)
        if op in ('==', '!='):
            if comps(ta) == 1 and ta not in self.structs: return ('(%s %s %s)' % (a[0], op, self.convert(b, ta)), 'bool', None)
            return ('(%ssgl_eq(%s, %s, %d))' % ('!' if op == '!=' else '', a[0], b[0], comps(ta)), 'bool', None)
        if op in ('<', '>', '<=', '>='): return ('(%s %s %s)' % (a[0], op, b[0]), 'bool', None)
        nm = {'+': 'add', '-': 'sub', '/': 'div', '*': 'mul'}
        if ta in MAT or tb in MAT:
            if op == '*':
                if ta in MAT and tb in MAT: return ('sgl_mmul(%s, %s, %d)' % (a[0], b[0], MAT[ta]), ta, None)
                if ta in MAT and tb in VEC: return ('sgl_mvmul(%s, %s, %d)' % (a[0], b[0], MAT[ta]), tb, None)
                if tb in MAT and ta in VEC: return ('sgl_vmmul(%s, %s, %d)' % (a[0], b[0], MAT[tb]), ta, None)
            if ta in MAT and tb in MAT: return ('sgl_m%s(%s, %s)' % (nm[op], a[0], b[0]), ta, None)
            if ta in MAT: return ('sgl_ms%s(%s, %s)' % (nm[op], a[0], self.convert(b, 'float')), ta, None)
            r = {'+': 'add', '-': 'rsub', '/': 'rdiv', '*': 'mul'}
            return ('sgl_ms%s(%s, %s)' % (r[op], b[0], self.convert(a, 'float')), tb, None)
        if is_vec(ta) or is_vec(tb):
            ty = ta if is_vec(ta) else tb
            ca = a[0] if is_vec(ta) else 'sgl_bc(%s)' % self.convert(a, 'float')
            cb = b[0] if is_vec(tb) else 'sgl_bc(%s)' % self.convert(b, 'float')
            if op == '/': return ('sgl_vdiv(%s, %s)' % (ca, cb), ty, None)
            return ('(%s %s %s)' % (ca, op, cb), ty, None)
        if 'float' in (ta, tb):
            return ('(%s %s %s)' % (self.convert(a, 'float'), op, self.convert(b, 'float')), 'float', None)
        return ('(%s %s %s)' % (a[0], op, b[0]), ta, None)

    def unary(self):
        t = self.peek()
        if t[0] == 'op' and t[1] in ('-', '+', '!', '++', '--'):
            self.p += 1; e = self.unary()
            if t[1] == '-':
                if e[1] in MAT: return ('sgl_msmul(%s, -1.0f)' % e[0], e[1], None)
                return ('(-%s)' % e[0], e[1], None)
            if t[1] == '+': return e
            if t[1] == '!': return ('(!%s)' % e[0], 'bool', None)
            return ('(%s%s)' % (t[1], e[0]), e[1], None)
        return self.postfix(self.primary())

    def postfix(self, e):
        while True:
            if self.accept('.'):
                f = self.ident(); code, ty, lv = e
                if lv and lv[0] == 'ustruct':
                    ft, fa, off, stride = self.globals[lv[1]]['fields'][f]
                    if fa: e = ('U', ft, ('uarr', off, stride))
                    else: e = (self.uaccess('U + %d' % off, ft), ft, None)
                    continue
                if ty in self.structs:
                    ft = [x for x in self.structs[ty] if x[0] == f][0]
                    e = ('%s.%s' % (code, f), ft[1], ('plain',) if lv else None); continue
                if not all(c in SWZ for c in f) or not (is_vec(ty) or is_scalar(ty)): raise SyntaxError('bad swizzle %s on %s' % (f, ty))
                idx = [SWZ[c] for c in f]
                if is_scalar(ty):
                    if len(idx) == 1: continue
                    e = ('sgl_bc(%s)' % code, vec_of(VEC[ty][0], len(idx)), None); continue
                base = VEC[ty][0]
                if len(idx) == 1:
                    e = ('%s[%d]' % (code, idx[0]), vec_of(base, 1), ('swz', code, idx) if lv else None)
                else:
                    ii = idx + [idx[0]] * (4 - len(idx))
                    e = ('sgl_sw(%s, %d, %d, %d, %d)' % (code, ii[0], ii[1], ii[2], ii[3]), vec_of(base, len(idx)),
                         ('swz', code, idx) if lv else None)
                continue
            if self.accept('['):
                i = self.expr(); self.expect(']'); code, ty, lv = e
                ic = '(int)(%s)' % i[0]
                if lv and lv[0] == 'uarr':
                    e = (self.uaccess('U + %d + %d * %s' % (lv[1], lv[2], ic), ty), ty, None); continue
                if lv and lv[0] == 'varr':
                    acc = 'V[%d + %d * %s]' % (lv[1], lv[2], ic) + ('[0]' if is_scalar(ty) else '')
                    e = (acc, ty, ('plain',) if self.kind == 'vert' else None); continue
                if lv and lv[0] == 'arr': e = ('%s[%s]' % (code, ic), ty, ('plain',)); continue
                if ty in MAT: e = ('%s.c[%s]' % (code, ic), 'vec%d' % MAT[ty], ('plain',) if lv else None); continue
                if is_vec(ty): e = ('%s[%s]' % (code, ic), vec_of(VEC[ty][0], 1), ('plain',) if lv else None); continue
                raise TypeError('index into ' + ty)
            if self.peek()[0] == 'op' and self.peek()[1] in ('++', '--'):
                op = self.next()[1]; e = ('(%s%s)' % (e[0], op), e[1], None); continue
            return e

    def uaccess(self, base, ty):
        if ty in MAT: return 'sgl_um(%s, %d)' % (base, MAT[ty])
        if is_vec(ty): return 'sgl_uv(%s)' % base
        if ty in ('int', 'bool') or ty.startswith('sampler'): return '((int)*(%s))' % base
        return '(*(%s))' % base

    def lookup(self, name):
        for s in reversed(self.scopes):
            if name in s: return s[name]
        return None

    def primary(self):
        t = self.next()
        if t[0] == 'num':
            s = t[1]
            if re.match(r'^(0[xX][0-9a-fA-F]+|\d+)$', s): return (str(int(s, 0)), 'int', None)
            if s.endswith('.'): s += '0'
            if s.startswith('.'): s = '0' + s
            return (s + 'f', 'float', None)
        if t[0] == 'op' and t[1] == '(':
            e = self.expr(); self.expect(')'); return ('(%s)' % e[0], e[1], e[2])
        if t[0] != 'id': raise SyntaxError('unexpected %r' % t[1])
        name = t[1]
        if name in ('true', 'false'): return ('1' if name == 'true' else '0', 'bool', None)
        if self.peek()[1] == '(':
            self.p += 1; args = []
            if not self.accept(')'):
                while True:
                    args.append(self.assign_expr())
                    if self.accept(','): continue
                    self.expect(')'); break
            return self.call(name, args)
        loc = self.lookup(name)
        if loc:
            ty, alen, cname = loc
            return (cname, ty, ('arr',) if alen else ('plain',))
        if name == 'gl_FragCoord': self.uses_fragcoord = True; return ('x->fragcoord', 'vec4', None)
        if name == 'gl_FrontFacing': return ('x->front', 'bool', None)
        if name == 'gl_PointCoord': return ('x->pointcoord', 'vec2', None)
        if name == 'gl_Position': return ('(*gl_Position)', 'vec4', ('plain',))
        if name == 'gl_PointSize': return ('(*gl_PointSize)', 'float', ('plain',))
        if name == 'gl_FragColor': return ('(*gl_FragColor)', 'vec4', ('plain',))
        if name in self.globals:
            g = self.globals[name]; st, ty, alen = g['storage'], g['type'], g['alen']
            if st == 'attribute': return ('A[%d]%s' % (g['off'], '[0]' if is_scalar(ty) else ''), ty, None)
            if st == 'varying':
                if alen: return ('V', ty, ('varr', g['off'], slots(ty)))
                return ('V[%d]%s' % (g['off'], '[0]' if is_scalar(ty) else ''), ty, ('plain',) if self.kind == 'vert' else None)
            if st == 'uniform' and 'fields' in g:
                return ('U', ty, ('ustruct', name))
            if st == 'const' and g['init'] is not None and self.toks[g['init']][0] == 'num' and self.toks[g['init'] + 1][1] in (',', ';'):
                v = self.toks[g['init']][1]
                if ty == 'float': return (v + ('0' if v.endswith('.') else '') + ('f' if '.' in v or 'e' in v.lower() else '.0f'), 'float', None)
                return (str(int(float(v))), ty, None)
            if st == 'uniform':
                if alen: return ('U', ty, ('uarr', g['off'], g['stride']))
                return (self.uaccess('U + %d' % g['off'], ty), ty, None)
            return ('g_%s_%s' % (self.name, name), ty, ('arr',) if alen else ('plain',))
        raise NameError('unknown identifier ' + name)

    def convert(self, e, ty):
        code, et = e[0], e[1]
        if et == ty or ty == 'void': return code
        if is_scalar(ty) and is_scalar(et): return '((%s)(%s))' % (ctype(ty, self.structs), code)
        if is_vec(ty) and is_scalar(et): return 'sgl_bc(%s)' % code
        return code

    def once(self, a):
        if re.match(r'^[A-Za-z_]\w*(\[\d+\])?$', a[0]): return a[0], ''
        t = self.newtmp(); return t, '%s %s = %s; ' % ('sgl_m4' if a[1] in MAT else 'sgl_v4', t, a[0])

    def lanes(self, args):
        pre, out = '', []
        for a in args:
            if is_scalar(a[1]): out.append('(float)(%s)' % a[0]); continue
            v, d = self.once(a); pre += d
            if a[1] in MAT:
                n = MAT[a[1]]
                out += ['%s.c[%d][%d]' % (v, c, r) for c in range(n) for r in range(n)]
            else:
                out += ['%s[%d]' % (v, k) for k in range(comps(a[1]))]
        return pre, out

    def call(self, name, args):
        tys = [a[1] for a in args]
        if name in VEC:
            n = VEC[name][1]
            if n == 1:
                if is_vec(tys[0]): return ('((%s)(%s)[0])' % (ctype(name, self.structs), args[0][0]), name, None)
                return ('((%s)(%s))' % (ctype(name, self.structs), args[0][0]), name, None)
            if len(args) == 1 and is_scalar(tys[0]): return ('sgl_bc(%s)' % args[0][0], name, None)
            if len(args) == 1 and is_vec(tys[0]) and comps(tys[0]) >= n: return (args[0][0], name, None)
            pre, ln = self.lanes(args)
            ln = (ln + ['0'] * 4)[:n] + ['0'] * (4 - n)
            body = '(sgl_v4){%s}' % ', '.join(ln)
            return ('({ %s%s; })' % (pre, body) if pre else body, name, None)
        if name in MAT:
            n = MAT[name]
            if len(args) == 1 and is_scalar(tys[0]): return ('sgl_mdiag(%s, %d)' % (self.convert(args[0], 'float'), n), name, None)
            if len(args) == 1 and tys[0] in MAT: return ('sgl_mresize(%s, %d, %d)' % (args[0][0], MAT[tys[0]], n), name, None)
            pre, ln = self.lanes(args)
            cols = ['(sgl_v4){%s}' % ', '.join(ln[c * n:(c + 1) * n] + ['0'] * (4 - n)) for c in range(n)] + ['(sgl_v4){0,0,0,0}'] * (4 - n)
            body = '((sgl_m4){{%s}})' % ', '.join(cols)
            return ('({ %s%s; })' % (pre, body) if pre else body, name, None)
        if name in self.structs:
            fl = self.structs[name]
            return ('((struct %s%s){%s})' % (self.structs['__prefix__'], name, ', '.join(self.convert(a, f[1]) for a, f in zip(args, fl))), name, None)
        if name in self.funcs:
            cands = [f for f in self.funcs[name] if len(f[1]) == len(args)]
            best = [f for f in cands if all(p[0] == a[1] for p, a in zip(f[1], args))] or cands
            if best:
                ret, ptys, cname = best[0]
                cargs = [self.fargs()]
                for a, (pt, q, al) in zip(args, ptys):
                    cargs.append(('&(%s)' % a[0]) if (q != 'in' and not al) else self.convert(a, pt))
                return ('%s(%s)' % (cname, ', '.join(cargs)), ret, None)
        return self.builtin(name, args, tys)

    def builtin(self, name, args, tys):
        T0 = tys[0] if tys else 'float'
        V = is_vec(T0); n0 = comps(T0)
        pf = lambda T: 'v' if is_vec(T) else 'f'
        def gen(fn):
            return ('sgl_%s%s(%s)' % (pf(T0), fn, ', '.join(self.convert(a, T0) for a in args)), T0, None)
        if name in ('texture2D', 'texture2DLod'):
            bias = self.convert(args[2], 'float') if len(args) > 2 else '0.0f'
            return ('sgl_tex2d(x, %s, %s)' % (args[0][0], args[1][0]), 'vec4', None)
        if name == 'texture2DProj':
            return ('sgl_tex2d(x, %s, sgl_proj(%s, %d))' % (args[0][0], args[1][0], comps(args[1][1])), 'vec4', None)
        if name == 'textureCube': return ('x->texcube(x, %s, %s)' % (args[0][0], args[1][0]), 'vec4', None)
        if name in ('sin', 'cos', 'tan', 'asin', 'acos', 'exp', 'log', 'exp2', 'log2', 'sqrt', 'inversesqrt',
                    'abs', 'sign', 'floor', 'ceil', 'fract', 'radians', 'degrees', 'pow'): return gen(name)
        if name == 'atan': return gen('atan' if len(args) == 1 else 'atan2')
        if name in ('min', 'max', 'mod'):
            return ('sgl_%s%s(%s, %s)' % (pf(T0), name, args[0][0], self.convert(args[1], T0)), T0, None)
        if name == 'step':
            T = tys[1]; return ('sgl_%sstep(%s, %s)' % (pf(T), self.convert(args[0], T), args[1][0]), T, None)
        if name in ('clamp', 'mix'):
            return ('sgl_%s%s(%s, %s, %s)' % (pf(T0), name, args[0][0], self.convert(args[1], T0), self.convert(args[2], T0)), T0, None)
        if name == 'smoothstep':
            T = tys[2]
            return ('sgl_%ssmoothstep(%s, %s, %s)' % (pf(T), self.convert(args[0], T), self.convert(args[1], T), args[2][0]), T, None)
        if name == 'dot': return (('sgl_dot(%s, %s, %d)' % (args[0][0], args[1][0], n0)) if V else '(%s * %s)' % (args[0][0], args[1][0]), 'float', None)
        if name == 'length': return (('sgl_length(%s, %d)' % (args[0][0], n0)) if V else 'fabsf(%s)' % args[0][0], 'float', None)
        if name == 'distance':
            if V: return ('sgl_length(%s - %s, %d)' % (args[0][0], args[1][0], n0), 'float', None)
            return ('fabsf(%s - %s)' % (args[0][0], args[1][0]), 'float', None)
        if name == 'normalize': return (('sgl_normalize(%s, %d)' % (args[0][0], n0)) if V else 'sgl_fsign(%s)' % args[0][0], T0, None)
        if name == 'cross': return ('sgl_cross(%s, %s)' % (args[0][0], args[1][0]), 'vec3', None)
        if name == 'reflect': return ('sgl_reflect(%s, %s, %d)' % (args[0][0], args[1][0], n0), T0, None)
        if name == 'refract': return ('sgl_refract(%s, %s, %s, %d)' % (args[0][0], args[1][0], self.convert(args[2], 'float'), n0), T0, None)
        if name == 'faceforward': return ('sgl_faceforward(%s, %s, %s, %d)' % (args[0][0], args[1][0], args[2][0], n0), T0, None)
        if name == 'matrixCompMult': return ('sgl_mcomp(%s, %s)' % (args[0][0], args[1][0]), T0, None)
        if name in ('lessThan', 'lessThanEqual', 'greaterThan', 'greaterThanEqual', 'equal', 'notEqual'):
            return ('sgl_v%s(%s, %s)' % (name, args[0][0], args[1][0]), 'bvec%d' % n0, None)
        if name in ('any', 'all'): return ('sgl_%s(%s, %d)' % (name, args[0][0], n0), 'bool', None)
        if name == 'not': return ('sgl_vnot(%s)' % args[0][0], T0, None)
        raise NameError('unknown function ' + name)

    def emit(self):
        out = []
        for sname, fields in self.structs.items():
            if sname == '__prefix__': continue
            out.append('struct %s%s { %s };' % (self.structs['__prefix__'], sname, ' '.join('%s %s%s;' % (ctype(t, self.structs), f, '[%d]' % a if a else '') for f, t, a in fields)))
        inits = []
        for name, g in self.globals.items():
            if g['storage'] not in ('const', 'global'): continue
            ty, alen = g['type'], g['alen']
            out.append('static %s g_%s_%s%s;' % (ctype(ty, self.structs), self.name, name, '[%d]' % alen if alen else ''))
            if g['init'] is not None:
                save = self.p; self.p = g['init']; self.scopes = [{}]
                e = self.assign_expr(); self.p = save; self.scopes = []
                inits.append('  g_%s_%s = %s;' % (self.name, name, self.convert(e, ty)))
        out.append('static void reinit_%s(void) {\n%s\n}' % (self.name, '\n'.join(inits)))
        for fname, lst in self.funcs.items():
            if fname == 'main': continue
            for ret, sig, cname in lst:
                ps = [self.fparams()] + ['%s %s%s' % (ctype(pt, self.structs), '*' if (q != 'in' and not al) else '', '[%d]' % al if al else '')
                                         for pt, q, al in sig]
                out.append('static %s %s(%s);' % ('void' if ret == 'void' else ctype(ret, self.structs), cname, ', '.join(ps)))
        return '\n'.join(out + self.code)

    def table(self):
        T = lambda t: 'SGL_' + t.upper()
        s = 'static const sgl_sym attrs_%s[] = {%s{0}};\n' % (self.name, ''.join('{"%s", %s, 1, %d}, ' % (n, T(t), i) for i, (n, t) in enumerate(self.attrs)))
        s += 'static const sgl_sym unis_%s[] = {%s{0}};\n' % (self.name, ''.join('{"%s", %s, %d, %d}, ' % (n, T(t), c, o) for n, t, c, o in self.unis))
        s += 'static const sgl_sym vars_%s[] = {%s{0}};\n' % (self.name, ''.join('{"%s", %s, %d, %d}, ' % (n, T(t), c, o) for n, t, c, o in self.vars))
        return s

def translate(name, path, key):
    kind = 'vert' if path.endswith('.vert') else 'frag'
    sh = Shader(open(path, encoding='latin1').read(), name, kind).parse()
    if not any(f[2] == 'main_' + name for f in sh.funcs.get('main', [])): raise SyntaxError('no main()')
    body = sh.emit() + '\n' + sh.table()
    # uniform floats the code actually reads (declared-but-unused uniforms such as 'time' must not affect caching)
    starts = sorted(set(o for n_, t_, c_, o in sh.unis))
    used = [0] * max(sh.ulen, 1)
    for o in set(int(m) for m in re.findall(r'U \+ (\d+)', body)):
        s0 = max([s for s in starts if s <= o] or [o]); nxt = [s for s in starts if s > s0]
        for i in range(s0, nxt[0] if nxt else sh.ulen): used[i] = 1
    body += 'static const unsigned char umask_%s[] = {%s};\n' % (name, ', '.join(map(str, used)))
    entry = (('{0x%sU, %s, %s, (void (*)(void))main_%s, attrs_%s, unis_%s, vars_%s, %d, %d, %d}' %
             (key[0], key[1], 'SGL_VERTEX' if kind == 'vert' else 'SGL_FRAGMENT', name, name, name, name, sh.ulen, sh.vlen, int(sh.uses_fragcoord)))[:-1] +
             ', %d, umask_%s}' % (int(any(v['storage'] == 'global' for v in sh.globals.values())), name))   # serial: writes globals -> not thread safe
    return body, entry

if __name__ == '__main__':
    import os
    out = sys.argv[1]; parts, entries, fails = ['/* generated by glsl2c.py - do not edit */\n#include "sgl_shader.h"'], [], []
    for path in sys.argv[2:]:
        base = os.path.basename(path)
        m = re.match(r'([0-9a-f]{8})_(\d+)\.(vert|frag)$', base)
        name = 's%s_%s' % (m.group(1), m.group(2))
        try:
            b, e = translate(name, path, (m.group(1), m.group(2)))
            parts.append('/* ---- %s ---- */\n%s' % (base, b)); entries.append(e)
        except Exception as ex:
            fails.append('%s: %s: %s' % (base, type(ex).__name__, ex))
    parts.append('const sgl_shader_entry sgl_shader_table[] = {\n  %s,\n  {0}\n};\nconst int sgl_shader_count = %d;' % (',\n  '.join(entries), len(entries)))
    open(out, 'w').write('\n\n'.join(parts) + '\n')
    print('%d shaders translated, %d failed' % (len(entries), len(fails)))
    for f in fails: print('  FAIL', f)
