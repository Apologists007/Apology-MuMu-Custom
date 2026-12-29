import {readFileSync,writeFileSync,createWriteStream} from "node:fs";
import {createPrivateKey,createPublicKey,randomBytes} from "node:crypto";
import {ed,rawEd,pkcs8,b64,sha,jws,verifyJws} from "./keys.mjs";
let stage=process.argv[2],mode=process.argv[3];if(!["staging","prod"].includes(stage)||!["renew","rotate","revoke"].includes(mode))throw Error("node scripts/renew-keyset.mjs staging renew|rotate|revoke [kid]");
let dir=".deploy/"+stage,path=dir+"/public.json",config=JSON.parse(readFileSync(path)),root=createPrivateKey(readFileSync(dir+"/OFFLINE-ROOT-PRIVATE.pem")),old=verifyJws(config.vars.KEYSET,createPublicKey(root)),secretPath=dir+"/public-secrets.json",secrets=JSON.parse(readFileSync(secretPath)),t=Math.floor(Date.now()/1000);
if(old.exp<=t)console.warn("Old keyset expired; service was unavailable. Old leases expired.");
let revoked=[...old.revoked_kids],keys=old.keys.filter(k=>k.not_after>t),active=keys.find(k=>k.kid===config.vars.LEASE_KID);
if(mode==="revoke"){let k=process.argv[4];if(!k||!old.keys.some(x=>x.kid===k)||revoked.includes(k))throw Error("Unknown kid");revoked.push(k);keys=keys.filter(x=>x.kid!==k);if(active?.kid===k)active=undefined}
if(mode==="rotate"||!active||active.not_after<t+8*86400){let pair=ed(),kid="lic-"+stage+"-"+(old.generation+1);active={kid,public_key:rawEd(pair.publicKey),not_before:t-60,not_after:t+89*86400};keys.push(active);secrets.LEASE_PRIVATE=pkcs8(pair.privateKey);config.vars.LEASE_KID=kid}
if(keys.length>16||revoked.length>256)throw Error("Keyset capacity reached; requires controlled root migration.");
let p={v:1,aud:old.aud,generation:old.generation+1,iat:t-60,exp:t+89*86400,keys,revoked_kids:revoked};config.vars.KEYSET=jws(root,config.vars.ROOT_KID,"apology-keyset-v1",p);
writeFileSync(path,JSON.stringify(config,null,2)+"\n",{mode:0o600});writeFileSync(secretPath,JSON.stringify(secrets,null,2)+"\n",{mode:0o600});
writeFileSync(dir+"/pin-keyset.sql","UPDATE signing_policy SET generation="+p.generation+",kid='"+config.vars.LEASE_KID+"',keyset_hash='"+b64(sha(config.vars.KEYSET))+"' WHERE id=1 AND generation<"+p.generation+";\n");
let client=JSON.parse(readFileSync(dir+"/client-public.json"));client.keyset=config.vars.KEYSET;writeFileSync(dir+"/client-public.json",JSON.stringify(client,null,2)+"\n");
console.log("Local generation "+p.generation+" prepared. Deploy config/secrets and update D1 signing pin as described in RUNBOOK.md.");
