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
// The host theme is built independently of the app bundle.
self.onmessage=e=>{
if(e.data?.type!=='blog-shell'||!e.source.url.startsWith(registration.scope))return
const assets=e.data.assets.filter(path=>new URL(path).origin===location.origin)
e.waitUntil(caches.open(version).then(c=>c.addAll(assets)))
}
self.onfetch=e=>{
const url=new URL(e.request.url)
if(url.origin!==location.origin||e.request.method!=='GET')return
if(!url.href.startsWith(registration.scope)){
if(['style','script','image'].includes(e.request.destination))
e.respondWith(fetch(e.request).catch(()=>caches.open(version).then(c=>c.match(e.request))))
return
}
const file=url.pathname.slice(new URL(registration.scope).pathname.length)||'index.html'
if(file==='index.html'){
e.respondWith(caches.open(version).then(async c=>{
try{
const response=await fetch(e.request)
if(response.ok)await c.put(file,response.clone())
return response
}catch{return c.match(file)}
}))
return
}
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
