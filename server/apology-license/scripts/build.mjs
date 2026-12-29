import {build} from "esbuild";
import {readFileSync,mkdirSync,writeFileSync} from "node:fs";
mkdirSync("dist",{recursive:true});
const files={"/":["admin/index.html","text/html; charset=utf-8"],"/style.css":["admin/style.css","text/css; charset=utf-8"],"/app.js":["admin/app.js","text/javascript; charset=utf-8"]};
let assets=Object.fromEntries(Object.entries(files).map(([k,[path,type]])=>[k,{body:readFileSync(path,"utf8"),type}]));
writeFileSync("src/assets.generated.ts","export default "+JSON.stringify(assets)+";\n");
await build({entryPoints:["src/public.ts","src/admin.ts","src/admin-local.ts","src/download.ts"],bundle:true,external:["cloudflare:workers"],outdir:"dist",format:"esm",platform:"browser",target:"es2022"});
