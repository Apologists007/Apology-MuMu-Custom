import assert from "node:assert/strict";
import { createHash, generateKeyPairSync, randomUUID, sign } from "node:crypto";
import { mkdtemp, readFile, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import test from "node:test";
import { local } from "../scripts/local-env.mjs";
import { jws } from "../scripts/keys.mjs";
import { packFixture, verifyManifest } from "../scripts/release-package.mjs";

const now = () => Math.floor(Date.now()/1000);
const sha = b => createHash("sha256").update(b).digest("base64url");
const encode = value => Buffer.from(JSON.stringify(value)).toString("base64url");
const product = "apology.windows";
const aud = "apology.release.test";
const kid = "fixture-01";
const ec = () => generateKeyPairSync("ec",{namedCurve:"prime256v1"});
const proof = (key, fields) => sign("sha256",Buffer.from(fields.join("\n")),{key:key.privateKey,dsaEncoding:"ieee-p1363"}).toString("base64url");

test("private R2 delivery through named Service Binding", async t => {
 const keys = generateKeyPairSync("ed25519");
 const dir = await mkdtemp(join(tmpdir(),"apology-delivery-test-"));
 t.after(()=>rm(dir,{recursive:true,force:true}));
 const {signed,payload,archive} = await packFixture({version:"1.2.3-test",output:join(dir,"package"),key:keys.privateKey,kid,aud});
 const file = await readFile(archive);
 const env = await local({publicPort:0,publicLimits:1000,downloadLimits:1000,
  releaseTrust:{RELEASE_PUBLIC:keys.publicKey.export({format:"jwk"}).x,RELEASE_KID:kid,RELEASE_AUD:aud}});
 t.after(()=>env.mf.dispose());
 const {admin,adminOrigin,public:license,download,bucket,database,tc} = env;
 const request = (worker,url,method,data,headers={}) => worker.fetch(url,{method,headers:{
  ...(data===undefined?{}:{"Content-Type":"application/json"}),...headers},
  ...(data===undefined?{}:{body:JSON.stringify(data)})});
 const adm = (path,method="GET",data,extra={}) => request(admin,adminOrigin+"/admin/v1"+path,method,data,
  {Origin:adminOrigin,"X-Apology-CSRF":"1","Idempotency-Key":randomUUID(),...extra});
 const lic = (path,data) => request(license,"http://localhost"+path,"POST",data);
 const open = (challenge,device,version=null) => request(download,"http://localhost/v1/download-sessions","POST",{
  challenge_id:challenge,version,proof:proof(device,["APOLOGY-DOWNLOAD-SESSION-V1",tc.bindings.AUD,challenge,version??"-"])
 });
 const get = (sid,device,range,nonce=randomUUID(),timestamp=now(),ip,maxWait="300") => {
  const signature=proof(device,["APOLOGY-DOWNLOAD-GET-V1",tc.bindings.AUD,sid,nonce,timestamp,range??"-"]);
  return request(download,"http://localhost/v1/downloads/"+sid+"/archive","GET",undefined,
   {"X-Apology-Request":nonce,"X-Apology-Time":String(timestamp),"X-Apology-Proof":signature,
    ...(range?{Range:range}:{}),...(ip?{"CF-Connecting-IP":ip}:{}),...(maxWait?{"X-Apology-Max-Retry-After":maxWait}:{})});
 };
 async function status(p, expected, code) {
  const r = await p;
  assert.equal(r.status,expected,r.status===expected?"":await r.text());
  if (code) assert.equal((await r.clone().json()).error.code,code);
  return r;
 }
 const json = async (p,s) => (await status(p,s)).json();
 const patch = (path,body) => adm(path,"PATCH",{...body,reason:"Delivery test"});
 const device=ec(), other=ec();
 const grant={product,expires_at:null,features:["win.core"],max_devices:1};
 const customer=await json(adm("/customers","POST",{reference:"release-fixture",email:null}),201);
 const issued=await json(adm("/licenses","POST",{customer_id:customer.id,grants:[grant]}),201);
 async function exchange(activation, currentDevice=device, currentLicense=issued) {
  const jwk=currentDevice.publicKey.export({format:"jwk"});
  const raw=Buffer.concat([Buffer.from([4]),Buffer.from(jwk.x,"base64url"),Buffer.from(jwk.y,"base64url")]).toString("base64url");
  const c=await json(lic("/v1/challenges",activation?{op:"refresh",product,build:1,activation_id:activation}:
   {op:"activate",product,build:1,provider:"windows_software",device_key:raw,license_key:currentLicense.license_key}),201);
  const sig=proof(currentDevice,["APOLOGY-DEVICE-PROOF-V1",c.aud,c.op,c.product,c.build,c.challenge_id,c.nonce,c.device_thumbprint,c.activation_id??"-",c.expires_at]);
  const result=await json(lic("/v1/exchanges",{challenge_id:c.challenge_id,proof:sig}),200);
  return {challenge:c.challenge_id,...JSON.parse(Buffer.from(result.decision.split(".")[1],"base64url"))};
 }
 const register = token => adm("/releases","POST",{manifest:token});
 let release,control,activation,session;

 await t.test("manifest integrity, budget and closed-by-default infrastructure", async () => {
  assert.deepEqual(verifyManifest(signed,keys.publicKey,kid,aud),payload);
  assert.equal(sha(file),payload.sha256);
  const changed=Buffer.from(file);
  changed[0]^=1;
  assert.notEqual(sha(changed),payload.sha256);
  const corrupt=signed.split(".");
  corrupt[1]=encode({...payload,version:"9.9.9-test"});
  await status(register(corrupt.join(".")),400);
  const parts=signed.split(".");
  const fake=(version,size)=>{
   const input=parts[0]+"."+encode({...payload,bytes:size,version});
   return input+"."+sign(null,Buffer.from(input),keys.privateKey).toString("base64url");
  };
  // Two concurrent reservations would exceed 8 GB in total once the real fixture is reserved.
  release=await json(register(signed),201);
  const budgets=await Promise.all([register(fake("2.0.0-test",4_000_000_000)),register(fake("2.0.1-test",4_000_000_000))]);
  assert.deepEqual(budgets.map(r=>r.status).sort(),[201,409]);
  await status(patch("/releases/"+release.id,{state:"published",expected_revision:release.revision}),409);
  const upload=await bucket.createMultipartUpload("releases/"+release.version+"/"+release.sha256+".zip",{storageClass:"Standard"});
  const stored=await upload.complete([await upload.uploadPart(1,file)]);
  assert.match(stored.etag,/^[a-f0-9]{32}-1$/);
  release=await json(patch("/releases/"+release.id+"/seal",{etag:stored.etag,expected_revision:release.revision}),200);
  release=await json(patch("/releases/"+release.id,{state:"published",expected_revision:release.revision}),200);
  activation=await exchange();
  assert.equal(activation.decision,"allow");
  await status(lic("/authorize",{}),404);
  await status(open(activation.challenge,device),503,"DOWNLOADS_DISABLED");
  control=await json(patch("/releases/control",{enabled:true,expected_revision:1}),200);
 });

 await t.test("fresh online activation, proof of possession and replay",async()=>{
  await status(open(randomUUID(),device),403,"ONLINE_ACTIVATION_REQUIRED");
  await status(open(activation.challenge,other),403,"INVALID_PROOF");
  await status(open(activation.challenge,device,"9.9.9-test"),404,"RELEASE_UNAVAILABLE");
  session=await json(open(activation.challenge,device),201);
  assert.equal(session.manifest,signed);
  await status(open(activation.challenge,device),409,"REPLAY");
  await status(get(session.session_id,other,"bytes=0-9"),403,"INVALID_PROOF");
  await status(get(session.session_id,device,"bytes=0-9",randomUUID(),now()-61),403,"STALE_REQUEST");
  await status(get(session.session_id,device,"bytes=0-1,4-5"),416,"RANGE_NOT_SATISFIABLE");
 });

 await t.test("parallel stream rejected, interruption, range resume and integrity",async()=>{
  const nonce=randomUUID(),sid=session.session_id;
  const first=await status(get(sid,device,undefined,nonce),200);
  assert.equal(first.headers.get("cache-control"),"private, no-store, no-transform");
  const lock=await status(get(sid,device,"bytes=0-9"),429,"DOWNLOAD_LIMIT");
  assert.equal(lock.headers.get("Retry-After"),"60");
  const reader=first.body.getReader();
  const initial=Buffer.from((await reader.read()).value);
  assert.ok(initial.length<file.length);
  await reader.cancel();
  for(let i=0;i<100;i++){
   const event=await database.prepare("SELECT outcome FROM download_events WHERE id=?").bind(nonce).first();
   if(event.outcome!==null) break;
   await new Promise(resolve=>setTimeout(resolve,20));
  }
  const ended=await database.prepare("SELECT outcome FROM download_events WHERE id=?").bind(nonce).first();
  assert.equal(ended.outcome,"interrupted");
  await status(get(sid,device,undefined,nonce),409,"REPLAY");
  const resumed=await status(get(sid,device,"bytes="+initial.length+"-"),206);
  assert.equal(resumed.headers.get("Content-Range"),`bytes ${initial.length}-${file.length-1}/${file.length}`);
  assert.equal(sha(Buffer.concat([initial,Buffer.from(await resumed.arrayBuffer())])),payload.sha256);
  const history=await json(adm("/releases/"+release.id+"/downloads?limit=1"),200);
  assert.equal(history.items.length,1);
  assert.ok(history.next_cursor);
  assert.equal((await json(adm("/releases/"+release.id+"/downloads?limit=1&cursor="+history.next_cursor),200)).items.length,1);
 });

 await t.test("limits, expiry, revocation, release pause and emergency stop",async()=>{
  const sid=session.session_id;
  await database.prepare("UPDATE download_usage SET reads=2000 WHERE day=unixepoch()/86400").run();
  await status(get(sid,device,"bytes=0-3"),429,"DOWNLOAD_LIMIT");
  await database.prepare("UPDATE download_usage SET reads=2 WHERE day=unixepoch()/86400").run();
  await database.prepare("UPDATE grants SET expires_at=unixepoch()-1 WHERE license_id=?").bind(issued.license.id).run();
  await status(get(sid,device,"bytes=0-3"),403,"DOWNLOAD_DENIED");
  const denied=await exchange(activation.activation_id);
  assert.equal(denied.reason,"LICENSE_EXPIRED");
  await status(open(denied.challenge,device),403,"ONLINE_ACTIVATION_REQUIRED");
  await database.prepare("UPDATE grants SET expires_at=NULL WHERE license_id=?").bind(issued.license.id).run();
  const {product:_,...rights}=grant;
  await json(patch("/licenses/"+issued.license.id+"/grants/"+product,{...rights,state:"revoked",expected_revision:1}),200);
  await status(get(sid,device,"bytes=0-3"),403,"DOWNLOAD_DENIED");
  const revoked=await exchange(activation.activation_id);
  assert.equal(revoked.reason,"LICENSE_REVOKED");
  await status(open(revoked.challenge,device),403,"ONLINE_ACTIVATION_REQUIRED");
  await json(patch("/licenses/"+issued.license.id+"/grants/"+product,{...rights,state:"active",expected_revision:2}),200);
  activation=await exchange(activation.activation_id);
  session=await json(open(activation.challenge,device),201);
  release=await json(patch("/releases/"+release.id,{state:"paused",expected_revision:release.revision}),200);
  await status(get(session.session_id,device,"bytes=0-3"),403,"DOWNLOAD_DENIED");
  release=await json(patch("/releases/"+release.id,{state:"published",expected_revision:release.revision}),200);
  activation=await exchange(activation.activation_id);
  session=await json(open(activation.challenge,device),201);
  control=await json(patch("/releases/control",{enabled:false,expected_revision:control.revision}),200);
  await status(get(session.session_id,device,"bytes=0-3"),403,"DOWNLOAD_DENIED");
  const got=await json(adm("/releases/control"),200);
  assert.equal(got.enabled,0);
  assert.equal(got.usage.sessions,3);
 });

 await t.test("a scoped release is available only to its designated license", async () => {
  const pilotDevice=ec();
  const pilotLicense=await json(adm("/licenses","POST",{customer_id:customer.id,grants:[grant]}),201);
  const version="1.2.4";
  const [header]=signed.split(".");
  const input=header+"."+encode({...payload,version,test:false});
  const token=input+"."+sign(null,Buffer.from(input),keys.privateKey).toString("base64url");
  await status(register(token),400);
  await status(adm("/releases","POST",{manifest:token,pilot_license_id:randomUUID()}),400);
  let pilot=await json(adm("/releases","POST",{manifest:token,pilot_license_id:pilotLicense.license.id}),201);
  assert.equal(pilot.pilot_license_id,pilotLicense.license.id);
  const stored=await bucket.put(`releases/${version}/${pilot.sha256}.zip`,file,{storageClass:"Standard"});
  pilot=await json(patch("/releases/"+pilot.id+"/seal",{etag:stored.etag,expected_revision:pilot.revision}),200);
  pilot=await json(patch("/releases/"+pilot.id,{state:"published",expected_revision:pilot.revision}),200);
  await status(patch("/releases/"+pilot.id+"/promote",{expected_revision:pilot.revision}),409,"CONFLICT");
  const allowed=await exchange(undefined,pilotDevice,pilotLicense);
  const ordinary=await exchange(undefined,other,await json(adm("/licenses","POST",{customer_id:customer.id,grants:[grant]}),201));
  await status(open(ordinary.challenge,other,version),503,"DOWNLOADS_DISABLED");
  await status(open(ordinary.challenge,other),503,"DOWNLOADS_DISABLED");
  const scoped=await json(open(allowed.challenge,pilotDevice),201);
  assert.equal(scoped.version,version);
  const recentReads=(releaseId,licenseId,count,bytes=10,age=0,ipKey=null)=>database.prepare(`
   WITH RECURSIVE sequence(n) AS (SELECT 1 UNION ALL SELECT n+1 FROM sequence WHERE n<?)
   INSERT INTO download_events(id,release_id,license_id,at,deadline,offset,bytes,ended_at,outcome,ip_key)
   SELECT lower(hex(randomblob(16))),?,?,unixepoch()-?,unixepoch()+120,0,?,unixepoch(),'served',? FROM sequence
  `).bind(count,releaseId,licenseId,age,bytes,ipKey).run();
  await recentReads(pilot.id,pilotLicense.license.id,59);
  const bytes=await status(get(scoped.session_id,pilotDevice,"bytes=0-9"),206);
  assert.deepEqual(Buffer.from(await bytes.arrayBuffer()),file.subarray(0,10));
  const requestsLimited=await status(get(scoped.session_id,pilotDevice,"bytes=0-9"),429,"DOWNLOAD_LIMIT");
  assert.ok(Number(requestsLimited.headers.get("Retry-After"))>=295);
  pilot=await json(patch("/releases/"+pilot.id,{state:"paused",expected_revision:pilot.revision}),200);
  await status(get(scoped.session_id,pilotDevice,"bytes=0-9"),403,"DOWNLOAD_DENIED");
  pilot=await json(patch("/releases/"+pilot.id,{state:"published",expected_revision:pilot.revision}),200);
  control=await json(patch("/releases/control",{enabled:true,expected_revision:control.revision}),200);
  await status(open(ordinary.challenge,other,version),404,"RELEASE_UNAVAILABLE");
  const unscoped=await json(open(ordinary.challenge,other),201);
  assert.equal(unscoped.version,release.version);
  const restrictedDevice=ec();
  const restrictedLicense=await json(adm("/licenses","POST",{customer_id:customer.id,grants:[
   {...grant,features:["win.capture"]}
  ]}),201);
  const restricted=await exchange(undefined,restrictedDevice,restrictedLicense);
  assert.equal(restricted.decision,"allow");
  await status(open(restricted.challenge,restrictedDevice),403,"ONLINE_ACTIVATION_REQUIRED");
  const largeChunk=32*1024*1024;
  const sharedIp="192.0.2.1", otherIp="192.0.2.2", ipKey=sha(sharedIp);
  const fetchRange=(ip,range="bytes=0-9")=>get(unscoped.session_id,other,range,randomUUID(),now(),ip);
  await recentReads(pilot.id,pilotLicense.license.id,59,largeChunk,120,ipKey);
  await recentReads(pilot.id,pilotLicense.license.id,1,2_000_000_000-59*largeChunk-1,120,ipKey);
  await recentReads(pilot.id,pilotLicense.license.id,1,1,240,ipKey);
  await recentReads(pilot.id,pilotLicense.license.id,3,largeChunk,301,ipKey);
  const limited=await status(fetchRange(sharedIp),429,"DOWNLOAD_LIMIT");
  const wait=Number(limited.headers.get("Retry-After"));
  assert.ok(wait>=175 && wait<=180);
  assert.equal((await limited.json()).error.retry_after,wait);
  const legacy=await status(get(unscoped.session_id,other,"bytes=0-9",randomUUID(),now(),sharedIp,null),429,"DOWNLOAD_LIMIT");
  assert.equal(legacy.headers.get("Retry-After"),"60");
  const independent=await status(fetchRange(otherIp),206);
  assert.deepEqual(Buffer.from(await independent.arrayBuffer()),file.subarray(0,10));
  await database.prepare("UPDATE download_events SET at=at-180 WHERE ip_key=?").bind(ipKey).run();
  await recentReads(pilot.id,pilotLicense.license.id,59,largeChunk,120,ipKey);
  await recentReads(pilot.id,pilotLicense.license.id,1,2_000_000_000-59*largeChunk-10,120,ipKey);
  const last=await status(fetchRange(sharedIp),206);
  assert.deepEqual(Buffer.from(await last.arrayBuffer()),file.subarray(0,10));
  await status(fetchRange(sharedIp,"bytes=0-0"),429,"DOWNLOAD_LIMIT");
 });

 await t.test("OTA is selected by source version and stays separate from full packages", async () => {
  const version = "1.2.5-ota.1.2.3";
  const token = jws(keys.privateKey, kid, "apology-release-v1", {...payload, version});
  let ota = await json(register(token), 201);
  const object = await bucket.put("releases/"+version+"/"+ota.sha256+".zip", file, {storageClass:"Standard"});
  ota = await json(patch("/releases/"+ota.id+"/seal", {etag:object.etag,expected_revision:ota.revision}), 200);
  ota = await json(patch("/releases/"+ota.id, {state:"published",expected_revision:ota.revision}), 200);
  // Ensure the OTA package sorts ahead of the full package by publication time.
  await database.prepare("UPDATE releases SET published_at=unixepoch()+1 WHERE id=?").bind(ota.id).run();
  const updateDevice = ec();
  const updateLicense = await json(adm("/licenses","POST",{customer_id:customer.id,grants:[grant]}),201);
  const active = await exchange(undefined, updateDevice, updateLicense);
  await status(open(active.challenge, other, "1.2.3-ota"), 403, "INVALID_PROOF");
  await status(open(active.challenge, updateDevice, "1.2.4-ota"), 404, "RELEASE_UNAVAILABLE");
  const update = await json(open(active.challenge, updateDevice, "1.2.3-ota"), 201);
  assert.equal(update.version, version);
  assert.equal(update.manifest, token);
  const resumed = await exchange(active.activation_id, updateDevice);
  assert.equal((await json(open(resumed.challenge, updateDevice, version),201)).version, version);
  const installer = await exchange(active.activation_id, updateDevice);
  assert.equal((await json(open(installer.challenge, updateDevice),201)).version, release.version);
 });

 await t.test("new installers and OTA choose compatible releases by version", async () => {
  const publish = async (version, pilot_license_id) => {
   const manifest = jws(keys.privateKey, kid, "apology-release-v1", {...payload, version});
   let row = await json(adm("/releases","POST",{manifest,...(pilot_license_id ? {pilot_license_id} : {})}),201);
   const object = await bucket.put("releases/"+version+"/"+row.sha256+".zip",file,{storageClass:"Standard"});
   row = await json(patch("/releases/"+row.id+"/seal",{etag:object.etag,expected_revision:row.revision}),200);
   await json(patch("/releases/"+row.id,{state:"published",expected_revision:row.revision}),200);
  };
  const normal = await json(adm("/licenses","POST",{customer_id:customer.id,grants:[grant]}),201);
  const pilot = await json(adm("/licenses","POST",{customer_id:customer.id,grants:[grant]}),201);
  await publish("102.0.10-ota.102.0.6");
  await publish("102.0.7-ota.102.0.6");
  await publish("102.0.11-ota.102.0.6",pilot.license.id);
  await publish("102.0.10");
  await publish("102.0.10-repair");
  const device = ec(), pilotDevice = ec();
  const active = await exchange(undefined,device,normal);
  const picked = await json(open(active.challenge,device,"102.0.6-ota"),201);
  assert.equal(picked.version,"102.0.10-ota.102.0.6");
  const installer = await exchange(active.activation_id,device);
  assert.equal((await json(open(installer.challenge,device,"0.0.0-full2"),201)).version,"102.0.10");
  const legacy = await exchange(active.activation_id,device);
  assert.equal((await json(open(legacy.challenge,device),201)).version,release.version);
  const repair = await exchange(active.activation_id,device);
  assert.equal((await json(open(repair.challenge,device,"102.0.10-repair"),201)).version,"102.0.10-repair");
  const scope = await exchange(undefined,pilotDevice,pilot);
  assert.equal((await json(open(scope.challenge,pilotDevice,"102.0.6-ota"),201)).version,"102.0.11-ota.102.0.6");
 });
});

test("a sealed production pilot can become a general release without changing its object", async t => {
 const keys=generateKeyPairSync("ed25519");
 const {admin,adminOrigin,bucket,mf}=await local({publicPort:0,releaseTrust:{
  RELEASE_PUBLIC:keys.publicKey.export({format:"jwk"}).x,RELEASE_KID:kid,RELEASE_AUD:aud,RELEASE_TEST_ONLY:"0"
 }});
 t.after(()=>mf.dispose());
 const call=async(path,method,data,expected)=>{
  const response=await admin.fetch(adminOrigin+"/admin/v1"+path,{method,headers:{
   Origin:adminOrigin,"X-Apology-CSRF":"1","Idempotency-Key":randomUUID(),"Content-Type":"application/json"
  },...(data ? {body:JSON.stringify(data)} : {})});
  const result=await response.json();
  assert.equal(response.status,expected,result.error?.code);
  return result;
 };
 const buyer=await call("/customers","POST",{reference:"promotion","email":null},201);
 const {license}=await call("/licenses","POST",{customer_id:buyer.id,grants:[
  {product,expires_at:null,features:["win.core"],max_devices:1}
 ]},201);
 const archive=Buffer.from("sealed release fixture");
 for (const isTest of [true,false]) {
  const version=isTest?"2.0.2-test":"2.0.2";
  const claims={v:1,aud,product,version,test:isTest,sha256:sha(archive),bytes:archive.length,created_at:now()};
  const manifest=jws(keys.privateKey,kid,"apology-release-v1",claims);
  let release=await call("/releases","POST",{manifest,pilot_license_id:license.id},201);
  const path="/releases/"+release.id;
  await call(path+"/promote","PATCH",{expected_revision:release.revision},409);
  const object=await bucket.put("releases/"+version+"/"+release.sha256+".zip",archive,{storageClass:"Standard"});
  release=await call(path+"/seal","PATCH",{expected_revision:release.revision,etag:object.etag},200);
  release=await call(path,"PATCH",{expected_revision:release.revision,state:"published"},200);
  await call(path+"/promote","PATCH",{expected_revision:release.revision-1},409);
  const promoted=await call(path+"/promote","PATCH",{expected_revision:release.revision},isTest?409:200);
  if (!isTest) {
   assert.deepEqual(promoted,{...release,pilot_license_id:null,revision:release.revision+1});
   await call(path+"/promote","PATCH",{expected_revision:promoted.revision},409);
   const audit=await call("/audit?scope_id="+release.id,"GET",undefined,200);
   assert.ok(audit.items.some(entry=>entry.action==="release.promote"));
  }
 }
 const control=await call("/releases/control","GET",undefined,200);
 assert.equal(control.enabled,0);
});
