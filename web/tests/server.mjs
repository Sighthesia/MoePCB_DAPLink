import { createServer } from "node:http";
import { readFileSync } from "node:fs";
import { extname } from "node:path";
const types = {
  ".html": "text/html",
  ".js": "text/javascript",
  ".css": "text/css",
  ".wasm": "application/wasm",
  ".webmanifest": "application/manifest+json",
  ".svg": "image/svg+xml",
  ".png": "image/png",
  ".glb": "model/gltf-binary",
  ".webp": "image/webp",
};
createServer((req, res) => {
  const path = new URL(req.url, "http://localhost").pathname;
  if (path.startsWith("/moepcb/"))
    try {
      const f = path.slice(8) || "index.html";
      const data = readFileSync("dist/" + f);
      res.setHeader("Content-Type", types[extname(f)]);
      res.end(data);
      return;
    } catch {}
  res.writeHead(404).end();
}).listen(4177, "127.0.0.1");
