import { compileC } from "./compiler.js";

const PRESETS = {
  fib: {
    label: "Fibonacci",
    code: `int fib(int n) {\n    if (n <= 1)\n        return n;\n    return fib(n - 1) + fib(n - 2);\n}\n\nint main(void) {\n    return fib(10);\n}`,
  },
  list: {
    label: "Linked List Struct",
    code: `typedef struct Node Node;\nstruct Node {\n    int val;\n    Node *next;\n};\n\nint sum_list(Node *n) {\n    int s = 0;\n    while (n) {\n        s += n->val;\n        n = n->next;\n    }\n    return s;\n}\n\nint main(void) {\n    Node a, b, c;\n    a.val = 5; b.val = 10; c.val = 15;\n    a.next = &b; b.next = &c; c.next = 0;\n    return sum_list(&a);\n}`,
  },
  arrays: {
    label: "Arrays & Pointers",
    code: `int sum_arr(int *a, int n) {\n    int total = 0;\n    for (int i = 0; i < n; i++)\n        total += a[i];\n    return total;\n}\n\nint main(void) {\n    int a[4];\n    for (int i = 0; i < 4; i++)\n        a[i] = (i + 1) * 10;\n    return sum_arr(a, 4);\n}`,
  },
  win6: {
    label: "Windows 6-Arg ABI",
    code: `int sum6(int a, int b, int c, int d, int e, int f) {\n    return a + b + c + d + e + f;\n}\n\nint main(void) {\n    return 1 + sum6(1, 2, 3, 4, 5, 6);\n}`,
  },
  sw: {
    label: "Switch & Enum",
    code: `enum Kind { K_ADD = 1, K_SUB = 2 };\n\nint calc(enum Kind k, int a, int b) {\n    switch (k) {\n    case K_ADD: return a + b;\n    case K_SUB: return a - b;\n    default: return 0;\n    }\n}\n\nint main(void) {\n    return calc(K_ADD, 20, 22);\n}`,
  },
  scope39: {
    label: 'Block Scope "39"',
    code: `int main(void) {\n    int x = 3;\n    int y = 0;\n    {\n        int x = 9;\n        y = x;\n    }\n    return 10 * x + y;\n}`,
  },
};

let currentTarget = "linux";
let lastAsm = "";

const esc = (s) =>
  String(s)
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;");

function renderSlots(slots) {
  const el = document.getElementById("readout");
  el.innerHTML = slots
    .map(
      (s) => `
      <div class="slot ${s.cls || ""}">
        <div class="slot-val">${esc(s.val)}<span class="slot-extra">${esc(s.extra || "")}</span></div>
        <div class="slot-axis"><span class="slot-code">${esc(s.code)}</span>${esc(s.label)}</div>
      </div>`
    )
    .join("");
}

function highlightAsm(asm) {
  return asm
    .split("\n")
    .map((line) => {
      const e = esc(line);
      if (/^[a-zA-Z_.][^:]*:$/.test(line.trim())) return `<span class="asm-lbl">${e}</span>`;
      if (/^\s*\.(data|text|globl|byte|quad|zero|section)/.test(line)) return `<span class="asm-dir">${e}</span>`;
      return e.replace(/(%[a-z0-9]+)/g, '<span class="asm-reg">$1</span>');
    })
    .join("\n");
}

function renderTokens(tokens) {
  const mapCls = {
    TK_RESERVED: "tok-RES",
    TK_IDENT: "tok-ID",
    TK_NUM: "tok-NUM",
    TK_STR: "tok-STR",
  };
  return `<div class="tok-grid">${tokens
    .filter((t) => t.kind !== "TK_EOF")
    .map(
      (t) =>
        `<span class="tok ${mapCls[t.kind] || ""}"><span class="tok-txt">${esc(t.text)}</span><span class="tok-kind">${esc(
          t.kind.replace("TK_", "")
        )}</span></span>`
    )
    .join("")}</div>`;
}

function renderAstNode(node, fmt, isRoot = false) {
  if (!node) return "";
  let meta = "";
  if (node.kind === "ND_NUM") meta = ` val=${node.val}`;
  if (node.kind === "ND_VAR") meta = ` ${node.var?.name || "<tmp>"}`;
  if (node.kind === "ND_MEMBER") meta = ` .${node.member?.name}`;
  if (node.kind === "ND_FUNCALL") meta = ` ${node.funcname}()`;
  if (node.kind === "ND_CASE") meta = node.val !== undefined ? ` case ${node.val}` : " default";

  const ty = node.ty ? ` <span class="ast-ty">[${esc(fmt(node.ty))}]</span>` : "";
  const children = [];
  if (node.init) children.push(renderAstNode(node.init, fmt));
  if (node.cond) children.push(renderAstNode(node.cond, fmt));
  if (node.then) children.push(renderAstNode(node.then, fmt));
  if (node.els) children.push(renderAstNode(node.els, fmt));
  if (node.inc) children.push(renderAstNode(node.inc, fmt));
  if (node.lhs) children.push(renderAstNode(node.lhs, fmt));
  if (node.rhs) children.push(renderAstNode(node.rhs, fmt));
  if (node.body) node.body.forEach((b) => children.push(renderAstNode(b, fmt)));
  if (node.args) node.args.forEach((a) => children.push(renderAstNode(a, fmt)));

  return `<div class="ast-node ${isRoot ? "ast-root" : ""}"><span class="ast-k">${esc(
    node.kind
  )}</span><span class="ast-meta">${esc(meta)}</span>${ty}${children.join("")}</div>`;
}

function renderStack(functions, fmt) {
  if (!functions.length) return `<p style="color:var(--dim)">No function definitions compiled.</p>`;
  const abiNote =
    currentTarget === "linux"
      ? "System V AMD64: %rdi, %rsi, %rdx, %rcx, %r8, %r9"
      : "Microsoft x64: %rcx, %rdx, %r8, %r9 + 32B shadow space + 48(%rbp), 56(%rbp)";
  return (
    `<p style="color:var(--teal);font-size:12px;margin-bottom:14px">${esc(abiNote)}</p>` +
    functions
      .map(
        (fn) => `
      <div class="fn-card">
        <div class="fn-title">${esc(fn.name)}() · frame = ${fn.stackSize} bytes (16B aligned)</div>
        ${
          fn.locals.length
            ? fn.locals
                .map(
                  (v) =>
                    `<div class="stack-row"><span>${esc(v.name || "<temp>")}</span><span class="stack-ty">${esc(
                      fmt(v.ty)
                    )} (${v.ty.size}B)</span><span class="stack-off">${v.offset}(%rbp)</span></div>`
                )
                .join("")
            : `<div class="stack-row" style="color:var(--dim)">No local stack slots</div>`
        }
      </div>`
      )
      .join("")
  );
}

function updateCliMirror(src) {
  const flat = src.replace(/\s+/g, " ").trim().slice(0, 72);
  const suffix = src.trim().length > 72 ? "..." : "";
  document.getElementById("cli-cmd").textContent = `./mibicc --target=${currentTarget} -e "${flat}${suffix}" -o out.s`;
}

function runCompile() {
  const src = document.getElementById("code-editor").value;
  updateCliMirror(src);

  try {
    const res = compileC(src, currentTarget);
    lastAsm = res.asm;
    const totalStack = res.functions.reduce((acc, f) => acc + f.stackSize, 0);

    renderSlots([
      { code: "ABI", label: "Target ABI", val: currentTarget === "linux" ? "Linux SysV" : "Windows x64", extra: currentTarget === "linux" ? "6 arg regs" : "4 regs + 32B shadow" },
      { code: "TOK", label: "Tokens", val: String(res.tokens.length - 1), extra: `${res.globals.length} globals/strs` },
      { code: "AST", label: "AST Nodes", val: String(res.nodeCount), extra: "Typed tree" },
      { code: "FNS", label: "Functions", val: String(res.functions.length), extra: res.functions.map((f) => f.name).join(", ") || "none" },
      { code: "STK", label: "Stack Frame", val: `${totalStack} B`, extra: "16-byte aligned" },
      { code: "OUT", label: "Status", val: "OK", extra: `${res.asm.split("\n").length} asm lines` },
    ]);

    document.getElementById("out-asm").innerHTML = `<pre class="asm">${highlightAsm(res.asm)}</pre>`;
    document.getElementById("out-tok").innerHTML = renderTokens(res.tokens);
    document.getElementById("out-ast").innerHTML = res.functions
      .map((f) => `<div style="margin-bottom:14px"><div class="fn-title">${esc(f.name)}()</div>${renderAstNode(f.body, res.formatTy, true)}</div>`)
      .join("");
    document.getElementById("out-stack").innerHTML = renderStack(res.functions, res.formatTy);
  } catch (err) {
    lastAsm = "";
    renderSlots([
      { code: "ABI", label: "Target ABI", val: currentTarget === "linux" ? "Linux SysV" : "Windows x64" },
      { code: "TOK", label: "Tokens", val: "-" },
      { code: "AST", label: "AST Nodes", val: "-" },
      { code: "FNS", label: "Functions", val: "-" },
      { code: "STK", label: "Stack Frame", val: "-" },
      { code: "OUT", label: "Status", val: "ERR", extra: `line ${err.lineNo || 1}`, cls: "err" },
    ]);
    document.getElementById("out-asm").innerHTML = `<div class="asm-err">${esc(err.message)}</div>`;
    document.getElementById("out-tok").innerHTML = `<div class="asm-err">${esc(err.message)}</div>`;
    document.getElementById("out-ast").innerHTML = `<div class="asm-err">${esc(err.message)}</div>`;
    document.getElementById("out-stack").innerHTML = `<div class="asm-err">${esc(err.message)}</div>`;
  }
}

// Wire top nav tabs
document.querySelectorAll(".navlink").forEach((btn) => {
  btn.addEventListener("click", () => {
    document.querySelectorAll(".navlink").forEach((b) => b.classList.remove("on"));
    document.querySelectorAll(".view").forEach((v) => v.classList.remove("on"));
    btn.classList.add("on");
    document.getElementById(`view-${btn.dataset.view}`).classList.add("on");
  });
});

// Wire output pane tabs
document.querySelectorAll(".ptab").forEach((btn) => {
  btn.addEventListener("click", () => {
    document.querySelectorAll(".ptab").forEach((b) => b.classList.remove("on"));
    document.querySelectorAll(".out-panel").forEach((p) => p.classList.remove("on"));
    btn.classList.add("on");
    document.getElementById(`out-${btn.dataset.pane}`).classList.add("on");
  });
});

// Wire presets
const presetsEl = document.getElementById("presets");
Object.entries(PRESETS).forEach(([key, p], idx) => {
  const b = document.createElement("button");
  b.className = `opt-btn ${idx === 0 ? "on" : ""}`;
  b.textContent = p.label;
  b.addEventListener("click", () => {
    presetsEl.querySelectorAll(".opt-btn").forEach((x) => x.classList.remove("on"));
    b.classList.add("on");
    document.getElementById("code-editor").value = p.code;
    runCompile();
  });
  presetsEl.appendChild(b);
});

// Wire target switches
document.querySelectorAll("[data-target]").forEach((btn) => {
  btn.addEventListener("click", () => {
    document.querySelectorAll("[data-target]").forEach((b) => b.classList.remove("on"));
    btn.classList.add("on");
    currentTarget = btn.dataset.target;
    runCompile();
  });
});

// Compile button & Ctrl+Enter
document.getElementById("compile-btn").addEventListener("click", runCompile);
document.getElementById("code-editor").addEventListener("keydown", (e) => {
  if ((e.ctrlKey || e.metaKey) && e.key === "Enter") {
    e.preventDefault();
    runCompile();
  }
});

// Copy buttons
document.getElementById("copy-cli").addEventListener("click", () => {
  navigator.clipboard?.writeText(document.getElementById("cli-cmd").textContent);
});
document.getElementById("copy-asm").addEventListener("click", () => {
  if (lastAsm) navigator.clipboard?.writeText(lastAsm);
});

// File dropzone
const drop = document.getElementById("drop");
const fileInput = document.getElementById("file");
const loadFile = (file) => {
  if (!file) return;
  const reader = new FileReader();
  reader.onload = () => {
    document.getElementById("code-editor").value = String(reader.result || "");
    runCompile();
  };
  reader.readAsText(file);
};
drop.addEventListener("click", () => fileInput.click());
fileInput.addEventListener("change", () => loadFile(fileInput.files[0]));
drop.addEventListener("dragover", (e) => { e.preventDefault(); drop.classList.add("over"); });
drop.addEventListener("dragleave", () => drop.classList.remove("over"));
drop.addEventListener("drop", (e) => {
  e.preventDefault();
  drop.classList.remove("over");
  loadFile(e.dataTransfer.files[0]);
});

// Initial load
document.getElementById("code-editor").value = PRESETS.fib.code;
runCompile();
