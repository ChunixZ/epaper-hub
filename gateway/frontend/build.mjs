import { build } from "esbuild";
import { cp, rm } from "node:fs/promises";
await rm("dist", { recursive: true, force: true });
await cp("public", "dist", { recursive: true });
await build({
  entryPoints: ["src/admin.jsx", "src/kiosk.jsx"],
  outdir: "dist",
  bundle: true,
  minify: true,
  jsx: "automatic",
  target: "es2020",
  logLevel: "info",
});
