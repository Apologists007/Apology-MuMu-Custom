import {createPrivateKey,createPublicKey,generateKeyPairSync,createECDH,sign,verify,createHash,randomBytes} from "node:crypto";
export const b64=b=>Buffer.from(b).toString("base64url");
export const sha=b=>createHash("sha256").update(b).digest();
export function fixedEd(seed){let priv=createPrivateKey({key:Buffer.concat([Buffer.from("302e020100300506032b657004220420","hex"),seed]),format:"der",type:"pkcs8"});return {privateKey:priv,publicKey:createPublicKey(priv)}}
export const ed=()=>generateKeyPairSync("ed25519");
export function fixedP256(i){let d=Buffer.alloc(32);d.writeUInt32BE(i,28);let ecdh=createECDH("prime256v1");ecdh.setPrivateKey(d);let raw=ecdh.getPublicKey();let priv=createPrivateKey({key:{kty:"EC",crv:"P-256",x:b64(raw.subarray(1,33)),y:b64(raw.subarray(33)),d:b64(d)},format:"jwk"});return {privateKey:priv,publicKey:createPublicKey(priv),raw:b64(raw),thumb:b64(sha(raw))}}
export function p256(){let p=generateKeyPairSync("ec",{namedCurve:"prime256v1"}),k=p.publicKey.export({format:"jwk"}),raw=Buffer.concat([Buffer.from([4]),Buffer.from(k.x,"base64url"),Buffer.from(k.y,"base64url")]);return {...p,raw:b64(raw),thumb:b64(sha(raw))}}
export const rawEd=k=>k.export({format:"jwk"}).x;
export const pkcs8=k=>b64(k.export({type:"pkcs8",format:"der"}));
export function jws(key,kid,typ,payload){let msg=b64(JSON.stringify({alg:"Ed25519",typ,kid}))+"."+b64(JSON.stringify(payload));return msg+"."+b64(sign(null,Buffer.from(msg),key))}
export function verifyJws(token,pub){let [a,b,c]=token.split(".");if(!verify(null,Buffer.from(a+"."+b),pub,Buffer.from(c,"base64url")))throw Error("Bad signature");return JSON.parse(Buffer.from(b,"base64url"))}
export function makeKeyset({aud,root,lease,rootKid,leaseKid,t,generation=1,extra=[],revoked=[]}){let payload={v:1,aud,generation,iat:t-60,exp:t+89*86400,keys:[{kid:leaseKid,public_key:rawEd(lease.publicKey),not_before:t-60,not_after:t+89*86400},...extra],revoked_kids:revoked};return {payload,token:jws(root.privateKey,rootKid,"apology-keyset-v1",payload)}}
export const proofBytes=(c)=>["APOLOGY-DEVICE-PROOF-V1",c.aud,c.op,c.product,String(c.build),c.challenge_id,c.nonce,c.device_thumbprint,c.activation_id??"-",String(c.expires_at)].join("\n");
export function testConfig(t=Math.floor(Date.now()/1000)){let root=fixedEd(sha("APOLOGY TEST ONLY ROOT")),lease=fixedEd(sha("APOLOGY TEST ONLY LEASE")),aud="apology.license.test",rootKid="root-test-01",leaseKid="lic-test-01";let ks=makeKeyset({aud,root,lease,rootKid,leaseKid,t});return {root,lease,ks,bindings:{AUD:aud,ROOT_KID:rootKid,ROOT_PUBLIC:rawEd(root.publicKey),LEASE_KID:leaseKid,LEASE_PRIVATE:pkcs8(lease.privateKey),KEYSET:ks.token,PEPPER_ID:"pepper-test",PEPPER:b64(sha("APOLOGY TEST ONLY PEPPER"))}}}
