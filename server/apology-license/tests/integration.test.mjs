import test from "node:test";
import assert from "node:assert/strict";
import {sign,randomUUID,createPublicKey,verify} from "node:crypto";
import {readFileSync} from "node:fs";
import {execFileSync} from "node:child_process";
import {local} from "../scripts/local-env.mjs";
import {b64,sha,p256,proofBytes,verifyJws} from "../scripts/keys.mjs";
execFileSync(process.execPath,["scripts/build.mjs"]);
test("cross-platform static test vectors: independent Node/OpenSSL verification",()=>{
 let f=JSON.parse(readFileSync("fixtures/v1/vectors.json"));let root=createPublicKey({key:{kty:"OKP",crv:"Ed25519",x:f.root_public_key},format:"jwk"}),pub=createPublicKey({key:{kty:"OKP",crv:"Ed25519",x:f.lease_public_key},format:"jwk"});assert.deepEqual(verifyJws(f.keyset_response.keyset,root),f.keyset_payload);
 for(let v of Object.values(f.devices)){let raw=Buffer.from(v.device_key,"base64url"),point=createPublicKey({key:{kty:"EC",crv:"P-256",x:b64(raw.subarray(1,33)),y:b64(raw.subarray(33))},format:"jwk"});assert.equal(b64(sha(raw)),v.device_thumbprint);assert.equal(proofBytes(v.challenge),v.proof_transcript);assert.equal(Buffer.from(v.proof_transcript).toString("hex"),v.proof_transcript_hex);assert.ok(verify("sha256",Buffer.from(v.proof_transcript),point,Buffer.from(v.proof_der,"base64url")));assert.ok(verify("sha256",Buffer.from(v.proof_transcript),{key:point,dsaEncoding:"ieee-p1363"},Buffer.from(v.proof_p1363,"base64url")));assert.deepEqual(verifyJws(v.allow_response.decision,pub),v.allow_payload);assert.deepEqual(verifyJws(v.deny_response.decision,pub),v.deny_payload)}
});
test("D1 + real Workers runtime end-to-end contract",async t=>{
 let l=await local({publicPort:0,publicLimits:1000});t.after(()=>l.mf.dispose());let {public:pub,admin,database,tc,adminOrigin}=l;let reqnum=0;
 async function request(worker,origin,path,method="GET",data,extra={}){let headers={...(data!==undefined?{"Content-Type":"application/json"}:{}),...extra};let r=await worker.fetch(origin+path,{method,headers,...(data===undefined?{}:{body:typeof data==="string"?data:JSON.stringify(data)})});let j=await r.json();assert.ok(r.headers.get("X-Request-Id"));if(j.error)assert.equal(j.error.request_id,r.headers.get("X-Request-Id"));return {status:r.status,j,headers:r.headers}}
 const adm=(path,method="GET",data,extra={})=>request(admin,adminOrigin,"/admin/v1"+path,method,data,{Origin:adminOrigin,"X-Apology-CSRF":"1","Idempotency-Key":randomUUID(),...extra});
 const api=(path,method="GET",data)=>request(pub,"http://localhost","/v1"+path,method,data,{"CF-Connecting-IP":"198.51.100."+(++reqnum%200)});
 function ok(r,status){assert.equal(r.status,status,JSON.stringify(r.j));return r.j}
 let windows="apology.windows", android="apology.training.android",grants=[{product:windows,expires_at:null,features:["win.capture","win.core"],max_devices:1},{product:android,expires_at:null,features:["training.arena"],max_devices:1}];
 async function customer(ref){return ok(await adm("/customers","POST",{reference:ref,email:null,reason:"Test user"}),201)}
 async function license(c,gs=grants){return ok(await adm("/licenses","POST",{customer_id:c.id,grants:gs,reason:"Test license"}),201)}
 async function challenge(key,device,product=windows,provider="windows_software",build=100){return api("/challenges","POST",{op:"activate",product,build,device_key:device.raw,provider,license_key:key})}
 function proof(c,d){return b64(sign("sha256",Buffer.from(proofBytes(c)),{key:d.privateKey,dsaEncoding:"ieee-p1363"}))}
 function body(c,d){return {challenge_id:c.challenge_id,proof:proof(c,d)}}
 async function exch(c,d){return api("/exchanges","POST",body(c,d))}
 const decode=r=>verifyJws(ok(r,200).decision,tc.lease.publicKey);
 async function refresh(a,d,build=100){let c=ok(await api("/challenges","POST",{op:"refresh",product:a.product,build,activation_id:a.activation_id}),201);return decode(await exch(c,d))}
 await t.test("keyset and admin request validation",async()=>{let r=await api("/keyset");assert.deepEqual(verifyJws(ok(r,200).keyset,tc.root.publicKey),tc.ks.payload);assert.equal(r.headers.get("cache-control"),"public, max-age=300");assert.equal((await api("/keyset","POST",{})).status,405);assert.equal((await api("/challenges","POST",'{"op":"activate","op":"refresh"}')).status,400);assert.equal((await api("/challenges","POST"," ".repeat(5000))).status,413);assert.equal((await adm("/customers","POST",{reference:"denied",email:null,reason:"Test CSRF"},{"X-Apology-CSRF":"0"})).status,403);assert.equal((await adm("/customers?limit=0")).status,400)});
 let c=await customer("order-001"),{license:l1,license_key:key}=await license(c),d1=p256(),d2=p256(),d3=p256(),a1;
 await t.test("parallel proof exchanges reserve only one slot; exact replay; bad proof",async()=>{let c1=ok(await challenge(key,d1),201),c2=ok(await challenge(key,d2),201);let invalid=await exch(c1,d2);assert.equal(invalid.j.error.code,"INVALID_PROOF");let b1=body(c1,d1),b2=body(c2,d2);let results=await Promise.all([api("/exchanges","POST",b1),api("/exchanges","POST",b2)]);assert.deepEqual(results.map(x=>x.status).sort(),[200,409]);let win=results[0].status===200?0:1;let winner=win===0?b1:b2; if(win!==0)[d1,d2]=[d2,d1];a1=decode(results[win]);assert.equal(a1.seq,1);assert.equal(a1.offline_until-a1.issued_at,604800);assert.equal(a1.refresh_after-a1.issued_at,172800);let rer=await api("/exchanges","POST",winner);assert.deepEqual(ok(rer,200),results[win].j);assert.equal((await adm("/licenses/"+l1.id+"/activations")).j.items.length,1)});
 await t.test("same device restoration, Android independent slot/window",async()=>{let c1=ok(await challenge(key,d1),201);let a2=decode(await exch(c1,d1));assert.equal(a2.activation_id,a1.activation_id);assert.equal(a2.seq,2);let ca=ok(await challenge(key,d3,android,"android_software"),201);let aa=decode(await exch(ca,d3));assert.notEqual(aa.activation_id,a1.activation_id);assert.equal(aa.offline_until-aa.issued_at,172800);assert.equal(aa.refresh_after-aa.issued_at,43200);assert.deepEqual(aa.features,["training.arena"])});
 await t.test("customer pagination, mutation idempotency and optimistic conflict",async()=>{let iid=randomUUID(),o={reference:"order-002",email:null,reason:"Second customer"};let first=await adm("/customers","POST",o,{"Idempotency-Key":iid}),second=await adm("/customers","POST",o,{"Idempotency-Key":iid});assert.deepEqual(ok(first,201),ok(second,201));assert.equal((await adm("/customers","POST",{...o,reference:"order-003"},{"Idempotency-Key":iid})).status,409);let p=ok(await adm("/customers?limit=1"),200);assert.equal(p.items.length,1);assert.ok(p.next_cursor);let p2=ok(await adm("/customers?limit=1&cursor="+p.next_cursor),200);assert.notEqual(p.items[0].id,p2.items[0].id);assert.equal((await adm("/customers?reference=order-002&cursor="+p.next_cursor)).status,400);assert.equal((await adm("/customers/"+c.id,"PATCH",{email:null,state:"active",expected_revision:999,reason:"Stale revision"})).status,409)});
 await t.test("revocation, restore, min build signed decisions, reset and new key",async()=>{let grant=grants[0],old=ok(await adm("/licenses/"+l1.id),200);let {product,...body}=grant;
 let next=ok(await adm("/licenses/"+l1.id+"/grants/"+windows,"PATCH",{...body,state:"revoked",expected_revision:old.revision}),200);let deny=await refresh(a1,d1);assert.equal(deny.reason,"LICENSE_REVOKED");assert.deepEqual(deny.features,[]);assert.equal(deny.offline_until,deny.issued_at);
 const audit=ok(await adm("/audit?scope_id="+l1.id),200);
 assert.ok(audit.items.some(event=>event.action==="grant.update" && event.reason==="No reason provided."));
 next=ok(await adm("/licenses/"+l1.id+"/grants/"+windows,"PATCH",{...body,state:"active",expected_revision:next.revision,reason:""}),200);
 const restored=await refresh(a1,d1);
 assert.equal(restored.decision,"allow");
 assert.equal(restored.activation_id,a1.activation_id);
 assert.deepEqual(restored.features,body.features);
 assert.equal(next.grants.find(g=>g.product===windows).expires_at,body.expires_at);
 let p=ok(await adm("/policies"),200).items.find(x=>x.product===windows);ok(await adm("/policies/"+windows,"PATCH",{min_build:101,expected_revision:p.revision,reason:"Require update"}),200);assert.equal((await refresh(a1,d1)).reason,"UPDATE_REQUIRED");
 let a=ok(await adm("/licenses/"+l1.id+"/activations?product="+windows),200).items[0];ok(await adm("/activations/"+a.id+"/reset","POST",{expected_revision:a.revision,reason:"Reset test"}),200);assert.equal((await refresh(a1,d1,101)).reason,"ACTIVATION_RESET");
 let newer=ok(await challenge(key,d2,windows,"windows_software",101),201);assert.equal(decode(await exch(newer,d2)).decision,"allow");
 });
 await t.test("key replacement preserves a revoked product and audit records omitted notes",async()=>{
 const buyer=ok(await adm("/customers","POST",{reference:"optional-reason",email:null,reason:"  "}),201);
 const first=ok(await adm("/licenses","POST",{customer_id:buyer.id,grants:[grants[0]]}),201);
 const device=p256();
 const activation=decode(await exch(ok(await challenge(first.license_key,device,windows,"windows_software",101),201),device));
 const {product,...body}=grants[0];
 const path="/licenses/"+first.license.id;
 assert.equal((await adm(path+"/grants/"+windows,"PATCH",{...body,state:"revoked",expected_revision:1,reason:"ab"})).status,400);
 const revoked=ok(await adm(path+"/grants/"+windows,"PATCH",{...body,state:"revoked",expected_revision:1,reason:"Rotation test"}),200);
 const sameDevice=ok(await challenge(first.license_key,device,windows,"windows_software",101),201);
 assert.equal(decode(await exch(sameDevice,device)).reason,"LICENSE_REVOKED");
 const unboundDevice=p256();
 const challengeForNewDevice=ok(await challenge(first.license_key,unboundDevice,windows,"windows_software",101),201);
 assert.equal(ok(await exch(challengeForNewDevice,unboundDevice),403).error.code,"ACTIVATION_DENIED");
 const rotated=ok(await adm(path+"/rotate-key","POST",{expected_revision:revoked.revision}),200);
 assert.equal(rotated.license.grants[0].effective_state,"revoked");
 assert.equal((await refresh(activation,device,101)).reason,"LICENSE_REVOKED");
 assert.equal(ok(await challenge(first.license_key,device,windows,"windows_software",101),403).error.code,"ACTIVATION_DENIED");
 const events=ok(await adm("/audit?scope_id="+first.license.id),200).items;
 assert.ok(events.some(event=>event.action==="grant.update" && event.reason==="Rotation test"));
 assert.ok(events.some(event=>event.action==="license.rotate" && event.reason==="No reason provided."));
 });
 await t.test("license search and stable sort across pages",async()=>{
  const buyer=await customer("order_Sort");
  const first=await license(buyer), second=await license(buyer);
  const ids=[first.license.id,second.license.id].sort();
  await database.prepare("UPDATE licenses SET created_at=? WHERE customer_id=?").bind(123,buyer.id).run();
  for(const [sort,order] of [["newest",ids.slice().reverse()],["oldest",ids],["customer",ids]]){
   const path="/licenses?match=exact&q=ORDER_SORT&sort="+sort+"&limit=1";
   const firstPage=ok(await adm(path),200);
   assert.equal(firstPage.items[0].id,order[0]);
   assert.equal(firstPage.items[0].customer_reference,buyer.reference);
   assert.equal(Object.hasOwn(firstPage.items[0],"at"),false);
   const next=ok(await adm(path+"&cursor="+firstPage.next_cursor),200);
   assert.equal(next.items[0].id,order[1]);
   assert.equal(next.next_cursor,null);
   assert.equal((await adm(path.replace("ORDER_SORT","other")+"&cursor="+firstPage.next_cursor)).status,400);
  }
  assert.deepEqual(ok(await adm("/licenses?match=contains&q=er_so"),200).items.map(item=>item.id),ids);
  assert.equal(ok(await adm("/licenses?match=exact&q=er_so"),200).items.length,0);
  assert.equal(ok(await adm("/licenses?q=%25"),200).items.length,0);
  assert.equal(ok(await adm("/licenses?q="+a1.activation_id),200).items[0].id,l1.id);
  assert.equal(ok(await adm("/customers?q=order_S"),200).items[0].id,buyer.id);
  assert.equal(ok(await adm("/customers?match=exact&q=order_S"),200).items.length,0);
 });
 await t.test("issue, reveal, rotate and recover an archived code without plaintext storage",async()=>{
  const payload={customer_id:c.id,grants:[grants[0]],reason:"New sale"},iid=randomUUID();
  const original=ok(await adm("/licenses","POST",payload,{"Idempotency-Key":iid}),201);
  const path="/licenses/"+original.license.id,reveal=path+"/reveal-key";
  assert.equal((await adm("/licenses","POST",payload,{"Idempotency-Key":iid})).status,409);
  assert.equal(ok(await adm(reveal,"POST",{}),200).license_key,original.license_key);
  await database.prepare("DELETE FROM license_key_archive WHERE license_id=?").bind(original.license.id).run();
  assert.equal(ok(await adm(path),200).key_available,false);
  assert.equal((await adm(reveal,"POST",{})).j.error.code,"LICENSE_KEY_UNAVAILABLE");
  const rotated=ok(await adm(path+"/rotate-key","POST",{expected_revision:1,reason:"Rotate sale code"}),200);
  assert.notEqual(rotated.license_key,original.license_key);
  assert.equal(ok(await adm(reveal,"POST",{}),200).license_key,rotated.license_key);
  assert.equal((await challenge(original.license_key,p256(),windows,"windows_software",101)).j.error.code,"ACTIVATION_DENIED");
  const events=ok(await adm("/audit?scope_id="+original.license.id),200).items;
  assert.equal(events.filter(event=>event.action==="license.key.reveal").length,2);
  for(const table of ["licenses","license_key_archive","admin_idempotency","admin_audit"]){
   const stored=JSON.stringify(await database.prepare("SELECT * FROM "+table).all());
   assert.ok(!stored.includes(original.license_key));
   assert.ok(!stored.includes(rotated.license_key));
  }
  const other=await license(c);
  const {ciphertext}=await database.prepare("SELECT ciphertext FROM license_key_archive WHERE license_id=?").bind(other.license.id).first();
  await database.prepare("UPDATE license_key_archive SET ciphertext=? WHERE license_id=?").bind(ciphertext,original.license.id).run();
  assert.equal((await adm(reveal,"POST",{})).status,503);
 });
 await t.test("expired challenge and signed keyset configuration mismatch",async()=>{let c=await customer("expiry-test"),{license_key:key}=await license(c),d=p256(),ch=ok(await challenge(key,d,windows,"windows_software",101),201);await database.prepare("UPDATE challenges SET expires_at=0 WHERE id=?").bind(ch.challenge_id).run();assert.equal((await exch(ch,d)).j.error.code,"CHALLENGE_EXPIRED");await database.prepare("UPDATE signing_policy SET generation=2").run();assert.equal((await api("/keyset")).status,503)});
});
