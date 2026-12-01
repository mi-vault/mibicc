// Client-side JS mirror of mibicc's 4 stages (tokenize -> parse -> type -> codegen)
// Zero DOM dependencies so it runs identically in browsers and Node.js tests.

const KEYWORDS = new Set([
  "return", "if", "else", "while", "for", "int", "char", "void",
  "sizeof", "struct", "union", "typedef", "enum",
  "switch", "case", "default", "break", "continue",
]);

const OPS2 = ["==", "!=", "<=", ">=", "->", "++", "--", "&&", "||", "+=", "-=", "*=", "/="];
const PUNCT1 = new Set("+-*/()<>=;{},&[].!?:".split(""));

const TY_VOID = { kind: "TY_VOID", size: 1, align: 1 };
const TY_CHAR = { kind: "TY_CHAR", size: 1, align: 1 };
const TY_INT = { kind: "TY_INT", size: 8, align: 8 };

const isIntTy = (ty) => ty.kind === "TY_CHAR" || ty.kind === "TY_INT";
const ptrTo = (base) => ({ kind: "TY_PTR", size: 8, align: 8, base });
const arrOf = (base, len) => ({ kind: "TY_ARRAY", size: base.size * len, align: base.align, base, arrayLen: len });
const funcTy = (ret, params) => ({ kind: "TY_FUNC", size: 1, align: 1, returnTy: ret, params });
const alignTo = (n, a) => (a <= 1 ? n : Math.ceil(n / a) * a);

function formatTy(ty) {
  if (!ty) return "?";
  switch (ty.kind) {
    case "TY_VOID": return "void";
    case "TY_CHAR": return "char";
    case "TY_INT": return "int";
    case "TY_PTR": return `${formatTy(ty.base)}*`;
    case "TY_ARRAY": return `${formatTy(ty.base)}[${ty.arrayLen}]`;
    case "TY_STRUCT": return `struct(${ty.size}B)`;
    case "TY_UNION": return `union(${ty.size}B)`;
    case "TY_FUNC": return `${formatTy(ty.returnTy)}()`;
    default: return ty.kind;
  }
}

function makeError(src, pos, msg) {
  const before = src.slice(0, pos);
  const lineNo = before.split("\n").length;
  const lineStart = before.lastIndexOf("\n") + 1;
  let lineEnd = src.indexOf("\n", pos);
  if (lineEnd === -1) lineEnd = src.length;
  const lineText = src.slice(lineStart, lineEnd).replace(/\r$/, "");
  const col = pos - lineStart;
  const err = new Error(`line ${lineNo}: ${lineText}\n${" ".repeat(col + 7 + String(lineNo).length)}^ ${msg}`);
  err.lineNo = lineNo;
  err.col = col + 1;
  return err;
}

export function tokenize(src) {
  const tokens = [];
  let p = 0;

  while (p < src.length) {
    if (src.startsWith("//", p)) {
      p += 2;
      while (p < src.length && src[p] !== "\n") p++;
      continue;
    }
    if (src.startsWith("/*", p)) {
      const end = src.indexOf("*/", p + 2);
      if (end === -1) throw makeError(src, p, "unclosed block comment");
      p = end + 2;
      continue;
    }
    if (/\s/.test(src[p])) {
      p++;
      continue;
    }
    if (src[p] === '"') {
      const start = p++;
      const bytes = [];
      while (p < src.length && src[p] !== '"') {
        if (src[p] === "\n") throw makeError(src, start, "unclosed string literal");
        if (src[p] === "\\") {
          p++;
          const esc = { a: 7, b: 8, t: 9, n: 10, v: 11, f: 12, r: 13 };
          if (p >= src.length) throw makeError(src, start, "unclosed escape");
          if (esc[src[p]] !== undefined) {
            bytes.push(esc[src[p++]]);
          } else if (src[p] === "x") {
            p++;
            const m = /^[0-9a-fA-F]+/.exec(src.slice(p));
            if (!m) throw makeError(src, p, "invalid hex escape");
            bytes.push(parseInt(m[0], 16) & 0xff);
            p += m[0].length;
          } else if (/[0-7]/.test(src[p])) {
            const m = /^[0-7]{1,3}/.exec(src.slice(p));
            bytes.push(parseInt(m[0], 8) & 0xff);
            p += m[0].length;
          } else {
            bytes.push(src.charCodeAt(p++) & 0xff);
          }
        } else {
          bytes.push(src.charCodeAt(p++) & 0xff);
        }
      }
      if (p >= src.length) throw makeError(src, start, "unclosed string literal");
      p++;
      bytes.push(0);
      tokens.push({ kind: "TK_STR", text: src.slice(start, p), pos: start, bytes, ty: arrOf(TY_CHAR, bytes.length) });
      continue;
    }
    if (src[p] === "'") {
      const start = p++;
      if (p >= src.length || src[p] === "'") throw makeError(src, start, "empty or unclosed char literal");
      let val = 0;
      if (src[p] === "\\") {
        p++;
        const esc = { a: 7, b: 8, t: 9, n: 10, v: 11, f: 12, r: 13, "0": 0, "\\": 92, "'": 39 };
        val = esc[src[p]] !== undefined ? esc[src[p]] : src.charCodeAt(p);
        p++;
      } else {
        val = src.charCodeAt(p++);
      }
      if (src[p] !== "'") throw makeError(src, p, "unclosed char literal");
      p++;
      tokens.push({ kind: "TK_NUM", text: src.slice(start, p), pos: start, val });
      continue;
    }
    if (/[0-9]/.test(src[p])) {
      const m = /^[0-9]+/.exec(src.slice(p));
      const nextPos = p + m[0].length;
      if (nextPos < src.length && /[a-zA-Z_]/.test(src[nextPos])) {
        throw makeError(src, nextPos, "invalid suffix on integer constant");
      }
      tokens.push({ kind: "TK_NUM", text: m[0], pos: p, val: Number(m[0]) });
      p = nextPos;
      continue;
    }
    if (/[a-zA-Z_]/.test(src[p])) {
      const m = /^[a-zA-Z_][a-zA-Z0-9_]*/.exec(src.slice(p));
      const kind = KEYWORDS.has(m[0]) ? "TK_RESERVED" : "TK_IDENT";
      tokens.push({ kind, text: m[0], pos: p });
      p += m[0].length;
      continue;
    }
    const op2 = OPS2.find((op) => src.startsWith(op, p));
    if (op2) {
      tokens.push({ kind: "TK_RESERVED", text: op2, pos: p });
      p += 2;
      continue;
    }
    if (PUNCT1.has(src[p])) {
      tokens.push({ kind: "TK_RESERVED", text: src[p], pos: p });
      p++;
      continue;
    }
    throw makeError(src, p, `invalid token '${src[p]}'`);
  }

  tokens.push({ kind: "TK_EOF", text: "", pos: p });
  return tokens;
}

export function compileC(src, target = "linux") {
  const tokens = tokenize(src);
  let idx = 0;
  let depth = 0;
  let labelId = 0;
  let strId = 0;
  let nodeCount = 0;

  const globals = [];
  const functions = [];
  const fnMap = new Map();
  let scope = { vars: new Map(), tags: new Map(), parent: null };
  let locals = [];
  let brkLabel = null;
  let contLabel = null;
  let curSwitch = null;

  const cur = () => tokens[idx];
  const peek = (n = 1) => tokens[idx + n] || tokens[tokens.length - 1];
  const eq = (t, s) => t && t.text === s;
  const consume = (s) => (eq(cur(), s) ? (idx++, true) : false);
  const skip = (s) => {
    if (!eq(cur(), s)) throw makeError(src, cur().pos, `expected '${s}'`);
    return tokens[idx++];
  };
  const newLabel = (p) => `.L.${p}.${labelId++}`;

  const enterScope = () => { scope = { vars: new Map(), tags: new Map(), parent: scope }; };
  const leaveScope = () => { scope = scope.parent; };
  const findVarScope = (name) => {
    for (let s = scope; s; s = s.parent) {
      if (s.vars.has(name)) return s.vars.get(name);
    }
    return null;
  };
  const findTag = (name) => {
    for (let s = scope; s; s = s.parent) {
      if (s.tags.has(name)) return s.tags.get(name);
    }
    return null;
  };
  const isTypename = (t) =>
    ["int", "char", "void", "struct", "union", "enum", "typedef"].includes(t.text) ||
    (t.kind === "TK_IDENT" && findVarScope(t.text)?.typedefTy);

  function mkNode(kind, props = {}) {
    nodeCount++;
    return { kind, tok: cur(), ...props };
  }

  function newBinary(kind, lhs, rhs, tok) {
    if (lhs.kind === "ND_NUM" && rhs.kind === "ND_NUM") {
      const a = lhs.val;
      const b = rhs.val;
      if (kind === "ND_ADD") return mkNode("ND_NUM", { val: a + b, tok });
      if (kind === "ND_SUB") return mkNode("ND_NUM", { val: a - b, tok });
      if (kind === "ND_MUL") return mkNode("ND_NUM", { val: a * b, tok });
      if (kind === "ND_DIV" && b !== 0) return mkNode("ND_NUM", { val: Math.trunc(a / b), tok });
      if (kind === "ND_EQ") return mkNode("ND_NUM", { val: a === b ? 1 : 0, tok });
      if (kind === "ND_NE") return mkNode("ND_NUM", { val: a !== b ? 1 : 0, tok });
      if (kind === "ND_LT") return mkNode("ND_NUM", { val: a < b ? 1 : 0, tok });
      if (kind === "ND_LE") return mkNode("ND_NUM", { val: a <= b ? 1 : 0, tok });
    }
    return mkNode(kind, { lhs, rhs, tok });
  }

  function addType(node) {
    if (!node || node.ty) return;
    addType(node.lhs);
    addType(node.rhs);
    addType(node.cond);
    addType(node.then);
    addType(node.els);
    addType(node.init);
    addType(node.inc);
    if (node.body) node.body.forEach(addType);
    if (node.args) node.args.forEach(addType);

    switch (node.kind) {
      case "ND_ADD":
      case "ND_SUB":
      case "ND_MUL":
      case "ND_DIV":
      case "ND_NEG":
        node.ty = node.lhs.ty.kind === "TY_CHAR" ? TY_INT : node.lhs.ty;
        return;
      case "ND_ASSIGN":
        if (node.lhs.ty.kind === "TY_ARRAY") throw makeError(src, node.tok.pos, "not an lvalue");
        node.ty = node.lhs.ty;
        return;
      case "ND_EQ": case "ND_NE": case "ND_LT": case "ND_LE":
      case "ND_NOT": case "ND_LOGAND": case "ND_LOGOR": case "ND_NUM":
        node.ty = TY_INT;
        return;
      case "ND_FUNCALL":
        node.ty = node.funcTy ? node.funcTy.returnTy : TY_INT;
        return;
      case "ND_COND":
        node.ty = node.then.ty.kind === "TY_ARRAY" ? ptrTo(node.then.ty.base) : node.then.ty;
        return;
      case "ND_COMMA":
        node.ty = node.rhs.ty;
        return;
      case "ND_VAR":
        node.ty = node.var.ty;
        return;
      case "ND_ADDR":
        node.ty = ptrTo(node.lhs.ty);
        return;
      case "ND_DEREF":
        if (!node.lhs.ty.base) throw makeError(src, node.tok.pos, "invalid pointer dereference");
        node.ty = node.lhs.ty.base;
        return;
      case "ND_MEMBER":
        node.ty = node.member.ty;
        return;
    }
  }

  function newAdd(lhs, rhs, tok) {
    addType(lhs);
    addType(rhs);
    if (isIntTy(lhs.ty) && isIntTy(rhs.ty)) return newBinary("ND_ADD", lhs, rhs, tok);
    if (lhs.ty.base && rhs.ty.base) throw makeError(src, tok.pos, "invalid operands");
    if (!lhs.ty.base && rhs.ty.base) [lhs, rhs] = [rhs, lhs];
    rhs = newBinary("ND_MUL", rhs, mkNode("ND_NUM", { val: lhs.ty.base.size, tok }), tok);
    const node = newBinary("ND_ADD", lhs, rhs, tok);
    node.ty = lhs.ty.kind === "TY_ARRAY" ? ptrTo(lhs.ty.base) : lhs.ty;
    return node;
  }

  function newSub(lhs, rhs, tok) {
    addType(lhs);
    addType(rhs);
    if (isIntTy(lhs.ty) && isIntTy(rhs.ty)) return newBinary("ND_SUB", lhs, rhs, tok);
    if (lhs.ty.base && isIntTy(rhs.ty)) {
      rhs = newBinary("ND_MUL", rhs, mkNode("ND_NUM", { val: lhs.ty.base.size, tok }), tok);
      const node = newBinary("ND_SUB", lhs, rhs, tok);
      node.ty = lhs.ty.kind === "TY_ARRAY" ? ptrTo(lhs.ty.base) : lhs.ty;
      return node;
    }
    if (lhs.ty.base && rhs.ty.base) {
      const node = newBinary("ND_SUB", lhs, rhs, tok);
      node.ty = TY_INT;
      return newBinary("ND_DIV", node, mkNode("ND_NUM", { val: lhs.ty.base.size, tok }), tok);
    }
    throw makeError(src, tok.pos, "invalid operands");
  }

  function newLvar(nameTok, ty, anon = false) {
    if (!anon && scope.vars.has(nameTok.text)) {
      throw makeError(src, nameTok.pos, "redeclaration of variable");
    }
    const v = { name: anon ? null : nameTok.text, ty, isLocal: true, offset: 0 };
    locals.push(v);
    if (!anon) scope.vars.set(v.name, { var: v });
    return v;
  }

  function constExpr() {
    const n = conditional();
    if (n.kind !== "ND_NUM") throw makeError(src, n.tok.pos, "expected constant integer expression");
    return n.val;
  }

  function parseStructUnion(kind) {
    let tag = null;
    if (cur().kind === "TK_IDENT") tag = tokens[idx++];
    if (tag && !eq(cur(), "{")) {
      let ty = findTag(tag.text);
      if (!ty) {
        ty = { kind, size: -1, align: 1, members: [] };
        scope.tags.set(tag.text, ty);
      } else if (ty.kind !== kind) {
        throw makeError(src, tag.pos, "tag kind mismatch");
      }
      return ty;
    }
    skip("{");
    let ty = tag ? scope.tags.get(tag.text) : null;
    if (ty && ty.size >= 0) throw makeError(src, tag.pos, "redefinition of struct/union");
    if (!ty) {
      ty = { kind, size: -1, align: 1, members: [] };
      if (tag) scope.tags.set(tag.text, ty);
    }
    const members = [];
    while (!consume("}")) {
      if (cur().kind === "TK_EOF") throw makeError(src, cur().pos, "unexpected EOF in struct");
      const base = declspec();
      let first = true;
      while (!consume(";")) {
        if (!first) skip(",");
        first = false;
        const { ty: mty, nameTok } = declarator(base, false);
        if (members.some((m) => m.name === nameTok.text)) throw makeError(src, nameTok.pos, "duplicate member");
        members.push({ name: nameTok.text, ty: mty, offset: 0 });
      }
    }
    ty.members = members;
    let maxAlign = 1;
    if (kind === "TY_STRUCT") {
      let off = 0;
      for (const m of members) {
        off = alignTo(off, m.ty.align || 1);
        m.offset = off;
        off += m.ty.size;
        if ((m.ty.align || 1) > maxAlign) maxAlign = m.ty.align || 1;
      }
      ty.align = maxAlign;
      ty.size = alignTo(off, maxAlign);
    } else {
      let maxSz = 0;
      for (const m of members) {
        m.offset = 0;
        if ((m.ty.align || 1) > maxAlign) maxAlign = m.ty.align || 1;
        if (m.ty.size > maxSz) maxSz = m.ty.size;
      }
      ty.align = maxAlign;
      ty.size = alignTo(maxSz, maxAlign);
    }
    return ty;
  }

  function parseEnum() {
    let tag = null;
    if (cur().kind === "TK_IDENT") tag = tokens[idx++];
    if (tag && !eq(cur(), "{")) return TY_INT;
    skip("{");
    if (tag) scope.tags.set(tag.text, TY_INT);
    let val = 0;
    let first = true;
    while (!consume("}")) {
      if (!first) {
        skip(",");
        if (consume("}")) break;
      }
      first = false;
      const name = tokens[idx++];
      if (name.kind !== "TK_IDENT") throw makeError(src, name.pos, "expected enumerator");
      if (consume("=")) val = constExpr();
      if (scope.vars.has(name.text)) throw makeError(src, name.pos, "redeclaration of enumerator");
      scope.vars.set(name.text, { enumVal: val++ });
    }
    return TY_INT;
  }

  function declspec(outTypedef = null) {
    if (outTypedef) outTypedef.val = false;
    if (consume("typedef")) {
      if (!outTypedef) throw makeError(src, cur().pos, "typedef not allowed here");
      outTypedef.val = true;
    }
    if (consume("void")) return TY_VOID;
    if (consume("char")) return TY_CHAR;
    if (consume("int")) return TY_INT;
    if (consume("struct")) return parseStructUnion("TY_STRUCT");
    if (consume("union")) return parseStructUnion("TY_UNION");
    if (consume("enum")) return parseEnum();
    const td = cur().kind === "TK_IDENT" ? findVarScope(cur().text)?.typedefTy : null;
    if (td) { idx++; return td; }
    throw makeError(src, cur().pos, "expected type name");
  }

  function funcParams(retTy) {
    if (eq(cur(), "void") && eq(peek(), ")")) {
      idx += 2;
      return funcTy(retTy, []);
    }
    const params = [];
    while (!consume(")")) {
      if (params.length > 0) skip(",");
      if (params.length >= 6) throw makeError(src, cur().pos, "max 6 parameters");
      const base = declspec();
      const { ty: pty0, nameTok } = declarator(base, true);
      const pty = pty0.kind === "TY_ARRAY" ? ptrTo(pty0.base) : pty0;
      params.push({ ty: pty, nameTok });
    }
    return funcTy(retTy, params);
  }

  function typeSuffix(ty) {
    if (consume("(")) return funcParams(ty);
    if (consume("[")) {
      const szTok = cur();
      const sz = constExpr();
      if (sz <= 0) throw makeError(src, szTok.pos, "array size must be positive");
      skip("]");
      return arrOf(typeSuffix(ty), sz);
    }
    return ty;
  }

  function declarator(ty, allowAbstract) {
    while (consume("*")) ty = ptrTo(ty);
    if (cur().kind === "TK_IDENT") {
      const nameTok = tokens[idx++];
      return { ty: typeSuffix(ty), nameTok };
    }
    if (allowAbstract) return { ty: typeSuffix(ty), nameTok: null };
    throw makeError(src, cur().pos, "expected identifier");
  }

  function parseTypedef(base) {
    let first = true;
    while (!consume(";")) {
      if (!first) skip(",");
      first = false;
      const { ty, nameTok } = declarator(base, false);
      scope.vars.set(nameTok.text, { typedefTy: ty });
    }
  }

  function declaration(base) {
    const start = cur();
    const body = [];
    let first = true;
    while (!consume(";")) {
      if (!first) skip(",");
      first = false;
      const { ty, nameTok } = declarator(base, false);
      if (ty.kind === "TY_FUNC") {
        fnMap.set(nameTok.text, ty);
        continue;
      }
      if (ty.size < 0) throw makeError(src, nameTok.pos, "incomplete type");
      const v = newLvar(nameTok, ty);
      if (!consume("=")) continue;
      const lhs = mkNode("ND_VAR", { var: v, tok: nameTok });
      const rhs = assign();
      body.push(mkNode("ND_EXPR_STMT", { lhs: mkNode("ND_ASSIGN", { lhs, rhs, tok: nameTok }), tok: nameTok }));
    }
    return mkNode("ND_BLOCK", { body, tok: start });
  }

  function compoundStmt() {
    const start = cur();
    const body = [];
    enterScope();
    while (!consume("}")) {
      if (cur().kind === "TK_EOF") throw makeError(src, cur().pos, "unexpected EOF before '}'");
      let node;
      if (isTypename(cur())) {
        const td = { val: false };
        const base = declspec(td);
        if (td.val) { parseTypedef(base); continue; }
        if (consume(";")) continue;
        node = declaration(base);
      } else {
        node = stmt();
      }
      addType(node);
      body.push(node);
    }
    leaveScope();
    return mkNode("ND_BLOCK", { body, tok: start });
  }

  function stmt() {
    if (++depth > 256) throw makeError(src, cur().pos, "nesting limit exceeded");
    try {
      const tok = cur();
      if (consume("return")) {
        if (consume(";")) return mkNode("ND_RETURN", { lhs: null, tok });
        const lhs = expr();
        skip(";");
        return mkNode("ND_RETURN", { lhs, tok });
      }
      if (consume("if")) {
        skip("(");
        const cond = expr();
        skip(")");
        const then = stmt();
        const els = consume("else") ? stmt() : null;
        return mkNode("ND_IF", { cond, then, els, tok });
      }
      if (consume("while")) {
        skip("(");
        const cond = expr();
        skip(")");
        const sb = brkLabel, sc = contLabel;
        const bl = newLabel("brk"), cl = newLabel("cont");
        brkLabel = bl; contLabel = cl;
        const then = stmt();
        brkLabel = sb; contLabel = sc;
        return mkNode("ND_WHILE", { cond, then, brkLabel: bl, contLabel: cl, tok });
      }
      if (consume("for")) {
        skip("(");
        enterScope();
        let init = null;
        if (isTypename(cur())) init = declaration(declspec());
        else if (!consume(";")) { init = expr(); skip(";"); }
        let cond = null;
        if (!consume(";")) { cond = expr(); skip(";"); }
        let inc = null;
        if (!consume(")")) { inc = expr(); skip(")"); }
        const sb = brkLabel, sc = contLabel;
        const bl = newLabel("brk"), cl = newLabel("cont");
        brkLabel = bl; contLabel = cl;
        const then = stmt();
        brkLabel = sb; contLabel = sc;
        leaveScope();
        return mkNode("ND_FOR", { init, cond, inc, then, brkLabel: bl, contLabel: cl, tok });
      }
      if (consume("switch")) {
        skip("(");
        const cond = expr();
        skip(")");
        const sw = mkNode("ND_SWITCH", { cond, cases: [], defaultCase: null, brkLabel: newLabel("brk"), tok });
        const sSw = curSwitch, sBrk = brkLabel;
        curSwitch = sw; brkLabel = sw.brkLabel;
        sw.then = stmt();
        curSwitch = sSw; brkLabel = sBrk;
        return sw;
      }
      if (consume("case")) {
        if (!curSwitch) throw makeError(src, tok.pos, "stray case");
        const val = constExpr();
        if (curSwitch.cases.some((c) => c.val === val)) throw makeError(src, tok.pos, "duplicate case");
        skip(":");
        const cNode = mkNode("ND_CASE", { val, label: newLabel("case"), tok });
        curSwitch.cases.push(cNode);
        cNode.lhs = stmt();
        return cNode;
      }
      if (consume("default")) {
        if (!curSwitch) throw makeError(src, tok.pos, "stray default");
        skip(":");
        const dNode = mkNode("ND_CASE", { label: newLabel("default"), tok });
        curSwitch.defaultCase = dNode;
        dNode.lhs = stmt();
        return dNode;
      }
      if (consume("break")) {
        if (!brkLabel) throw makeError(src, tok.pos, "stray break");
        skip(";");
        return mkNode("ND_GOTO", { label: brkLabel, tok });
      }
      if (consume("continue")) {
        if (!contLabel) throw makeError(src, tok.pos, "stray continue");
        skip(";");
        return mkNode("ND_GOTO", { label: contLabel, tok });
      }
      if (consume("{")) return compoundStmt();
      if (consume(";")) return mkNode("ND_BLOCK", { body: [], tok });
      const e = expr();
      skip(";");
      return mkNode("ND_EXPR_STMT", { lhs: e, tok: e.tok });
    } finally {
      depth--;
    }
  }

  function expr() {
    let n = assign();
    while (consume(",")) n = newBinary("ND_COMMA", n, assign(), cur());
    return n;
  }

  function toAssign(lhs, rhs, op, tok) {
    addType(lhs);
    const v = newLvar(tok, ptrTo(lhs.ty), true);
    const addr = mkNode("ND_ASSIGN", { lhs: mkNode("ND_VAR", { var: v, tok }), rhs: mkNode("ND_ADDR", { lhs, tok }), tok });
    const d1 = mkNode("ND_DEREF", { lhs: mkNode("ND_VAR", { var: v, tok }), tok });
    const d2 = mkNode("ND_DEREF", { lhs: mkNode("ND_VAR", { var: v, tok }), tok });
    const val = op === "ND_ADD" ? newAdd(d2, rhs, tok) : op === "ND_SUB" ? newSub(d2, rhs, tok) : newBinary(op, d2, rhs, tok);
    return newBinary("ND_COMMA", addr, mkNode("ND_ASSIGN", { lhs: d1, rhs: val, tok }), tok);
  }

  function assign() {
    const n = conditional();
    const t = cur();
    if (consume("=")) return mkNode("ND_ASSIGN", { lhs: n, rhs: assign(), tok: t });
    if (consume("+=")) return toAssign(n, assign(), "ND_ADD", t);
    if (consume("-=")) return toAssign(n, assign(), "ND_SUB", t);
    if (consume("*=")) return toAssign(n, assign(), "ND_MUL", t);
    if (consume("/=")) return toAssign(n, assign(), "ND_DIV", t);
    return n;
  }

  function conditional() {
    const cond = logor();
    if (!consume("?")) return cond;
    const then = expr();
    skip(":");
    return mkNode("ND_COND", { cond, then, els: conditional(), tok: cond.tok });
  }

  function logor() {
    let n = logand();
    while (consume("||")) n = newBinary("ND_LOGOR", n, logand(), n.tok);
    return n;
  }

  function logand() {
    let n = equality();
    while (consume("&&")) n = newBinary("ND_LOGAND", n, equality(), n.tok);
    return n;
  }

  function equality() {
    let n = relational();
    for (;;) {
      const t = cur();
      if (consume("==")) n = newBinary("ND_EQ", n, relational(), t);
      else if (consume("!=")) n = newBinary("ND_NE", n, relational(), t);
      else return n;
    }
  }

  function relational() {
    let n = add();
    for (;;) {
      const t = cur();
      if (consume("<=")) n = newBinary("ND_LE", n, add(), t);
      else if (consume("<")) n = newBinary("ND_LT", n, add(), t);
      else if (consume(">=")) n = newBinary("ND_LE", add(), n, t);
      else if (consume(">")) n = newBinary("ND_LT", add(), n, t);
      else return n;
    }
  }

  function add() {
    let n = mul();
    for (;;) {
      const t = cur();
      if (consume("+")) n = newAdd(n, mul(), t);
      else if (consume("-")) n = newSub(n, mul(), t);
      else return n;
    }
  }

  function mul() {
    let n = unary();
    for (;;) {
      const t = cur();
      if (consume("*")) n = newBinary("ND_MUL", n, unary(), t);
      else if (consume("/")) n = newBinary("ND_DIV", n, unary(), t);
      else return n;
    }
  }

  function unary() {
    const t = cur();
    if (consume("+")) return unary();
    if (consume("-")) {
      const e = unary();
      return e.kind === "ND_NUM" ? mkNode("ND_NUM", { val: -e.val, tok: t }) : mkNode("ND_NEG", { lhs: e, tok: t });
    }
    if (consume("!")) {
      const e = unary();
      return e.kind === "ND_NUM" ? mkNode("ND_NUM", { val: e.val ? 0 : 1, tok: t }) : mkNode("ND_NOT", { lhs: e, tok: t });
    }
    if (consume("&")) return mkNode("ND_ADDR", { lhs: unary(), tok: t });
    if (consume("*")) return mkNode("ND_DEREF", { lhs: unary(), tok: t });
    if (consume("++")) return toAssign(unary(), mkNode("ND_NUM", { val: 1, tok: t }), "ND_ADD", t);
    if (consume("--")) return toAssign(unary(), mkNode("ND_NUM", { val: 1, tok: t }), "ND_SUB", t);
    if (eq(cur(), "sizeof") && eq(peek(), "(") && isTypename(peek(2))) {
      idx += 2;
      const ty = declarator(declspec(), true).ty;
      skip(")");
      return mkNode("ND_NUM", { val: ty.size, tok: t });
    }
    if (consume("sizeof")) {
      const e = unary();
      addType(e);
      return mkNode("ND_NUM", { val: e.ty.size, tok: t });
    }
    return postfix();
  }

  function postfix() {
    let n = primary();
    for (;;) {
      const t = cur();
      if (consume("[")) {
        const i = expr();
        skip("]");
        n = mkNode("ND_DEREF", { lhs: newAdd(n, i, t), tok: t });
      } else if (consume(".")) {
        addType(n);
        const mTok = tokens[idx++];
        const mem = n.ty?.members?.find((m) => m.name === mTok.text);
        if (!mem) throw makeError(src, mTok.pos, "no such member");
        n = mkNode("ND_MEMBER", { lhs: n, member: mem, tok: mTok });
      } else if (consume("->")) {
        const deref = mkNode("ND_DEREF", { lhs: n, tok: t });
        addType(deref);
        const mTok = tokens[idx++];
        const mem = deref.ty?.members?.find((m) => m.name === mTok.text);
        if (!mem) throw makeError(src, mTok.pos, "no such member");
        n = mkNode("ND_MEMBER", { lhs: deref, member: mem, tok: mTok });
      } else if (consume("++")) {
        n = newSub(toAssign(n, mkNode("ND_NUM", { val: 1, tok: t }), "ND_ADD", t), mkNode("ND_NUM", { val: 1, tok: t }), t);
      } else if (consume("--")) {
        n = newSub(toAssign(n, mkNode("ND_NUM", { val: -1, tok: t }), "ND_ADD", t), mkNode("ND_NUM", { val: -1, tok: t }), t);
      } else {
        return n;
      }
    }
  }

  function primary() {
    if (consume("(")) {
      const n = expr();
      skip(")");
      return n;
    }
    if (cur().kind === "TK_IDENT") {
      const nameTok = tokens[idx++];
      if (consume("(")) {
        const args = [];
        while (!consume(")")) {
          if (args.length > 0) skip(",");
          if (args.length >= 6) throw makeError(src, cur().pos, "max 6 args");
          args.push(assign());
        }
        return mkNode("ND_FUNCALL", { funcname: nameTok.text, funcTy: fnMap.get(nameTok.text) || null, args, tok: nameTok });
      }
      const vs = findVarScope(nameTok.text);
      if (vs?.enumVal !== undefined) return mkNode("ND_NUM", { val: vs.enumVal, tok: nameTok });
      if (!vs?.var) throw makeError(src, nameTok.pos, "undefined variable");
      return mkNode("ND_VAR", { var: vs.var, tok: nameTok });
    }
    if (cur().kind === "TK_STR") {
      const t = tokens[idx++];
      const gv = { name: `.L..${strId++}`, ty: t.ty, isLocal: false, isStaticLabel: true, initData: t.bytes };
      globals.push(gv);
      return mkNode("ND_VAR", { var: gv, tok: t });
    }
    if (cur().kind === "TK_NUM") {
      const t = tokens[idx++];
      return mkNode("ND_NUM", { val: t.val, tok: t });
    }
    throw makeError(src, cur().pos, "expected expression");
  }

  while (cur().kind !== "TK_EOF") {
    const td = { val: false };
    const base = declspec(td);
    if (td.val) { parseTypedef(base); continue; }
    if (consume(";")) continue;
    const { ty, nameTok } = declarator(base, false);
    if (ty.kind === "TY_FUNC") {
      fnMap.set(nameTok.text, ty);
      if (consume(";")) continue;
      locals = [];
      enterScope();
      const params = ty.params.map((p) => newLvar(p.nameTok, p.ty));
      skip("{");
      const body = compoundStmt();
      leaveScope();
      let off = 0;
      for (const v of locals) {
        off = alignTo(off, v.ty.align || 1) + v.ty.size;
        v.offset = -off;
      }
      functions.push({
        name: nameTok.text,
        ty,
        params,
        locals: [...locals],
        stackSize: alignTo(off, 16),
        body,
      });
    } else {
      let curTok = nameTok;
      let curTy = ty;
      for (let i = 0; ; i++) {
        if (i > 0) { skip(","); ({ ty: curTy, nameTok: curTok } = declarator(base, false)); }
        const gv = { name: curTok.text, ty: curTy, isLocal: false, isStaticLabel: false, initVal: 0 };
        if (consume("=")) {
          const init = assign();
          addType(init);
          if (init.kind === "ND_NUM") { gv.hasInitVal = true; gv.initVal = init.val; }
          else if (init.kind === "ND_VAR" && !init.var.isLocal) { gv.hasInitVal = true; gv.initLabel = init.var.name; }
          else if (init.kind === "ND_ADDR" && init.lhs.kind === "ND_VAR" && !init.lhs.var.isLocal) { gv.hasInitVal = true; gv.initLabel = init.lhs.var.name; }
        }
        globals.push(gv);
        scope.vars.set(gv.name, { var: gv });
        if (consume(";")) break;
      }
    }
  }

  // Code generation
  const asm = [];
  const emit = (s) => asm.push(s);
  const reg8Lin = ["%dil", "%sil", "%dl", "%cl", "%r8b", "%r9b"];
  const reg64Lin = ["%rdi", "%rsi", "%rdx", "%rcx", "%r8", "%r9"];
  const reg8Win = ["%cl", "%dl", "%r8b", "%r9b"];
  const reg64Win = ["%rcx", "%rdx", "%r8", "%r9"];

  for (const g of globals) {
    emit("  .data");
    if (!g.isStaticLabel) emit(`  .globl ${g.name}`);
    emit(`${g.name}:`);
    if (g.initData) emit(`  .byte ${g.initData.join(", ")}`);
    else if (g.initLabel) emit(`  .quad ${g.initLabel}`);
    else if (g.hasInitVal) emit(g.ty.size === 1 ? `  .byte ${g.initVal & 0xff}` : `  .quad ${g.initVal}`);
    else emit(`  .zero ${g.ty.size}`);
  }

  function genAddr(node) {
    if (node.kind === "ND_VAR") {
      emit(node.var.isLocal ? `  lea ${node.var.offset}(%rbp), %rax` : `  lea ${node.var.name}(%rip), %rax`);
      emit("  push %rax");
    } else if (node.kind === "ND_DEREF") {
      genExpr(node.lhs);
    } else if (node.kind === "ND_MEMBER") {
      genAddr(node.lhs);
      emit("  pop %rax");
      emit(`  add $${node.member.offset}, %rax`);
      emit("  push %rax");
    }
  }

  function load(ty) {
    if (["TY_ARRAY", "TY_STRUCT", "TY_UNION"].includes(ty.kind)) return;
    emit("  pop %rax");
    emit(ty.size === 1 ? "  movsbq (%rax), %rax" : "  mov (%rax), %rax");
    emit("  push %rax");
  }

  function store(ty) {
    if (ty.kind === "TY_STRUCT" || ty.kind === "TY_UNION") {
      emit("  pop %rsi");
      emit("  pop %rdi");
      emit("  push %rdi");
      emit(`  mov $${ty.size}, %rcx`);
      emit("  rep movsb");
      return;
    }
    emit("  pop %rdi");
    emit("  pop %rax");
    if (ty.size === 1) {
      emit("  mov %dil, (%rax)");
      emit("  movsbq %dil, %rdi");
    } else {
      emit("  mov %rdi, (%rax)");
    }
    emit("  push %rdi");
  }

  function genExpr(node) {
    switch (node.kind) {
      case "ND_NUM": emit(`  push $${node.val}`); return;
      case "ND_VAR":
      case "ND_MEMBER": genAddr(node); load(node.ty); return;
      case "ND_ASSIGN": genAddr(node.lhs); genExpr(node.rhs); store(node.ty); return;
      case "ND_NEG": genExpr(node.lhs); emit("  pop %rax\n  neg %rax\n  push %rax"); return;
      case "ND_NOT": genExpr(node.lhs); emit("  pop %rax\n  cmp $0, %rax\n  sete %al\n  movzb %al, %rax\n  push %rax"); return;
      case "ND_ADDR": genAddr(node.lhs); return;
      case "ND_DEREF": genExpr(node.lhs); load(node.ty); return;
      case "ND_COMMA": genExpr(node.lhs); emit("  pop %rax"); genExpr(node.rhs); return;
      case "ND_LOGAND": {
        const s = labelId++;
        genExpr(node.lhs);
        emit(`  pop %rax\n  cmp $0, %rax\n  je .L.false.${s}`);
        genExpr(node.rhs);
        emit(`  pop %rax\n  cmp $0, %rax\n  je .L.false.${s}\n  push $1\n  jmp .L.end.${s}\n.L.false.${s}:\n  push $0\n.L.end.${s}:`);
        return;
      }
      case "ND_LOGOR": {
        const s = labelId++;
        genExpr(node.lhs);
        emit(`  pop %rax\n  cmp $0, %rax\n  jne .L.true.${s}`);
        genExpr(node.rhs);
        emit(`  pop %rax\n  cmp $0, %rax\n  jne .L.true.${s}\n  push $0\n  jmp .L.end.${s}\n.L.true.${s}:\n  push $1\n.L.end.${s}:`);
        return;
      }
      case "ND_COND": {
        const s = labelId++;
        genExpr(node.cond);
        emit(`  pop %rax\n  cmp $0, %rax\n  je .L.else.${s}`);
        genExpr(node.then);
        emit(`  jmp .L.end.${s}\n.L.else.${s}:`);
        genExpr(node.els);
        emit(`.L.end.${s}:`);
        return;
      }
      case "ND_FUNCALL": {
        node.args.forEach(genExpr);
        const s = labelId++;
        if (target === "linux") {
          for (let i = node.args.length - 1; i >= 0; i--) emit(`  pop ${reg64Lin[i]}`);
          emit(`  test $15, %rsp\n  jnz .L.call.align.${s}\n  mov $0, %al\n  call ${node.funcname}\n  jmp .L.call.end.${s}`);
          emit(`.L.call.align.${s}:\n  sub $8, %rsp\n  mov $0, %al\n  call ${node.funcname}\n  add $8, %rsp\n.L.call.end.${s}:\n  push %rax`);
        } else {
          if (node.args.length === 6) emit("  pop %r11\n  pop %r10");
          else if (node.args.length === 5) emit("  pop %r10");
          const regs = Math.min(node.args.length, 4);
          for (let i = regs - 1; i >= 0; i--) emit(`  pop ${reg64Win[i]}`);
          const sh = node.args.length <= 4 ? 32 : 48;
          const emitW = (b) => {
            emit(`  sub $${b}, %rsp`);
            if (node.args.length >= 5) emit("  mov %r10, 32(%rsp)");
            if (node.args.length === 6) emit("  mov %r11, 40(%rsp)");
            emit(`  call ${node.funcname}\n  add $${b}, %rsp`);
          };
          emit(`  test $15, %rsp\n  jnz .L.call.win.align.${s}`);
          emitW(sh);
          emit(`  jmp .L.call.win.end.${s}\n.L.call.win.align.${s}:`);
          emitW(sh + 8);
          emit(`.L.call.win.end.${s}:\n  push %rax`);
        }
        return;
      }
    }
    genExpr(node.lhs);
    genExpr(node.rhs);
    emit("  pop %rdi\n  pop %rax");
    const ops = {
      ND_ADD: "  add %rdi, %rax",
      ND_SUB: "  sub %rdi, %rax",
      ND_MUL: "  imul %rdi, %rax",
      ND_DIV: "  cqo\n  idiv %rdi",
      ND_EQ: "  cmp %rdi, %rax\n  sete %al\n  movzb %al, %rax",
      ND_NE: "  cmp %rdi, %rax\n  setne %al\n  movzb %al, %rax",
      ND_LT: "  cmp %rdi, %rax\n  setl %al\n  movzb %al, %rax",
      ND_LE: "  cmp %rdi, %rax\n  setle %al\n  movzb %al, %rax",
    };
    emit(ops[node.kind]);
    emit("  push %rax");
  }

  let curFnName = "";
  function genStmt(node) {
    switch (node.kind) {
      case "ND_EXPR_STMT": genExpr(node.lhs); emit("  pop %rax"); return;
      case "ND_RETURN": if (node.lhs) { genExpr(node.lhs); emit("  pop %rax"); } emit(`  jmp .L.return.${curFnName}`); return;
      case "ND_BLOCK": node.body.forEach(genStmt); return;
      case "ND_GOTO": emit(`  jmp ${node.label}`); return;
      case "ND_CASE": emit(`${node.label}:`); genStmt(node.lhs); return;
      case "ND_IF": {
        const s = labelId++;
        genExpr(node.cond);
        if (node.els) {
          emit(`  pop %rax\n  cmp $0, %rax\n  je .L.else.${s}`);
          genStmt(node.then);
          emit(`  jmp .L.end.${s}\n.L.else.${s}:`);
          genStmt(node.els);
        } else {
          emit(`  pop %rax\n  cmp $0, %rax\n  je .L.end.${s}`);
          genStmt(node.then);
        }
        emit(`.L.end.${s}:`);
        return;
      }
      case "ND_WHILE":
        emit(`${node.contLabel}:`);
        genExpr(node.cond);
        emit(`  pop %rax\n  cmp $0, %rax\n  je ${node.brkLabel}`);
        genStmt(node.then);
        emit(`  jmp ${node.contLabel}\n${node.brkLabel}:`);
        return;
      case "ND_FOR": {
        const s = labelId++;
        if (node.init) {
          if (node.init.kind === "ND_BLOCK") genStmt(node.init);
          else { genExpr(node.init); emit("  pop %rax"); }
        }
        emit(`.L.begin.${s}:`);
        if (node.cond) {
          genExpr(node.cond);
          emit(`  pop %rax\n  cmp $0, %rax\n  je ${node.brkLabel}`);
        }
        genStmt(node.then);
        emit(`${node.contLabel}:`);
        if (node.inc) { genExpr(node.inc); emit("  pop %rax"); }
        emit(`  jmp .L.begin.${s}\n${node.brkLabel}:`);
        return;
      }
      case "ND_SWITCH":
        genExpr(node.cond);
        emit("  pop %rax");
        for (const c of node.cases) emit(`  mov $${c.val}, %rdi\n  cmp %rdi, %rax\n  je ${c.label}`);
        emit(`  jmp ${node.defaultCase ? node.defaultCase.label : node.brkLabel}`);
        genStmt(node.then);
        emit(`${node.brkLabel}:`);
        return;
    }
  }

  for (const fn of functions) {
    curFnName = fn.name;
    emit(`  .globl ${fn.name}`);
    emit("  .text");
    emit(`${fn.name}:`);
    emit("  push %rbp\n  mov %rsp, %rbp");
    if (fn.stackSize > 0) emit(`  sub $${fn.stackSize}, %rsp`);
    fn.params.forEach((p, i) => {
      const b = p.ty.size === 1;
      if (target === "linux") emit(`  mov ${b ? reg8Lin[i] : reg64Lin[i]}, ${p.offset}(%rbp)`);
      else if (i < 4) emit(`  mov ${b ? reg8Win[i] : reg64Win[i]}, ${p.offset}(%rbp)`);
      else emit(`  mov ${i === 4 ? 48 : 56}(%rbp), %rax\n  mov ${b ? "%al" : "%rax"}, ${p.offset}(%rbp)`);
    });
    genStmt(fn.body);
    emit(`  mov $0, %rax\n.L.return.${fn.name}:\n  mov %rbp, %rsp\n  pop %rbp\n  ret\n`);
  }
  if (target === "linux") emit('.section .note.GNU-stack,"",@progbits');

  return { tokens, globals, functions, nodeCount, asm: asm.join("\n"), formatTy };
}
