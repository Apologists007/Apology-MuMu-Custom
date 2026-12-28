import {bytes,unb64,utf8,strictJson,obj,now,fail,type Env} from "./common";
export type Role="viewer"|"support"|"owner";
export type Identity={actor:string;role:Role};
export type Auth=(req:Request,e:Env)=>Promise<Identity>;
const unauth=()=>fail("ADMIN_UNAUTHENTICATED",401,"Authentication required.");
const forbidden=()=>fail("ADMIN_FORBIDDEN",403,"Access denied.");
let cache:{issuer:string;until:number;keys:JsonWebKey[]}|undefined;
export async function accessSubject(req:Request,e:Env){
 try{
  const token=req.headers.get("Cf-Access-Jwt-Assertion");if(!token||token.length>16384)return unauth();
  let u=new URL(e.ACCESS_ISSUER);if(u.protocol!=="https:"||u.origin!==e.ACCESS_ISSUER||!u.hostname.endsWith(".cloudflareaccess.com")||!e.ACCESS_AUD)return unauth();
  let seg=token.split(".");if(seg.length!==3)return unauth();
  let h=obj(strictJson(utf8(unb64(seg[0])))),p=obj(strictJson(utf8(unb64(seg[1]))));if(h.alg!=="RS256"||typeof h.kid!=="string"||h.crit!==undefined||h.jku!==undefined||h.jwk!==undefined)return unauth();
  let t=now(),aud=Array.isArray(p.aud)?p.aud:[p.aud];
  if(p.iss!==e.ACCESS_ISSUER||!aud.includes(e.ACCESS_AUD)||typeof p.sub!=="string"||!p.sub||p.sub.length>256||typeof p.exp!=="number"||p.exp<=t||p.nbf!==undefined&&(typeof p.nbf!=="number"||p.nbf>t))return unauth();
  if(!cache||cache.issuer!==u.origin||cache.until<t||!cache.keys.some(k=>(k as JsonWebKey&{kid?:string}).kid===h.kid)){let r=await fetch(u.origin+"/cdn-cgi/access/certs",{redirect:"manual"});if(!r.ok)return unauth();let data=await r.json<{keys:JsonWebKey[]}>();if(!Array.isArray(data.keys))return unauth();cache={issuer:u.origin,keys:data.keys,until:t+300}}
  let jwk=cache.keys.find(k=>(k as JsonWebKey&{kid?:string}).kid===h.kid&&k.kty==="RSA");if(!jwk)return unauth();let key=await crypto.subtle.importKey("jwk",jwk,{name:"RSASSA-PKCS1-v1_5",hash:"SHA-256"},false,["verify"]);if(!await crypto.subtle.verify("RSASSA-PKCS1-v1_5",key,unb64(seg[2]),bytes(seg[0]+"."+seg[1])))return unauth();return {iss:p.iss as string,sub:p.sub,actor:p.iss+"|"+p.sub}
 }catch{return unauth()}
}
export const authenticate:Auth=async(req,e)=>{let s=await accessSubject(req,e),roles=obj(strictJson(e.ADMIN_ROLES||"{}")),role=Object.hasOwn(roles,s.actor)?roles[s.actor]:null;if(role!=="viewer"&&role!=="support"&&role!=="owner")return forbidden();return {actor:s.actor,role}}
