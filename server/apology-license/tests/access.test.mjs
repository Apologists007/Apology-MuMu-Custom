import test from "node:test";
import assert from "node:assert/strict";
import {generateKeyPairSync,sign,randomUUID} from "node:crypto";
import {Miniflare,convertV4MiniflareOptions} from "miniflare";
import {readFileSync} from "node:fs";
import {b64,sha,testConfig} from "../scripts/keys.mjs";
test("production admin Worker: Access JWT, issuer, audience, role, hostname and CSRF",async t=>{
 let pair=generateKeyPairSync("rsa",{modulusLength:2048}),jwk={...pair.publicKey.export({format:"jwk"}),kid:"test-access-key",alg:"RS256",use:"sig"},iss="https://test.cloudflareaccess.com",aud="local-access-audience",origin="https://admin.example.test",tc=testConfig();
 let m=new Miniflare(convertV4MiniflareOptions({modules:true,scriptPath:"dist/admin.js",compatibilityDate:"2025-11-13",d1Databases:{DB:"admin-test"},bindings:{AUD:"apology.license.test",PEPPER:tc.bindings.PEPPER,PEPPER_ID:tc.bindings.PEPPER_ID,LICENSE_KEY_ARCHIVE_SECRET:b64(sha("access-test-archive")),ACCESS_ISSUER:iss,ACCESS_AUD:aud,ADMIN_ORIGIN:origin,ADMIN_ROLES:JSON.stringify({[iss+"|viewer"]:"viewer",[iss+"|support"]:"support",[iss+"|owner"]:"owner"})},outboundService:async req=>new URL(req.url).origin===iss?Response.json({keys:[jwk]}):new Response("unexpected",{status:404})}));
 t.after(()=>m.dispose());let db=await m.getD1Database("DB");let statements=readFileSync("migrations/0001_initial.sql","utf8").split(/\r?\n/).map(x=>x.trim()).filter(x=>x&&!x.startsWith("PRAGMA"));await db.batch(statements.map(x=>db.prepare(x)));
 const releaseSql=readFileSync("migrations/0002_releases.sql","utf8").trim().split(/\r?\n/);
 await db.batch(releaseSql.map(sql=>db.prepare(sql)));
 const archiveSql=readFileSync("migrations/0007_license_key_archive.sql","utf8").trim().split(/\r?\n/);
 await db.batch(archiveSql.map(sql=>db.prepare(sql)));
 function token(sub,extra={}){let msg=b64(JSON.stringify({alg:"RS256",kid:jwk.kid,typ:"JWT"}))+"."+b64(JSON.stringify({iss,sub,aud:[aud],exp:Math.floor(Date.now()/1000)+600,...extra}));return msg+"."+b64(sign("RSA-SHA256",Buffer.from(msg),pair.privateKey))}
 async function call(path,sub,method="GET",body,extra={},host=origin){let headers={...(sub?{"Cf-Access-Jwt-Assertion":token(sub)}:{}),...(body?{"Content-Type":"application/json",Origin:origin,"X-Apology-CSRF":"1","Idempotency-Key":randomUUID()}:{}),...extra};return m.dispatchFetch(host+path,{method,headers,...(body?{body:JSON.stringify(body)}:{})})}
 assert.equal((await call("/",null)).status,401);assert.equal((await call("/app.js",null)).status,401);assert.equal((await call("/", "unknown")).status,403);assert.equal((await call("/", "owner","GET",undefined,{},"https://other.example.test")).status,403);assert.equal((await call("/", "owner","GET",undefined,{"Cf-Access-Jwt-Assertion":token("owner",{aud:["wrong"]})})).status,401);assert.equal((await call("/", "owner","GET",undefined,{"Cf-Access-Jwt-Assertion":token("owner",{exp:0})})).status,401);assert.equal((await call("/", "owner","GET",undefined,{"Cf-Access-Jwt-Assertion":token("owner",{iss:"https://wrong.cloudflareaccess.com"})})).status,401);
 let page=await call("/","owner");assert.equal(page.status,200);assert.match(await page.text(),/APOLOGY/);assert.match(page.headers.get("content-security-policy"),/frame-ancestors 'none'/);
 let payload={reference:"RBAC-test",email:"test@example.test",reason:"Test RBAC"};assert.equal((await call("/admin/v1/customers","viewer","POST",payload)).status,403);assert.equal((await call("/admin/v1/customers","support","POST",payload,{"X-Apology-CSRF":"0"})).status,403);
 let created=await call("/admin/v1/customers","support","POST",payload);assert.equal(created.status,201);let c=await created.json();let v=await call("/admin/v1/customers/"+c.id,"viewer");assert.equal(v.status,200);assert.equal((await v.json()).email,null);
 const emailSearch="/admin/v1/customers?match=exact&q=test%40example.test";
 assert.equal((await (await call(emailSearch,"viewer")).json()).items.length,0);
 assert.equal((await (await call(emailSearch,"support")).json()).items[0].id,c.id);
 const issued=await call("/admin/v1/licenses","owner","POST",{customer_id:c.id,
  grants:[{product:"apology.windows",expires_at:null,features:["win.core"],max_devices:1}]});
 assert.equal(issued.status,201);
 const sale=await issued.json(), detail="/admin/v1/licenses/"+sale.license.id, reveal=detail+"/reveal-key";
 assert.equal((await (await call(detail,"viewer")).json()).key_available,null);
 assert.equal((await (await call(detail,"owner")).json()).key_available,true);
 assert.equal((await call(reveal,"owner")).status,405);
 assert.equal((await call(reveal,"owner","POST",{},{Origin:"https://other.example.test"})).status,403);
 assert.equal((await call(reveal,"owner","POST",{},{"X-Apology-CSRF":"0"})).status,403);
 for(const user of ["support","viewer"])assert.equal((await call(reveal,user,"POST",{})).status,403);
 const shown=await call(reveal,"owner","POST",{});
 assert.equal(shown.status,200);
 assert.equal(shown.headers.get("Cache-Control"),"no-store");
 assert.equal((await shown.json()).license_key,sale.license_key);
 assert.equal((await call("/admin/v1/customers/"+c.id,"support","PATCH",{email:c.email,state:"disabled",expected_revision:1,reason:"Disable"})).status,403);assert.equal((await call("/admin/v1/audit","viewer")).status,403);assert.equal((await call("/admin/v1/audit","owner")).status,200);
 const releaseControl="/admin/v1/releases/control", switchBody={enabled:true,expected_revision:1};
 assert.equal((await call(releaseControl,null)).status,401);
 assert.equal((await call(releaseControl,"viewer","PATCH",switchBody)).status,403);
 assert.equal((await call(releaseControl,"support","PATCH",switchBody)).status,403);
 assert.equal((await call(releaseControl,"owner","PATCH",switchBody,{Origin:"https://other.example.test"})).status,403);
 assert.equal((await call("/admin/v1/releases/"+randomUUID()+"/downloads","viewer")).status,403);
 assert.equal((await (await call(releaseControl,"viewer")).json()).can_manage,false);
 assert.equal((await (await call(releaseControl,"owner")).json()).can_manage,true);
 assert.equal((await call(releaseControl,"owner","PATCH",switchBody)).status,200);
 let who=await call("/whoami","owner");assert.equal(who.status,200);assert.deepEqual(await who.json(),{iss,sub:"owner"});
});
