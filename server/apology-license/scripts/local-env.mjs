import {Miniflare,convertV4MiniflareOptions} from "miniflare";
import {readFileSync,existsSync,mkdirSync,writeFileSync} from "node:fs";
import {testConfig,b64,sha} from "./keys.mjs";
export async function local({publicPort=8787,adminPort=8788,persist=false,publicLimits=30,releaseTrust={},downloadLimits=30,diagnostics=false,deviceLimits=10}={}){
 let t=Math.floor(Date.now()/1000);if(persist){mkdirSync(".local",{recursive:true});if(existsSync(".local/keyset-time"))t=Number(readFileSync(".local/keyset-time","utf8"));else writeFileSync(".local/keyset-time",String(t));if(t+89*86400<=Date.now()/1000)throw Error("Local test keyset expired. Move .local aside and create new test DB.")}
 const tc=testConfig(t),pb=tc.bindings,d1={DB:"apology-test-db"},common={modules:true,compatibilityDate:"2025-11-13",d1Databases:d1};
 const support=diagnostics?{r2Buckets:{DIAGNOSTIC_REPORTS:"apology-test-diagnostics"}}:{};
 const supportVars=diagnostics?{DIAGNOSTICS_ENABLED:"1"}:{};
 // Each listener has a separate Miniflare worker, with D1 on shared storage in one process.
 const mf=new Miniflare(convertV4MiniflareOptions({host:"127.0.0.1",port:publicPort,d1Persist:persist? "./.local/d1":false,workers:[
 {name:"public",...common,...support,scriptPath:"dist/public.js",bindings:{...pb,...supportVars},ratelimits:{IP_LIMIT:{namespace_id:"1001",simple:{limit:publicLimits,period:60}},DEVICE_LIMIT:{namespace_id:"1002",simple:{limit:deviceLimits,period:60}},KEY_LIMIT:{namespace_id:"1003",simple:{limit:6,period:60}}}},
 {name:"admin",...common,...support,scriptPath:"dist/admin-local.js",bindings:{AUD:pb.AUD,PEPPER:pb.PEPPER,PEPPER_ID:pb.PEPPER_ID,LICENSE_KEY_ARCHIVE_SECRET:b64(sha("apology-local-test-key-archive")),...releaseTrust,...supportVars,ADMIN_ORIGIN:"http://127.0.0.1:"+adminPort}},
 {name:"download",modules:true,compatibilityDate:"2025-11-13",scriptPath:"dist/download.js",
  bindings:{DOWNLOAD_ENABLED:"1"},serviceBindings:{AUTHORITY:{name:"public",entrypoint:"DownloadAuthority"}},
  r2Buckets:{RELEASES:"apology-test-releases"},ratelimits:{DOWNLOAD_LIMIT:{namespace_id:"1010",simple:{limit:downloadLimits,period:60}}}}
 ]}));
 let database=await mf.getD1Database("DB","public");
 // D1 exec accepts one SQL statement per line, so use prepare/batch for migration.
 if(!(await database.prepare("SELECT name FROM sqlite_master WHERE name='state_clock'").first())){let statements=readFileSync("migrations/0001_initial.sql","utf8").split(/\r?\n/).map(s=>s.trim()).filter(s=>s&&!s.startsWith("PRAGMA"));await database.batch(statements.map(s=>database.prepare(s)))}
 if(!(await database.prepare("SELECT name FROM sqlite_master WHERE name='release_control'").first())){
  let statements=readFileSync("migrations/0002_releases.sql","utf8").trim().split(/\r?\n/).filter(s=>s.trim());
  await database.batch(statements.map(s=>database.prepare(s)));
 }
 if (!(await database.prepare("PRAGMA table_info(releases)").all()).results.some(column => column.name === "pilot_license_id")) {
  await database.prepare(readFileSync("migrations/0003_release_pilots.sql", "utf8").trim()).run();
 }
 if (!(await database.prepare("SELECT name FROM sqlite_master WHERE name='diagnostic_requests'").first())) {
  const statements=readFileSync("migrations/0004_diagnostics.sql","utf8").split(";").map(s=>s.trim()).filter(Boolean);
  await database.batch(statements.map(s=>database.prepare(s)));
 }
 await database.prepare(readFileSync("migrations/0005_diagnostic_history.sql","utf8").trim()).run();
 if (!(await database.prepare("PRAGMA table_info(download_events)").all()).results.some(column => column.name === "ip_key")) {
  const statements=readFileSync("migrations/0006_download_ip_quota.sql","utf8").trim().split(/\r?\n/);
  await database.batch(statements.map(s=>database.prepare(s)));
 }
 if (!(await database.prepare("SELECT name FROM sqlite_master WHERE name='license_key_archive'").first())) {
  const statements=readFileSync("migrations/0007_license_key_archive.sql","utf8").trim().split(/\r?\n/);
  await database.batch(statements.map(sql=>database.prepare(sql)));
 }
 await database.batch([database.prepare("INSERT INTO signing_policy VALUES(1,?,?,?) ON CONFLICT(id) DO UPDATE SET generation=excluded.generation,kid=excluded.kid,keyset_hash=excluded.keyset_hash").bind(tc.ks.payload.generation,pb.LEASE_KID,b64(sha(pb.KEYSET)))]);
 return {mf,database,tc,download:await mf.getWorker("download"),bucket:await mf.getR2Bucket("RELEASES","download"),admin:await mf.getWorker("admin"),public:await mf.getWorker("public"),publicOrigin:"http://127.0.0.1:"+publicPort,adminOrigin:"http://127.0.0.1:"+adminPort}
}
