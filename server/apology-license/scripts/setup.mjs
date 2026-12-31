import {createInterface} from "node:readline/promises";
import {mkdirSync,writeFileSync,existsSync} from "node:fs";
import {execFileSync} from "node:child_process";
import {randomBytes} from "node:crypto";
import {ed,b64,sha,pkcs8,rawEd,makeKeyset} from "./keys.mjs";
const [stage,...answers]=process.argv.slice(2);
if(!["staging","prod"].includes(stage)||![0,4].includes(answers.length)){
 throw Error("Use: npm run setup -- <staging|prod> [database-id workers-subdomain access-issuer access-aud]");
}
const dir=".deploy/"+stage;if(existsSync(dir))throw Error("Environment already exists. Reuse existing keys; do not regenerate.");
const fields=[
 ["D1 database ID (UUID):",/^[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}$/],
 ["Your workers.dev account subdomain (only the part before .workers.dev):",/^[a-z0-9][a-z0-9-]*$/],
 ["Access team URL (https://NAME.cloudflareaccess.com), or pending:",/^(?:pending|https:\/\/[a-z0-9-]+\.cloudflareaccess\.com)$/],
 ["Admin Access Application AUD (if not created yet, enter pending):",/^(?:pending|[0-9a-f]{64})$/],
];
const r=answers.length?null:createInterface({input:process.stdin,output:process.stdout});
try{
 for(const [i,[prompt,check]] of fields.entries()){
  if(!r){if(!check.test(answers[i]))throw Error("Invalid input for "+prompt);continue}
  do{answers[i]=(await r.question(prompt+" ")).trim();if(!check.test(answers[i]))console.log("Invalid input. Try again.")}
  while(!check.test(answers[i]));
 }
}finally{r?.close()}
const [d1,sub,issuer,accessAud]=answers;
if(issuer==="pending"&&accessAud!=="pending")throw Error("Access AUD requires the team URL.");
const name="apology-license-"+stage,adm="apology-admin-"+stage;
console.log("Generate local configuration only. No deploy and no paid resources.");
mkdirSync(".deploy",{recursive:true,mode:0o700});
mkdirSync(dir,{mode:0o700});
if(process.platform==="win32"){
 const sid=execFileSync("whoami.exe",["/user","/fo","csv","/nh"],{encoding:"utf8",windowsHide:true}).match(/,(?:\s*)"(S-1-[\d-]+)"\s*$/)?.[1];
 if(!sid)throw Error("Could not determine the current Windows user's SID. No keys were written.");
 execFileSync("icacls.exe",[dir,"/inheritance:r","/grant:r",`*${sid}:(OI)(CI)F`],{windowsHide:true});
}
let root=ed(),lease=ed(),t=Math.floor(Date.now()/1000),aud="apology.license."+stage,rootKid="root-"+stage+"-01",leaseKid="lic-"+stage+"-01",ks=makeKeyset({aud,root,lease,rootKid,leaseKid,t}),pepper=b64(randomBytes(32)),pepperId="pepper-"+stage+"-01";
const put=(n,v)=>writeFileSync(dir+"/"+n,typeof v==="string"?v:JSON.stringify(v,null,2)+"\n",{flag:"wx",mode:0o600});
let common={compatibility_date:"2025-11-13",workers_dev:true,preview_urls:false,d1_databases:[{binding:"DB",database_name:"apology-"+stage,database_id:d1,migrations_dir:"../../migrations"}]};
let RL=(name,namespace_id,limit)=>({name,namespace_id:String(namespace_id),simple:{limit,period:60}}),offset=stage==="prod"?4100:4200;
let publicConfig={...common,name,main:"../../dist/public.js",vars:{AUD:aud,ROOT_KID:rootKid,ROOT_PUBLIC:rawEd(root.publicKey),LEASE_KID:leaseKid,KEYSET:ks.token,PEPPER_ID:pepperId},ratelimits:[RL("IP_LIMIT",offset+1,30),RL("DEVICE_LIMIT",offset+2,10),RL("KEY_LIMIT",offset+3,6)],triggers:{crons:["*/5 * * * *"]}};
let adminConfig={...common,name:adm,main:"../../dist/admin.js",vars:{AUD:aud,PEPPER_ID:pepperId,ADMIN_ORIGIN:"https://"+adm+"."+sub+".workers.dev",ACCESS_ISSUER:issuer==="pending"?"":issuer,ACCESS_AUD:accessAud==="pending"?"":accessAud,ADMIN_ROLES:"{}"}};
put("public.json",publicConfig);put("admin.json",adminConfig);put("public-secrets.json",{LEASE_PRIVATE:pkcs8(lease.privateKey),PEPPER:pepper});put("admin-secrets.json",{PEPPER:pepper,LICENSE_KEY_ARCHIVE_SECRET:b64(randomBytes(32))});
put("OFFLINE-ROOT-PRIVATE.pem",root.privateKey.export({format:"pem",type:"pkcs8"}));
put("pin-keyset.sql","INSERT INTO signing_policy VALUES(1,"+ks.payload.generation+",'"+leaseKid+"','"+b64(sha(ks.token))+"') ON CONFLICT(id) DO UPDATE SET generation=excluded.generation,kid=excluded.kid,keyset_hash=excluded.keyset_hash;\n");
put("client-public.json",{aud,license_origin:"https://"+name+"."+sub+".workers.dev",root_kid:rootKid,root_public_key:rawEd(root.publicKey),keyset:ks.token});
console.log("Created "+dir+". Keep all private files out of Git. Only client-public.json is for Codex.");
console.log("Follow RUNBOOK.md to deploy. No changes were made in Cloudflare.");
