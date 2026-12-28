import {readFileSync,writeFileSync,existsSync,mkdirSync} from "node:fs";
import {createPrivateKey,createPublicKey,sign} from "node:crypto";
import {createInterface} from "node:readline/promises";
import {testConfig,p256,b64,proofBytes,verifyJws,pkcs8,sha} from "./keys.mjs";
const stage=process.argv[2]||"local",mode=process.argv[3]||"activate",prod=process.argv[4]||"windows";
if(!["local","staging","prod"].includes(stage)||!["activate","refresh"].includes(mode)||!["windows","android"].includes(prod))throw Error("node scripts/smoke-client.mjs local|staging|prod activate|refresh windows|android");
const tc=testConfig();let conf=stage==="local"?{aud:tc.bindings.AUD,license_origin:"http://127.0.0.1:8787",root_public_key:tc.bindings.ROOT_PUBLIC}:JSON.parse(readFileSync(".deploy/"+stage+"/client-public.json"));
if(stage!=="local"&&!conf.license_origin.startsWith("https://"))throw Error("HTTPS required");
const product=prod==="windows"?"apology.windows":"apology.training.android",provider=prod==="windows"?"windows_software":"android_software";
mkdirSync(".local",{recursive:true});const file=".local/smoke-"+stage+"-"+prod+".json";let state=existsSync(file)?JSON.parse(readFileSync(file)):null;let d=state?{...state,privateKey:createPrivateKey({key:Buffer.from(state.private_pkcs8,"base64url"),format:"der",type:"pkcs8"})}:p256();
async function api(path,data){let response=await fetch(conf.license_origin+"/v1"+path,data?{method:"POST",redirect:"error",headers:{"Content-Type":"application/json"},body:JSON.stringify(data)}:{redirect:"error"});let result=await response.json();if(!response.ok)throw Error(JSON.stringify(result.error??{status:response.status}));return result}
let ks=await api("/keyset"),root=createPublicKey({key:{kty:"OKP",crv:"Ed25519",x:conf.root_public_key},format:"jwk"}),keyset=verifyJws(ks.keyset,root);
if(keyset.aud!==conf.aud)throw Error("Wrong environment");
let request={op:mode,product,build:Number(process.env.APOLOGY_TEST_BUILD||100)};
if(mode==="activate"){const rl=createInterface({input:process.stdin,output:process.stdout});let license_key=(await rl.question("Test sale code (input visible, not stored): ")).trim();rl.close();Object.assign(request,{license_key,provider,device_key:d.raw})}else{if(!state?.activation_id)throw Error("Activate first");request.activation_id=state.activation_id}
if(!state)writeFileSync(file,JSON.stringify({raw:d.raw,thumb:d.thumb,private_pkcs8:pkcs8(d.privateKey),activation_id:null}),{mode:0o600});
let c=await api("/challenges",request);if(c.aud!==conf.aud||c.product!==product||c.device_thumbprint!==d.thumb||c.op!==mode||c.build!==request.build||c.activation_id!==(request.activation_id??null))throw Error("Challenge mismatch");
let proof=b64(sign("sha256",Buffer.from(proofBytes(c)),{key:d.privateKey,dsaEncoding:"ieee-p1363"}));let response=await api("/exchanges",{challenge_id:c.challenge_id,proof});
let head=JSON.parse(Buffer.from(response.decision.split(".")[0],"base64url")),entry=keyset.keys.find(x=>x.kid===head.kid);if(!entry||head.alg!=="Ed25519"||head.typ!=="apology-license-v1")throw Error("Unknown signer");
let payload=verifyJws(response.decision,createPublicKey({key:{kty:"OKP",crv:"Ed25519",x:entry.public_key},format:"jwk"}));if(payload.aud!==conf.aud||payload.product!==product||payload.challenge_id!==c.challenge_id||payload.device_thumbprint!==d.thumb||payload.provider!==provider||payload.keyset_generation!==response.keyset_generation)throw Error("Decision mismatch");
writeFileSync(file,JSON.stringify({raw:d.raw,thumb:d.thumb,private_pkcs8:pkcs8(d.privateKey),activation_id:payload.activation_id}),{mode:0o600});
console.log(JSON.stringify({verified:true,decision:payload.decision,reason:payload.reason,activation_id:payload.activation_id,seq:payload.seq,offline_until:payload.offline_until,features:payload.features},null,2));
