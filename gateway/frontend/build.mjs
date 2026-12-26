import { build } from "esbuild";
import { copyFile, mkdir, readFile, rm, writeFile } from "node:fs/promises";
import path from "node:path";

await rm("dist", { recursive: true, force: true });
await mkdir("dist/assets", { recursive: true });
await copyFile("public/favicon.svg", "dist/favicon.svg");

const appResult = await build({
  entryPoints: ["src/admin.jsx", "src/kiosk.jsx"],
  outdir: "dist",
  bundle: true,
  minify: true,
  splitting: true,
  format: "esm",
  jsx: "automatic",
  target: "es2020",
  entryNames: "assets/[name]-[hash]",
  chunkNames: "assets/chunk-[hash]",
  metafile: true,
  logLevel: "info",
});

const staticResult = await build({
  entryPoints: [
    "public/theme.js",
    "public/theme.css",
    "public/styles.css",
    "public/kiosk.css",
  ],
  outdir: "dist",
  minify: true,
  target: "es2020",
  entryNames: "assets/[name]-[hash]",
  metafile: true,
  logLevel: "info",
});

const assetMap = {};
for (const result of [appResult, staticResult]) {
  for (const [outFile, info] of Object.entries(result.metafile.outputs)) {
    if (!info.entryPoint) continue;
    const base = path.basename(info.entryPoint).replace(/\.jsx$/, ".js");
    assetMap["/" + base] = "/" + path.relative("dist", outFile).split(path.sep).join("/");
  }
}

for (const page of ["index.html", "kiosk.html"]) {
  let html = await readFile(path.join("public", page), "utf8");
  for (const [orig, hashed] of Object.entries(assetMap)) {
    html = html.replaceAll(`"${orig}"`, `"${hashed}"`);
  }
  await writeFile(path.join("dist", page), html);
}
