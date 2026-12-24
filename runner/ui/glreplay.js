// glreplay.js - replays the HMI's GLES2 command stream (graphics/sgl/sgl_remote.c) with WebGL2 on the host GPU.
// Stream: little-endian 32-bit words; command header = op << 24 | payload words; blobs = u32 byte length + data (padded).
'use strict';
const GLR = (() => {
  const OP = { NOP: 0, ENABLE: 1, DISABLE: 2, VIEWPORT: 3, SCISSOR: 4, DEPTHRANGE: 5, CLEARCOLOR: 6, CLEARDEPTH: 7, CLEARSTENCIL: 8,
    CLEAR: 9, COLORMASK: 10, DEPTHMASK: 11, DEPTHFUNC: 12, BLENDFUNC: 13, BLENDEQ: 14, BLENDCOLOR: 15, CULLFACE: 16, FRONTFACE: 17,
    LINEWIDTH: 18, POLYOFFSET: 19, STENCILFUNC: 20, STENCILMASK: 21, STENCILOP: 22,
    BINDBUFFER: 30, BUFFERDATA: 31, BUFFERSUBDATA: 32, DELBUFFER: 33,
    ACTIVETEX: 40, BINDTEX: 41, TEXPARAM: 42, TEXIMAGE: 43, TEXSUBIMAGE: 44, DELTEX: 45, GENMIPMAP: 46, COPYTEXIMAGE: 47, COPYTEXSUB: 48,
    BINDRB: 50, RBSTORAGE: 51, DELRB: 52, BINDFB: 53, FBTEX: 54, FBRB: 55, DELFB: 56,
    SHADER: 60, SHADERBIN: 61, DELSHADER: 62, PROGRAM: 63, ATTACH: 64, DETACH: 65, LINK: 66, USEPROGRAM: 67, DELPROGRAM: 68,
    UNIFORMF: 70, UNIFORMI: 71, UNIFORMMAT: 72, VATTRIB: 80, ENABLEVA: 81, DISABLEVA: 82, VAPTR: 83, CLIENTARRAY: 84,
    DRAWARRAYS: 90, DRAWELEMENTS: 91, SWAP: 100, SURFACE: 101, MARK: 103 };
  const SCREEN_W = 1280, SCREEN_H = 480;
  let gl, canvas, log = () => {}, onFrame = () => {};
  const shaderSrc = new Map();               // "hash_len" -> GLSL source
  let S;                                     // replay state (reset per session)
  const warned = new Set();
  const warn = m => { if (!warned.has(m)) { warned.add(m); log('glreplay: ' + m); } };

  function reset() {
    if (S) {   // drop the previous session's objects
      for (const m of [S.tex, S.buf, S.rb]) for (const o of m.values()) { try { gl.deleteTexture(o); gl.deleteBuffer(o); gl.deleteRenderbuffer(o); } catch (e) {} }
      for (const f of S.fb.values()) gl.deleteFramebuffer(f);
      for (const s of S.surf.values()) { gl.deleteFramebuffer(s.fbo); gl.deleteTexture(s.tex); gl.deleteRenderbuffer(s.ds); }
    }
    S = { tex: new Map(), buf: new Map(), fb: new Map(), rb: new Map(), sh: new Map(), prog: new Map(), surf: new Map(),
          curSurf: 0, curFb: 0, curProg: null, arrayBuf: 0, elemBuf: 0, scissor: false, client: null,
          stream: [], streamIdx: gl.createBuffer(), frames: 0, draws: 0 };
    for (let i = 0; i < 16; i++) S.stream.push(gl.createBuffer());
    gl.bindFramebuffer(gl.FRAMEBUFFER, null); gl.useProgram(null);
    gl.bindBuffer(gl.ARRAY_BUFFER, null); gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, null);
    for (let i = 0; i < 16; i++) gl.disableVertexAttribArray(i);
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4); gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false); gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, false);
    for (const c of [gl.BLEND, gl.DEPTH_TEST, gl.STENCIL_TEST, gl.CULL_FACE, gl.SCISSOR_TEST, gl.POLYGON_OFFSET_FILL]) gl.disable(c);
    gl.enable(gl.DITHER);
    canvas.width = SCREEN_W; canvas.height = SCREEN_H;
    gl.bindFramebuffer(gl.FRAMEBUFFER, null); gl.viewport(0, 0, SCREEN_W, SCREEN_H); gl.clearColor(0, 0, 0, 1); gl.clear(gl.COLOR_BUFFER_BIT);
  }

  // guest names -> objects (created on first use, like GLES does on bind)
  const getTex = id => { if (!id) return null; let t = S.tex.get(id); if (!t) { t = gl.createTexture(); t._fresh = true; S.tex.set(id, t); } return t; };
  const getBuf = id => { if (!id) return null; let b = S.buf.get(id); if (!b) { b = gl.createBuffer(); S.buf.set(id, b); } return b; };
  const getRb = id => { if (!id) return null; let r = S.rb.get(id); if (!r) { r = gl.createRenderbuffer(); S.rb.set(id, r); } return r; };
  const getFb = id => { if (!id) return null; let f = S.fb.get(id); if (!f) { f = gl.createFramebuffer(); S.fb.set(id, f); } return f; };
  function fbObj(id) { if (id) return getFb(id); const s = S.surf.get(S.curSurf); return s ? s.fbo : null; }
  function bindGuestFb() { gl.bindFramebuffer(gl.FRAMEBUFFER, fbObj(S.curFb)); }

  function surface(id, w, h, x, y, native) {
    let s = S.surf.get(id);
    if (!s || s.w !== w || s.h !== h) {
      if (s) { gl.deleteFramebuffer(s.fbo); gl.deleteTexture(s.tex); gl.deleteRenderbuffer(s.ds); }
      s = { fbo: gl.createFramebuffer(), tex: gl.createTexture(), ds: gl.createRenderbuffer(), w, h };
      const at = gl.getParameter(gl.ACTIVE_TEXTURE), tb = gl.getParameter(gl.TEXTURE_BINDING_2D), rb = gl.getParameter(gl.RENDERBUFFER_BINDING);
      gl.activeTexture(gl.TEXTURE0); const t0 = gl.getParameter(gl.TEXTURE_BINDING_2D);
      gl.bindTexture(gl.TEXTURE_2D, s.tex); gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, w, h, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
      gl.bindTexture(gl.TEXTURE_2D, t0); gl.activeTexture(at); if (at === gl.TEXTURE0) gl.bindTexture(gl.TEXTURE_2D, tb);
      gl.bindRenderbuffer(gl.RENDERBUFFER, s.ds); gl.renderbufferStorage(gl.RENDERBUFFER, gl.DEPTH24_STENCIL8, w, h); gl.bindRenderbuffer(gl.RENDERBUFFER, rb);
      gl.bindFramebuffer(gl.FRAMEBUFFER, s.fbo);
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, s.tex, 0);
      gl.framebufferRenderbuffer(gl.FRAMEBUFFER, gl.DEPTH_STENCIL_ATTACHMENT, gl.RENDERBUFFER, s.ds);
      S.surf.set(id, s);
    }
    s.x = x; s.y = y; s.native = native;
    S.curSurf = id; bindGuestFb();
  }
  function swap(id) {
    const s = S.surf.get(id); S.frames++;
    if (s && s.native) {
      gl.bindFramebuffer(gl.READ_FRAMEBUFFER, s.fbo); gl.bindFramebuffer(gl.DRAW_FRAMEBUFFER, null);
      if (S.scissor) gl.disable(gl.SCISSOR_TEST);
      const y0 = SCREEN_H - s.y - s.h;
      gl.blitFramebuffer(0, 0, s.w, s.h, s.x, y0, s.x + s.w, y0 + s.h, gl.COLOR_BUFFER_BIT, gl.NEAREST);
      if (S.scissor) gl.enable(gl.SCISSOR_TEST);
      bindGuestFb();
    }
    onFrame(S.frames);
  }

  function fixSource(src, kind) {
    let s = src.replace(/^\s*#extension\s+GL_EXT_gpu_shader4\s*:\s*\w+\s*$/mg, '');
    if (kind === gl.FRAGMENT_SHADER && !/^\s*precision\s+\w+\s+float/m.test(s)) s = 'precision mediump float;\n' + s;
    return s;
  }
  function shaderBin(id, hash, len, type) {
    const key = (hash >>> 0).toString(16).padStart(8, '0') + '_' + len, src = shaderSrc.get(key);
    let o = S.sh.get(id); if (o && o.type !== type) { gl.deleteShader(o.obj); o = null; }
    if (!o) { o = { obj: gl.createShader(type), type }; S.sh.set(id, o); }
    if (!src) { warn('no GLSL source for shader binary ' + key); return; }
    gl.shaderSource(o.obj, fixSource(src, type)); gl.compileShader(o.obj);
    if (!gl.getShaderParameter(o.obj, gl.COMPILE_STATUS)) warn('compile ' + key + ': ' + gl.getShaderInfoLog(o.obj));
  }
  function link(id, ok, text) {
    const p = S.prog.get(id); if (!p) return;
    p.uni = [];
    if (!ok) return;
    const lines = text.split('\n');
    for (const l of lines) { const f = l.split(' '); if (f[0] === 'A') gl.bindAttribLocation(p.obj, +f[1], f[2]); }
    for (const sid of p.shaders) { const sh = S.sh.get(sid); if (sh && !p.attached.has(sid)) { gl.attachShader(p.obj, sh.obj); p.attached.add(sid); } }
    gl.linkProgram(p.obj);
    if (!gl.getProgramParameter(p.obj, gl.LINK_STATUS)) { warn('link program ' + id + ': ' + gl.getProgramInfoLog(p.obj)); return; }
    for (const l of lines) {
      const f = l.split(' '); if (f[0] !== 'U') continue;
      const loc = +f[1], index = +f[2], count = +f[3], name = f[4];
      p.uni[loc] = gl.getUniformLocation(p.obj, count > 1 ? `${name}[${index}]` : name);
    }
  }

  const ROUND4 = n => (n + 3) & ~3;
  function exec(u8, off, len) {
    const dv = new DataView(u8.buffer, u8.byteOffset + off, len), end = len;
    const u = i => dv.getUint32(i, true), s32 = i => dv.getInt32(i, true), f = i => dv.getFloat32(i, true);
    let p = 0;
    while (p + 4 <= end) {
      const h = u(p), op = h >>> 24, n = h & 0xffffff, a = p + 4; p = a + 4 * n;
      if (p > end) { warn('truncated command ' + op); break; }
      const blob = k => { const bl = u(a + 4 * k); return new Uint8Array(u8.buffer, u8.byteOffset + off + a + 4 * k + 4, bl); };
      switch (op) {
        case OP.NOP: break;
        case OP.ENABLE: { const c = u(a); if (c === gl.SCISSOR_TEST) S.scissor = true; gl.enable(c); break; }
        case OP.DISABLE: { const c = u(a); if (c === gl.SCISSOR_TEST) S.scissor = false; gl.disable(c); break; }
        case OP.VIEWPORT: gl.viewport(s32(a), s32(a + 4), s32(a + 8), s32(a + 12)); break;
        case OP.SCISSOR: gl.scissor(s32(a), s32(a + 4), s32(a + 8), s32(a + 12)); break;
        case OP.DEPTHRANGE: gl.depthRange(f(a), f(a + 4)); break;
        case OP.CLEARCOLOR: gl.clearColor(f(a), f(a + 4), f(a + 8), f(a + 12)); break;
        case OP.CLEARDEPTH: gl.clearDepth(f(a)); break;
        case OP.CLEARSTENCIL: gl.clearStencil(s32(a)); break;
        case OP.CLEAR: gl.clear(u(a)); break;
        case OP.COLORMASK: gl.colorMask(!!u(a), !!u(a + 4), !!u(a + 8), !!u(a + 12)); break;
        case OP.DEPTHMASK: gl.depthMask(!!u(a)); break;
        case OP.DEPTHFUNC: gl.depthFunc(u(a)); break;
        case OP.BLENDFUNC: gl.blendFuncSeparate(u(a), u(a + 4), u(a + 8), u(a + 12)); break;
        case OP.BLENDEQ: gl.blendEquationSeparate(u(a), u(a + 4)); break;
        case OP.BLENDCOLOR: gl.blendColor(f(a), f(a + 4), f(a + 8), f(a + 12)); break;
        case OP.CULLFACE: gl.cullFace(u(a)); break;
        case OP.FRONTFACE: gl.frontFace(u(a)); break;
        case OP.LINEWIDTH: gl.lineWidth(f(a)); break;
        case OP.POLYOFFSET: gl.polygonOffset(f(a), f(a + 4)); break;
        case OP.STENCILFUNC: gl.stencilFuncSeparate(u(a), u(a + 4), s32(a + 8), u(a + 12)); break;
        case OP.STENCILMASK: gl.stencilMaskSeparate(u(a), u(a + 4)); break;
        case OP.STENCILOP: gl.stencilOpSeparate(u(a), u(a + 4), u(a + 8), u(a + 12)); break;
        case OP.BINDBUFFER: { const t = u(a), id = u(a + 4); if (t === gl.ELEMENT_ARRAY_BUFFER) S.elemBuf = id; else S.arrayBuf = id; gl.bindBuffer(t, getBuf(id)); break; }
        case OP.BUFFERDATA: { const d = blob(2); gl.bufferData(u(a), d.length ? d : 4, u(a + 4) || gl.STATIC_DRAW); break; }
        case OP.BUFFERSUBDATA: gl.bufferSubData(u(a), u(a + 4), blob(2)); break;
        case OP.DELBUFFER: { const id = u(a), b = S.buf.get(id); if (b) { gl.deleteBuffer(b); S.buf.delete(id); } break; }
        case OP.ACTIVETEX: gl.activeTexture(gl.TEXTURE0 + u(a)); break;
        case OP.BINDTEX: { const t = getTex(u(a + 4)); gl.bindTexture(u(a), t);
          if (t && t._fresh) { t._fresh = false; gl.texParameteri(u(a), gl.TEXTURE_MIN_FILTER, gl.LINEAR); } break; }
        case OP.TEXPARAM: { const t = u(a), pn = u(a + 4); let v = s32(a + 8);
          if (pn === gl.TEXTURE_MIN_FILTER && v !== gl.NEAREST && v !== gl.LINEAR) v = (v === gl.NEAREST_MIPMAP_NEAREST) ? gl.NEAREST : gl.LINEAR;   // level 0 only
          if (pn === gl.TEXTURE_MIN_FILTER || pn === gl.TEXTURE_MAG_FILTER || pn === gl.TEXTURE_WRAP_S || pn === gl.TEXTURE_WRAP_T) gl.texParameteri(t, pn, v);
          break; }
        case OP.TEXIMAGE: { const t = u(a), lvl = u(a + 4), w = u(a + 16), hh = u(a + 20), d = blob(6);
          if (lvl) break;
          gl.texImage2D(t, 0, gl.RGBA, w, hh, 0, gl.RGBA, gl.UNSIGNED_BYTE, d.length ? d : null); break; }
        case OP.TEXSUBIMAGE: { const t = u(a), lvl = u(a + 4), d = blob(6);
          if (lvl || !d.length) break;
          gl.texSubImage2D(t, 0, s32(a + 8), s32(a + 12), u(a + 16), u(a + 20), gl.RGBA, gl.UNSIGNED_BYTE, d); break; }
        case OP.DELTEX: { const id = u(a), t = S.tex.get(id); if (t) { gl.deleteTexture(t); S.tex.delete(id); } break; }
        case OP.GENMIPMAP: break;                                       // level 0 only (min filter mapped to non-mipmap)
        case OP.COPYTEXIMAGE: if (!u(a + 4)) gl.copyTexImage2D(u(a), 0, u(a + 8), s32(a + 12), s32(a + 16), s32(a + 20), s32(a + 24), 0); break;
        case OP.COPYTEXSUB: if (!u(a + 4)) gl.copyTexSubImage2D(u(a), 0, s32(a + 8), s32(a + 12), s32(a + 16), s32(a + 20), s32(a + 24), s32(a + 28)); break;
        case OP.BINDRB: gl.bindRenderbuffer(gl.RENDERBUFFER, getRb(u(a))); break;
        case OP.RBSTORAGE: { let fmt = u(a); if (fmt === 0x1908 /*RGBA*/) fmt = gl.RGBA8; gl.renderbufferStorage(gl.RENDERBUFFER, fmt, u(a + 4), u(a + 8)); break; }
        case OP.DELRB: { const id = u(a), r = S.rb.get(id); if (r) { gl.deleteRenderbuffer(r); S.rb.delete(id); } break; }
        case OP.BINDFB: S.curFb = u(a); bindGuestFb(); break;
        case OP.FBTEX: gl.framebufferTexture2D(gl.FRAMEBUFFER, u(a), u(a + 4), getTex(u(a + 8)), 0); break;
        case OP.FBRB: gl.framebufferRenderbuffer(gl.FRAMEBUFFER, u(a), gl.RENDERBUFFER, getRb(u(a + 4))); break;
        case OP.DELFB: { const id = u(a), fb = S.fb.get(id); if (fb) { gl.deleteFramebuffer(fb); S.fb.delete(id); } if (S.curFb === id) { S.curFb = 0; bindGuestFb(); } break; }
        case OP.SHADER: { const id = u(a), old = S.sh.get(id); if (old) gl.deleteShader(old.obj); S.sh.set(id, { obj: gl.createShader(u(a + 4)), type: u(a + 4) }); break; }
        case OP.SHADERBIN: shaderBin(u(a), u(a + 4), u(a + 8), u(a + 12)); break;
        case OP.DELSHADER: break;                                        // GL keeps attached shaders alive anyway
        case OP.PROGRAM: { const id = u(a), old = S.prog.get(id); if (old) gl.deleteProgram(old.obj); S.prog.set(id, { obj: gl.createProgram(), shaders: new Set(), attached: new Set(), uni: [] }); break; }
        case OP.ATTACH: { const p = S.prog.get(u(a)); if (p) p.shaders.add(u(a + 4)); break; }
        case OP.DETACH: { const p = S.prog.get(u(a)), sid = u(a + 4), sh = S.sh.get(sid); if (p) { p.shaders.delete(sid); if (p.attached.has(sid) && sh) { gl.detachShader(p.obj, sh.obj); p.attached.delete(sid); } } break; }
        case OP.LINK: link(u(a), u(a + 4), n > 2 ? new TextDecoder().decode(blob(2)) : ''); break;
        case OP.USEPROGRAM: { const p = S.prog.get(u(a)); S.curProg = p || null; gl.useProgram(p ? p.obj : null); break; }
        case OP.DELPROGRAM: { const id = u(a), p = S.prog.get(id); if (p) { gl.deleteProgram(p.obj); S.prog.delete(id); } break; }
        case OP.UNIFORMF: case OP.UNIFORMI: case OP.UNIFORMMAT: {
          const p = S.curProg, loc = p && p.uni[u(a)]; if (!loc) break;
          const nc = u(a + 4), d = blob(3), cnt = d.length / 4;
          if (op === OP.UNIFORMI) { const v = new Int32Array(d.buffer.slice(d.byteOffset, d.byteOffset + d.length));
            (nc === 1 ? gl.uniform1iv : nc === 2 ? gl.uniform2iv : nc === 3 ? gl.uniform3iv : gl.uniform4iv).call(gl, loc, v); }
          else { const v = new Float32Array(d.buffer.slice(d.byteOffset, d.byteOffset + d.length));
            if (op === OP.UNIFORMMAT) (nc === 2 ? gl.uniformMatrix2fv : nc === 3 ? gl.uniformMatrix3fv : gl.uniformMatrix4fv).call(gl, loc, false, v);
            else (nc === 1 ? gl.uniform1fv : nc === 2 ? gl.uniform2fv : nc === 3 ? gl.uniform3fv : gl.uniform4fv).call(gl, loc, v); }
          void cnt; break; }
        case OP.VATTRIB: gl.vertexAttrib4f(u(a), f(a + 4), f(a + 8), f(a + 12), f(a + 16)); break;
        case OP.ENABLEVA: gl.enableVertexAttribArray(u(a)); break;
        case OP.DISABLEVA: gl.disableVertexAttribArray(u(a)); break;
        case OP.VAPTR: { const t = u(a + 8); if (t === 0x140C) { warn('GL_FIXED vertex data not supported'); break; }
          gl.vertexAttribPointer(u(a), u(a + 4), t, !!u(a + 12), u(a + 16), u(a + 20)); break; }
        case OP.CLIENTARRAY: { const i = u(a), t = u(a + 8), lo = u(a + 20), d = blob(6);
          if (t === 0x140C) { warn('GL_FIXED vertex data not supported'); break; }
          gl.bindBuffer(gl.ARRAY_BUFFER, S.stream[i]); gl.bufferData(gl.ARRAY_BUFFER, d, gl.STREAM_DRAW);
          gl.vertexAttribPointer(i, u(a + 4), t, !!u(a + 12), u(a + 16), 0);
          S.client = lo; break; }
        case OP.DRAWARRAYS: {
          const mode = u(a), first = s32(a + 4), count = s32(a + 8);
          if (S.client !== null) { gl.drawArrays(mode, 0, count); gl.bindBuffer(gl.ARRAY_BUFFER, getBuf(S.arrayBuf)); S.client = null; }
          else gl.drawArrays(mode, first, count);
          S.draws++; break; }
        case OP.DRAWELEMENTS: {
          const mode = u(a), count = u(a + 4), type = u(a + 8), offs = u(a + 12), d = blob(4), lo = S.client || 0;
          if (d.length) {
            let idx = d;
            if (lo) { const src = type === gl.UNSIGNED_BYTE ? new Uint8Array(d) : type === gl.UNSIGNED_SHORT ? new Uint16Array(d.buffer.slice(d.byteOffset, d.byteOffset + d.length))
                                                         : new Uint32Array(d.buffer.slice(d.byteOffset, d.byteOffset + d.length));
              const r = new src.constructor(src.length); for (let k = 0; k < src.length; k++) r[k] = src[k] - lo; idx = r; }
            gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, S.streamIdx); gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, idx, gl.STREAM_DRAW);
            gl.drawElements(mode, count, type, 0);
            gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, getBuf(S.elemBuf));
          } else {
            if (lo) warn('element buffer with client arrays starting at vertex ' + lo);
            gl.drawElements(mode, count, type, offs);
          }
          if (S.client !== null) { gl.bindBuffer(gl.ARRAY_BUFFER, getBuf(S.arrayBuf)); S.client = null; }
          S.draws++; break; }
        case OP.SURFACE: surface(u(a + 4), u(a + 8), u(a + 12), s32(a + 16), s32(a + 20), u(a + 24)); break;
        case OP.SWAP: swap(u(a)); break;
        case OP.MARK: break;
        default: warn('unknown op ' + op);
      }
    }
  }

  return {
    init(g, c, logFn, frameFn) { gl = g; canvas = c; log = logFn; onFrame = frameFn; },
    setShaders(list) { for (const s of list) shaderSrc.set(s.key, s.src); },
    reset, exec,
    stats() { return S ? { frames: S.frames, draws: S.draws, textures: S.tex.size, programs: S.prog.size } : null; },
    checkError() { const e = gl.getError(); if (e) warn('GL error 0x' + e.toString(16)); },
  };
})();
