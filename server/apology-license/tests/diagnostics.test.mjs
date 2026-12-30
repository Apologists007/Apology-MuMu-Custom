import assert from "node:assert/strict";
import {createHash,generateKeyPairSync,randomUUID,sign} from "node:crypto";
import test from "node:test";
import {local} from "../scripts/local-env.mjs";

const product = "apology.windows";
const digest = value => createHash("sha256").update(value).digest("base64url");
const proof = (device,fields) => sign("sha256",Buffer.from(fields.join("\n")),
 {key:device.privateKey,dsaEncoding:"ieee-p1363"}).toString("base64url");
const device = () => generateKeyPairSync("ec",{namedCurve:"prime256v1"});

test("diagnostic request requires the selected activation, consent and a bounded report",async t=>{
 const env=await local({publicPort:0,diagnostics:true,publicLimits:1000,deviceLimits:1000});
 t.after(()=>env.mf.dispose());
 const {admin,adminOrigin,database,public:license,tc}=env;
 const call=(worker,url,method,data,headers={})=>worker.fetch(url,{
  method,headers:{"Content-Type":"application/json",...headers},...(data===undefined?{}:{body:JSON.stringify(data)})
 });
 const adm=(path,method="GET",data)=>call(admin,adminOrigin+"/admin/v1"+path,method,data,
  {Origin:adminOrigin,"X-Apology-CSRF":"1","Idempotency-Key":randomUUID()});
 const api=(path,data)=>call(license,"http://localhost/v1/"+path,"POST",data);
 async function json(result,expected) {
  const r=await result;
  const body=await r.json();
  assert.equal(r.status,expected,JSON.stringify(body));
  return body;
 }
 const cust=await json(adm("/customers","POST",{reference:"diagnostic-fixture",email:null}),201);
 const issued=await json(adm("/licenses","POST",{customer_id:cust.id,grants:[{
  product,expires_at:null,features:["win.core"],max_devices:2}]}),201);
 async function exchange(key,activation) {
  const jwk=key.publicKey.export({format:"jwk"});
  const raw=Buffer.concat([Buffer.from([4]),Buffer.from(jwk.x,"base64url"),Buffer.from(jwk.y,"base64url")]).toString("base64url");
  const c=await json(api("challenges",activation?{op:"refresh",product,build:1,activation_id:activation}:
   {op:"activate",product,build:1,provider:"windows_software",device_key:raw,license_key:issued.license_key}),201);
  const sig=proof(key,["APOLOGY-DEVICE-PROOF-V1",c.aud,c.op,c.product,c.build,c.challenge_id,c.nonce,c.device_thumbprint,c.activation_id??"-",c.expires_at]);
  const result=await json(api("exchanges",{challenge_id:c.challenge_id,proof:sig}),200);
  const decision=JSON.parse(Buffer.from(result.decision.split(".")[1],"base64url"));
  return {id:decision.activation_id,challenge:c.challenge_id};
 }
 const a=device(), b=device();
 const activation=await exchange(a), other=await exchange(b);
 const start=()=>adm("/diagnostics","POST",{reason:"Mouse input fixture",activation_id:activation.id});
 const request=await json(start(),201);
 await json(start(),409);
 const action=(key,active,op,id=null,report=null)=>api("diagnostics/"+op,{
  challenge_id:active.challenge,request_id:id,report,
  proof:proof(key,["APOLOGY-DIAGNOSTICS-V1",tc.bindings.AUD,active.challenge,op,id??"-",report===null?"-":digest(JSON.stringify(report))])
 });
 const report={schema:"apology-diagnostics/1",version:"102.0.8",installation:"ready",guest:"connected",phases:[
  {app:"training",held:4,guest_down:1,dispatch_touch:4,qt_down:1,qt_up:1,guest_access:"ok",viewport:"inside",overlay:"clear"}]};
 assert.equal((await json(action(a,activation,"pending"),200)).request.id,request.id);
 assert.equal((await json(action(b,other,"pending"),200)).request,null);
 await json(action(b,other,"accept",request.id),404);
 await json(action(b,activation,"accept",request.id),403);
 await json(action(a,activation,"upload",request.id,report),409);
 await json(action(a,activation,"accept",request.id),200);
 await json(action(a,activation,"upload",request.id,{...report,license_key:"forbidden"}),400);
 await json(action(a,activation,"upload",request.id,report),200);
 await json(action(a,activation,"upload",request.id,report),200);
 await json(action(a,activation,"upload",request.id,{...report,version:"102.0.9"}),409);
 assert.deepEqual((await json(adm("/diagnostics/"+request.id),200)).report,report);
 assert.equal((await json(adm("/diagnostics/device/"+activation.id),200)).id,request.id);
 const bucket=await env.mf.getR2Bucket("DIAGNOSTIC_REPORTS","public");
 assert.equal((await bucket.list()).objects.length,1);
 await database.prepare("UPDATE diagnostic_requests SET uploaded_at=unixepoch()-604801 WHERE id=?").bind(request.id).run();
 assert.equal((await json(adm("/diagnostics/"+request.id),200)).report,null);
 const declined=await json(start(),201);
 await json(action(a,activation,"decline",declined.id),200);
 await json(action(a,activation,"upload",declined.id,report),409);
 const cancelled=await json(start(),201);
 await json(adm("/diagnostics/"+cancelled.id+"/cancel","POST",{reason:"Closed fixture"}),200);
 await json(action(a,activation,"accept",cancelled.id),409);
 const history="/diagnostics/history/"+activation.id;
 const previous=await json(adm(history),200);
 assert.deepEqual(new Set(previous.items.map(item=>item.state)),new Set(["uploaded","cancelled","declined"]));
 assert.equal(previous.items.find(item=>item.id===request.id).has_report,false);
 assert.deepEqual((await json(adm("/diagnostics/history/"+other.id),200)).items,[]);
 const timestamp=Math.floor(Date.now()/1000)-60;
 await database.batch(Array.from({length:20},()=>database.prepare(
  "INSERT INTO diagnostic_requests(id,activation_id,state,created_at,expires_at) VALUES(?,?,'cancelled',?,?)"
 ).bind(randomUUID(),activation.id,timestamp,timestamp+1)));
 const page=await json(adm(history),200);
 assert.equal(page.items.length,20);
 const tail=await json(adm(history+"?cursor="+encodeURIComponent(page.next_cursor)),200);
 assert.equal(tail.items.length,3);
 assert.equal(new Set([...page.items,...tail.items].map(item=>item.id)).size,23);
 await json(adm(history+"?cursor=invalid"),400);
 const stale=await exchange(a,activation.id);
 assert.equal(stale.id,activation.id);
 await json(action(a,activation,"pending"),403);
});
