export const PRODUCTS = ["apology.windows","apology.training.android"] as const;
export type Product = typeof PRODUCTS[number];
export const FEATURES: Record<Product,string[]> = {"apology.windows":["win.capture","win.core","win.frame_generation","win.performance","win.reshade_extras","win.sounds","win.training_desktop"],"apology.training.android":["training.arena"]};
export type Env = {LICENSE_KEY_ARCHIVE_SECRET?:string; DIAGNOSTICS_ENABLED?:string; DIAGNOSTIC_REPORTS?:R2Bucket; RELEASE_PUBLIC?:string; RELEASE_KID?:string; RELEASE_AUD?:string; RELEASE_TEST_ONLY?:string; DB:D1Database; AUD:string; ROOT_KID:string; ROOT_PUBLIC:string; KEYSET:string; LEASE_KID:string; LEASE_PRIVATE:string; PEPPER_ID:string; PEPPER:string; OLD_PEPPERS?:string; IP_LIMIT:RateLimit; DEVICE_LIMIT:RateLimit; KEY_LIMIT:RateLimit; ADMIN_ORIGIN:string; ACCESS_ISSUER:string; ACCESS_AUD:string; ADMIN_ROLES:string};
export type RateLimit={limit(x:{key:string}):Promise<{success:boolean}>};
export type Obj=Record<string,unknown>;
export class ApiError extends Error {constructor(public code:string,public status:number,message:string,public extra:Obj={},public headers:Record<string,string>={}){super(message)}}
export function fail(code="INVALID_REQUEST",status=400,message="Invalid request.",extra:Obj={},headers:Record<string,string>={}):never{throw new ApiError(code,status,message,extra,headers)}
export function invalid():never{return fail()}
export function unavailable():never{return fail("SERVICE_UNAVAILABLE",503,"Service temporarily unavailable.",{},{"Retry-After":"60"})}
export const now=()=>Math.floor(Date.now()/1000);
export const uuid=()=>crypto.randomUUID();
export const bytes=(s:string)=>new TextEncoder().encode(s);
export const utf8=(b:Uint8Array)=>new TextDecoder("utf-8",{fatal:true,ignoreBOM:true}).decode(b);
export const b64=(b:Uint8Array)=>btoa(String.fromCharCode(...b)).replace(/\+/g,"-").replace(/\//g,"_").replace(/=+$/,"");
export function unb64(s:unknown,len?:number):Uint8Array<ArrayBuffer>{if(typeof s!=="string"||! /^[A-Za-z0-9_-]+$/.test(s)||s.length>100000)invalid();let a:Uint8Array<ArrayBuffer>;try{a=Uint8Array.from(atob(s.replace(/-/g,"+").replace(/_/g,"/")),x=>x.charCodeAt(0))}catch{invalid()}if(b64(a)!==s||(len!==undefined&&a.length!==len))invalid();return a}
export const rand=(n:number)=>b64(crypto.getRandomValues(new Uint8Array(n)));
export const hash=async (data:BufferSource)=>b64(new Uint8Array(await crypto.subtle.digest("SHA-256",data)));
export async function hmac(secret:string,value:string){let k=await crypto.subtle.importKey("raw",unb64(secret,32),{name:"HMAC",hash:"SHA-256"},false,["sign"]);return b64(new Uint8Array(await crypto.subtle.sign("HMAC",k,bytes(value))))}
export function obj(x:unknown):Obj{if(!x||typeof x!=="object"||Array.isArray(x))invalid();return x as Obj}
export function exact(x:unknown,keys:string[]):Obj{let a=obj(x);if(Object.keys(a).length!==keys.length||keys.some(k=>!Object.hasOwn(a,k)))invalid();return a}
export function str(x:unknown,re:RegExp):string{if(typeof x!=="string"||!re.test(x))invalid();return x}
export const id=(x:unknown)=>str(x,/^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/);
export const kid=(x:unknown)=>str(x,/^[a-z0-9_-]{1,32}$/);
export function int(x:unknown,min=1,max=2147483647):number{if(typeof x!=="number"||!Number.isInteger(x)||x<min||x>max)invalid();return x}
export const time=(x:unknown)=>int(x,0,4102444800);
export function product(x:unknown):Product{if(!PRODUCTS.includes(x as Product))invalid();return x as Product}
export function provider(p:Product,x:unknown):string{const types=p===PRODUCTS[0]?["windows_tpm","windows_software"]:["android_keystore","android_software"];if(!types.includes(x as string))invalid();return x as string}
export function featureList(p:Product,x:unknown):string[]{if(!Array.isArray(x)||!x.length||x.length>FEATURES[p].length||x.some((v,i)=>typeof v!=="string"||!FEATURES[p].includes(v)||(i>0&&v<=x[i-1])))invalid();return x as string[]}
export function licenseKey(x:unknown){if(typeof x!=="string"||!x.startsWith("AP1-"))invalid();unb64(x.slice(4),24);return x}
// JSON.parse alone loses duplicate member names. This bounded recursive scanner checks decoded keys and numbers, then uses native JSON.parse.
export function strictJson(s:string):unknown {
 let i=0;const ws=()=>{while(i<s.length&&/[ \t\r\n]/.test(s[i]))i++};
 function string():string{if(s[i++]!=='"')invalid();let start=i-1;while(i<s.length){const c=s[i++];if(c==='"'){try{return JSON.parse(s.slice(start,i)) as string}catch{invalid()}}if(c==="\\")i++;else if(c.charCodeAt(0)<32)invalid()}return invalid()}
 function value(d:number){if(d>32)invalid();ws();let c=s[i];if(c==="{"){i++;ws();let keys=new Set<string>();if(s[i]==="}"){i++;return}while(true){ws();let k=string();if(keys.has(k))invalid();keys.add(k);ws();if(s[i++]!==":")invalid();value(d+1);ws();let t=s[i++];if(t==="}")return;if(t!==",")invalid()}}else if(c==="["){i++;ws();if(s[i]==="]"){i++;return}while(true){value(d+1);ws();let t=s[i++];if(t==="]")return;if(t!==",")invalid()}}else if(c==='"'){string()}else{let m=/^(?:true|false|null|-?(?:0|[1-9][0-9]*)(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?)/.exec(s.slice(i));if(!m)invalid();if(/^-?\d/.test(m[0])&&(!/^-?(?:0|[1-9][0-9]*)$/.test(m[0])||!Number.isSafeInteger(Number(m[0]))))invalid();i+=m[0].length}}
 value(0);ws();if(i!==s.length)invalid();try{return JSON.parse(s)}catch{return invalid()}
}
export async function readBody(req:Request,limit:number){if(!/^application\/json(?:\s*;\s*charset=utf-8)?$/i.test(req.headers.get("content-type")||""))fail("UNSUPPORTED_MEDIA_TYPE",415,"Expected application/json.");let declared=req.headers.get("content-length");if(declared&&Number(declared)>limit)fail("BODY_TOO_LARGE",413,"Request too large.");const reader=req.body?.getReader();if(!reader)invalid();let parts:Uint8Array[]=[],n=0;while(true){let r=await reader.read();if(r.done)break;n+=r.value.length;if(n>limit){await reader.cancel();fail("BODY_TOO_LARGE",413,"Request too large.")}parts.push(r.value)}let a=new Uint8Array(n),p=0;for(let chunk of parts){a.set(chunk,p);p+=chunk.length}let raw:string;try{raw=utf8(a)}catch{invalid()}return {raw,data:strictJson(raw)}}
export function response(data:unknown,status:number,rid:string,extra:HeadersInit={}):Response{let h=new Headers(extra);h.set("Content-Type","application/json; charset=utf-8");h.set("X-Request-Id",rid);if(!h.has("Cache-Control"))h.set("Cache-Control","no-store");h.set("X-Content-Type-Options","nosniff");return new Response(JSON.stringify(data),{status,headers:h})}
export function errorResponse(e:unknown,rid:string){let err=e instanceof ApiError?e:new ApiError("SERVICE_UNAVAILABLE",503,"Service temporarily unavailable.",{},{"Retry-After":"60"});console.log(JSON.stringify({request_id:rid,code:err.code,status:err.status}));return response({error:{code:err.code,message:err.message,request_id:rid,retry_after:err.headers["Retry-After"]?Number(err.headers["Retry-After"]):null,...err.extra}},err.status,rid,err.headers)}
export function checkMethod(req:Request,methods:string[]){if(!methods.includes(req.method))fail("METHOD_NOT_ALLOWED",405,"Method not allowed.",{},{"Allow":methods.join(", ")});if(req.method==="GET"&&req.body!==null)invalid()}
export async function limit(r:RateLimit,key:string){if(!r)unavailable();if(!(await r.limit({key})).success)fail("RATE_LIMITED",429,"Try again later.",{},{"Retry-After":"60"})}
export type DB=D1DatabaseSession;
export const db=(e:Env)=>e.DB.withSession("first-primary");
export const q=(d:DB,sql:string,...args:unknown[])=>d.prepare(sql).bind(...args);
export const first=<T>(d:DB,sql:string,...args:unknown[])=>q(d,sql,...args).first<T>();
export async function rows<T>(d:DB,sql:string,...args:unknown[]){return (await q(d,sql,...args).all<T>()).results}
export async function revision(d:DB){return (await first<{revision:number}>(d,"SELECT revision FROM state_clock WHERE id=1"))!.revision}
export async function commit(d:DB,rev:number,statements:D1PreparedStatement[],challenge?:string){let guard=challenge?q(d,"UPDATE state_clock SET revision=CASE WHEN revision=? AND EXISTS(SELECT 1 FROM challenges WHERE id=? AND proof_hash IS NULL AND expires_at>unixepoch()) THEN revision+1 ELSE -1 END WHERE id=1",rev,challenge):q(d,"UPDATE state_clock SET revision=CASE WHEN revision=? THEN revision+1 ELSE -1 END WHERE id=1",rev);await d.batch([guard,...statements])}
export async function peppers(e:Env):Promise<Record<string,string>>{let a:Record<string,string>=Object.create(null);if(e.OLD_PEPPERS){for(let [k,v] of Object.entries(obj(strictJson(e.OLD_PEPPERS)))){kid(k);unb64(v,32);a[k]=v as string}}kid(e.PEPPER_ID);unb64(e.PEPPER,32);a[e.PEPPER_ID]=e.PEPPER;return a}
export async function codeDigest(e:Env,key:string){return hmac(e.PEPPER,"apology-code-v1:"+key)}
