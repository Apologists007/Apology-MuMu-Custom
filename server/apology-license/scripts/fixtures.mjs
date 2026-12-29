import {mkdirSync,writeFileSync} from "node:fs";
import {sign,verify} from "node:crypto";
import {b64,sha,rawEd,testConfig,fixedP256,jws,proofBytes,verifyJws} from "./keys.mjs";
const t=1810000000,{root,lease,ks,bindings}=testConfig(t),dir="fixtures/v1";
mkdirSync(dir,{recursive:true});
let devices={};
for(let [label,product,provider,i] of [["windows","apology.windows","windows_tpm",1],["android","apology.training.android","android_software",2]]){
 let d=fixedP256(i),c={challenge_id:"c1ad5e82-dc29-40fc-9378-1ef26eb11c5"+i,nonce:b64(sha("test nonce "+label)),aud:bindings.AUD,op:"activate",product,build:100,device_thumbprint:d.thumb,activation_id:null,expires_at:t+120},msg=Buffer.from(proofBytes(c));let der=sign("sha256",msg,d.privateKey),sig=sign("sha256",msg,{key:d.privateKey,dsaEncoding:"ieee-p1363"});
 // Convert the DER signature so these bytes describe exactly the same ECDSA signature.
 let pos=2; if(der[0]!==48||der[1]!==der.length-2)throw Error("DER");
 function readInt(){if(der[pos++]!==2)throw Error("DER");let n=der[pos++],val=der.subarray(pos,pos+n);pos+=n;if(val.length===33&&val[0]===0)val=val.subarray(1);return Buffer.concat([Buffer.alloc(32-val.length),val])}
 sig=Buffer.concat([readInt(),readInt()]);if(!verify("sha256",msg,{key:d.publicKey,dsaEncoding:"ieee-p1363"},sig))throw Error("P1363");
 let p={v:1,aud:bindings.AUD,decision:"allow",reason:null,product,challenge_id:c.challenge_id,license_id:"4b3b2f8c-b7d0-4022-9e9d-1051c18d2d90",activation_id:"86d0c2ef-8ec7-47ac-ac49-2038f69ac71"+i,device_thumbprint:d.thumb,provider,seq:1,epoch:1,issued_at:t,refresh_after:t+(label==="windows"?172800:43200),offline_until:t+(label==="windows"?604800:172800),license_expires_at:null,min_build:100,features:label==="windows"?["win.capture","win.core"]:["training.arena"],keyset_generation:1};
 let allow=jws(lease.privateKey,bindings.LEASE_KID,"apology-license-v1",p);
 let denyP={...p,seq:2,epoch:2,issued_at:t+30,decision:"deny",reason:"LICENSE_REVOKED",refresh_after:t+30,offline_until:t+30,features:[]};
 let deny=jws(lease.privateKey,bindings.LEASE_KID,"apology-license-v1",denyP);
 devices[label]={device_key:d.raw,device_thumbprint:d.thumb,challenge:c,proof_transcript:utf8(msg),proof_transcript_hex:msg.toString("hex"),proof_der:b64(der),proof_p1363:b64(sig),activate_request:{op:"activate",product,build:100,device_key:d.raw,provider,license_key:"AP1-"+b64(Buffer.alloc(24,17))},exchange_request:{challenge_id:c.challenge_id,proof:b64(sig)},allow_payload:p,allow_response:{decision:allow,keyset_generation:1},deny_payload:denyP,deny_response:{decision:deny,keyset_generation:1}};
 verifyJws(allow,lease.publicKey);verifyJws(deny,lease.publicKey)
}
function utf8(b){return b.toString("utf8")}
let fixture={warning:"PUBLIC TEST KEYS ONLY. NEVER TRUST IN PRODUCTION. Evaluate vectors at fixed_time.",fixed_time:t,root_kid:bindings.ROOT_KID,root_public_key:bindings.ROOT_PUBLIC,lease_kid:bindings.LEASE_KID,lease_public_key:rawEd(lease.publicKey),keyset_payload:ks.payload,keyset_response:{keyset:ks.token},devices};
writeFileSync(dir+"/vectors.json",JSON.stringify(fixture,null,2)+"\n");console.log("Generated",dir);
