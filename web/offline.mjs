import { readdirSync, writeFileSync, readFileSync } from "node:fs";
import { createHash } from "node:crypto";
const paths = readdirSync("dist", { recursive: true, withFileTypes: true })
  .filter((f) => f.isFile())
  .map((f) => f.parentPath + "/" + f.name);
const hash = createHash("sha256");
for (const path of paths.sort()) hash.update(path).update(readFileSync(path));
writeFileSync(
  "dist/sw.js",
  `
const prefix='moepcb:'+registration.scope+':', version=prefix+'${hash.digest("hex")}'
const files=${JSON.stringify(paths.map((p) => p.slice(5)))}
self.oninstall=e=>e.waitUntil(caches.open(version).then(c=>c.addAll(files)))
self.onactivate=e=>e.waitUntil(caches.keys().then(keys=>Promise.all(keys.filter(k=>k.startsWith(prefix)&&k!==version).map(k=>caches.delete(k)))).then(()=>clients.claim()))
self.onfetch=e=>{
const url=new URL(e.request.url)
if(!url.href.startsWith(registration.scope)||e.request.method!=='GET')return
const file=url.pathname.slice(new URL(registration.scope).pathname.length)||'index.html'
if(files.includes(file))e.respondWith(caches.open(version).then(c=>c.match(file)).then(r=>r||fetch(e.request)))
}
`,
);

const notices = [
  "react",
  "react-dom",
  "scheduler",
  "lucide-react",
  "three",
].map(
  (name) =>
    name + "\n" + readFileSync("node_modules/" + name + "/LICENSE", "utf8"),
);
writeFileSync(
  "dist/NOTICE.txt",
  [readFileSync("MoePCB-LICENSE", "utf8"), ...notices].join("\n\n"),
);
