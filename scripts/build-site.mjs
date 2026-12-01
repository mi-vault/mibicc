import fs from "node:fs";
import path from "node:path";

const root = process.cwd();
const html = fs.readFileSync(path.join(root, "site", "index.html"), "utf8");
const css = fs.readFileSync(path.join(root, "site", "css", "style.css"), "utf8");
const compilerJs = fs.readFileSync(path.join(root, "site", "js", "compiler.js"), "utf8");
const appJs = fs.readFileSync(path.join(root, "site", "js", "app.js"), "utf8");

// Inline CSS and JS into a single standalone HTML file that works straight from file://
const cleanCompiler = compilerJs.replace(/^export\s+/gm, "");
const cleanApp = appJs.replace(/^import\s+\{[^}]+\}\s+from\s+"\.\/compiler\.js";\s*/m, "");

const bundled = html
  .replace('<link rel="stylesheet" href="css/style.css">', `<style>\n${css}\n</style>`)
  .replace('<script type="module" src="js/app.js"></script>', `<script>\n${cleanCompiler}\n${cleanApp}\n</script>`);

fs.mkdirSync(path.join(root, "dist"), { recursive: true });
fs.writeFileSync(path.join(root, "dist", "index.html"), bundled, "utf8");
console.log("Built dist/index.html (" + bundled.length + " bytes)");
