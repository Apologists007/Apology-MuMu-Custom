import { randomUUID, createPublicKey } from "node:crypto";
import { execFileSync } from "node:child_process";
import { mkdtemp, readFile, rm, stat } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { fileDigest, verifyManifest } from "./release-package.mjs";

const account = process.env.APOLOGY_CF_ACCOUNT;
const bucket = process.env.APOLOGY_R2_BUCKET;
const cfToken = process.env.CLOUDFLARE_API_TOKEN;
const cap = 8_000_000_000;
const diagnosticBucket = bucket === "apology-releases-prod" ? "apology-diagnostics-prod" : null;
if (!/^[a-f0-9]{32}$/.test(account??"") || !/^[a-z0-9][a-z0-9-]{1,61}[a-z0-9]$/.test(bucket??"") || !cfToken)
 throw Error("Set APOLOGY_CF_ACCOUNT, APOLOGY_R2_BUCKET and CLOUDFLARE_API_TOKEN");

async function cf(path, headers={}) {
 const r=await fetch(`https://api.cloudflare.com/client/v4/accounts/${account}/r2/${path}`,{
  headers:{Authorization:"Bearer "+cfToken,...headers},redirect:"error"
 });
 const data=await r.json();
 if (!r.ok || !data.success) throw Error(`R2 API failed (${r.status}, code ${data.errors?.[0]?.code??"unknown"})`);
 return data;
}

async function s3(...args) {
 const raw=execFileSync("aws",["s3api",...args,"--region","auto","--endpoint-url",
  `https://${account}.r2.cloudflarestorage.com`,"--output","json"],{
   encoding:"utf8",stdio:["ignore","pipe","inherit"],maxBuffer:16*1024*1024,
   env:{...process.env,AWS_PAGER:"",AWS_REQUEST_CHECKSUM_CALCULATION:"when_required",AWS_RESPONSE_CHECKSUM_VALIDATION:"when_required"}
  });
 return raw.trim()?JSON.parse(raw):{};
}

async function inventory() {
 let diagnosticBytes = 0;
 for (const jurisdiction of ["default","eu","us"]) {
  const result=await cf("buckets?per_page=3",jurisdiction==="default"?{}:{"cf-r2-jurisdiction":jurisdiction});
  const list=result.result.buckets;
  if (result.result_info?.cursor || (jurisdiction !== "default" ? list.length !== 0 :
    !list.some(row=>row.name===bucket) || list.some(row=>row.name!==bucket && row.name!==diagnosticBucket)))
   throw Error("Account contains an unexpected R2 bucket");
  if (jurisdiction === "default" && diagnosticBucket && list.some(row=>row.name===diagnosticBucket))
   diagnosticBytes = await diagnosticsInventory(diagnosticBucket);
 }
 const [details,managed,custom,listing,multipart] = await Promise.all([
  cf(`buckets/${bucket}`),cf(`buckets/${bucket}/domains/managed`),cf(`buckets/${bucket}/domains/custom`),
  s3("list-objects-v2","--bucket",bucket),s3("list-multipart-uploads","--bucket",bucket,"--no-paginate")
 ]);
 if (details.result.storage_class!=="Standard") throw Error("Release bucket must use Standard storage");
 if (managed.result.enabled!==false || custom.result.domains?.length!==0) throw Error("R2 public access must be disabled");
 if (multipart.IsTruncated || multipart.Uploads?.length) throw Error("Unfinished multipart upload exists");
 const objects=listing.Contents??[];
 if (listing.IsTruncated || objects.some(o=>o.StorageClass!=="STANDARD" || !Number.isSafeInteger(o.Size) || o.Size<0))
  throw Error("Unexpected R2 inventory");
 return {objects,diagnosticBytes,bytes:objects.reduce((sum,o)=>sum+o.Size,diagnosticBytes)};
}

async function diagnosticsInventory(name) {
 const [details,managed,custom] = await Promise.all([
  cf(`buckets/${name}`),cf(`buckets/${name}/domains/managed`),cf(`buckets/${name}/domains/custom`)
 ]);
 if (details.result.storage_class!=="Standard" || managed.result.enabled!==false || custom.result.domains?.length!==0)
  throw Error("Diagnostics storage must be private and use Standard storage");
 let bytes=0,cursor;
 const seen=new Set();
 do {
  const page=await cf(`buckets/${name}/objects?per_page=1000${cursor?"&cursor="+encodeURIComponent(cursor):""}`);
  for(const object of page.result){
   if(!/^reports\/[0-9a-f-]{36}\.json$/.test(object.key) || !Number.isSafeInteger(object.size) || object.size<0 ||
      object.size>65536 || (object.storage_class && object.storage_class!=="Standard"))
    throw Error("Unexpected object in diagnostics storage");
   bytes+=object.size;
  }
  cursor=page.result_info?.cursor;
  if(page.result_info?.is_truncated && !cursor || cursor && seen.has(cursor))
   throw Error("Diagnostics inventory pagination failed");
  if(cursor) seen.add(cursor);
 }while(cursor);
 return bytes;
}

const command=process.argv[2];
if (command==="monitor") {
 const [{bytes,objects,diagnosticBytes},metrics] = await Promise.all([inventory(),cf("metrics")]);
 const start=new Date();
 start.setUTCDate(1);
 start.setUTCHours(0,0,0,0);
 const until=new Date();
 const query=`query($account:string!,$start:Time!,$until:Time!) {
  viewer { accounts(filter:{accountTag:$account}) {
   r2OperationsAdaptiveGroups(limit:200,filter:{datetime_geq:$start,datetime_lt:$until}) {
    dimensions { actionType } sum { requests }
   }
  } }
 }`;
 const r=await fetch("https://api.cloudflare.com/client/v4/graphql",{method:"POST",redirect:"error",
  headers:{Authorization:"Bearer "+cfToken,"Content-Type":"application/json"},
  body:JSON.stringify({query,variables:{account,start:start.toISOString(),until:until.toISOString()}})});
 const analytics=await r.json(),accountData=analytics.data?.viewer?.accounts?.[0];
 if (!r.ok || analytics.errors?.length || !accountData) throw Error("R2 operation analytics unavailable");
 console.log(JSON.stringify({bytes,diagnostic_bytes:diagnosticBytes,object_count:objects.length,storage_cap:cap,account_metrics:metrics.result,
  utc_month_start:start.toISOString(),operations:accountData.r2OperationsAdaptiveGroups},null,2));
 if(bytes>=cap) process.exitCode=2;
} else if (command==="publish") {
 const [, , , manifestPath, archivePath, publicPem, kid, aud] = process.argv;
 const mode = process.argv[8];
 const pilot = mode === "--pilot" ? process.argv[9] : null;
 if ((mode && !["--commercial", "--pilot"].includes(mode)) ||
     (mode === "--pilot" && !/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/.test(pilot ?? "")) ||
     process.argv.length > (pilot ? 10 : mode ? 9 : 8)) throw Error("Invalid release mode or pilot license ID");
 const archive=resolve(archivePath);
 const token=(await readFile(manifestPath,"utf8")).trim();
 const m=verifyManifest(token,createPublicKey(await readFile(publicPem)),kid,aud,!mode);
 if((await stat(archive)).size!==m.bytes || await fileDigest(archive)!==m.sha256) throw Error("Archive integrity check failed");
 const origin = new URL(process.env.APOLOGY_ADMIN_ORIGIN??"");
 const access = process.env.APOLOGY_RELEASE_ACCESS_TOKEN;
 if (origin.protocol!=="https:" || origin.href!==origin.origin+"/" || !access || /[\r\n;]/.test(access))
  throw Error("Set APOLOGY_ADMIN_ORIGIN to HTTPS and APOLOGY_RELEASE_ACCESS_TOKEN to an operator Access token");
 async function admin(path,method="GET",data) {
  const response=await fetch(origin.origin+"/admin/v1"+path,{method,redirect:"error",headers:{
   Cookie:"CF_Authorization="+access,Origin:origin.origin,"Content-Type":"application/json","X-Apology-CSRF":"1",
   "Idempotency-Key":randomUUID()},...(data?{body:JSON.stringify(data)}:{})});
  const body=await response.json();
  if(!response.ok) throw Error(`Admin API failed (${response.status}, ${body.error?.code??"unknown"})`);
  return body;
 }
 const seen=await inventory();
 const key=`releases/${m.version}/${m.sha256}.zip`;
 const existing=seen.objects.find(o=>o.Key===key);
 if(seen.bytes+(existing?0:m.bytes)>cap) throw Error("Physical R2 storage budget exceeded");
 let draft,cursor;
 const reservations=new Map();
 do {
  const page=await admin("/releases?limit=100"+(cursor?"&cursor="+encodeURIComponent(cursor):""));
  for(const release of page.items) {
   if(release.state!=="purged") reservations.set(`releases/${release.version}/${release.sha256}.zip`,release.bytes);
   if(release.version===m.version) draft=release;
  }
  cursor=page.next_cursor;
 } while(cursor);
 if(seen.objects.some(object=>reservations.get(object.Key)!==object.Size))
  throw Error("R2 objects and storage reservations differ. Reconcile before publishing");
 if (!draft) {
  if (existing) throw Error("Object exists without a reservation. Reconcile the bucket first");
  draft=await admin("/releases","POST",{manifest:token,reason:"Reserve storage for signed archive",
   ...(pilot ? {pilot_license_id:pilot} : {})});
 }
 if(draft.sha256!==m.sha256 || draft.bytes!==m.bytes || (draft.pilot_license_id??null)!==pilot || !["draft","published"].includes(draft.state))
  throw Error("Version already registered with different bytes or an incompatible state");
 if(!existing) {
  if(draft.uploaded) throw Error("Sealed object missing. Investigate storage");
  await s3("put-object","--bucket",bucket,"--key",key,"--body",archive,"--storage-class","STANDARD",
   "--if-none-match","*","--content-type","application/zip");
 }
 const scratch=await mkdtemp(join(tmpdir(),"apology-release-verify-"));
 try {
  const local=join(scratch,"readback.zip");
  const object=await s3("get-object","--bucket",bucket,"--key",key,local);
  if(object.ContentLength!==m.bytes || await fileDigest(local)!==m.sha256 || (object.StorageClass&&object.StorageClass!=="STANDARD"))
   throw Error("R2 readback integrity or storage class check failed");
  const etag=object.ETag?.replace(/^"|"$/g,"");
  if(!/^[a-f0-9]{32}$/.test(etag??"")) throw Error("Unexpected R2 ETag");
  if(!draft.uploaded) draft=await admin("/releases/"+draft.id+"/seal","PATCH",{
   etag,expected_revision:draft.revision,reason:"Verified R2 test archive by SHA-256"
  });
  if(draft.state==="draft") draft=await admin("/releases/"+draft.id,"PATCH",{
   state:"published",expected_revision:draft.revision,reason:"Publish verified test release"
  });
  console.log(JSON.stringify(draft,null,2));
 } finally {
  await rm(scratch,{recursive:true,force:true});
 }
} else {
 throw Error("Usage: release-r2.mjs monitor | publish MANIFEST ARCHIVE PUBLIC_PEM KID AUD [--commercial | --pilot LICENSE_ID]");
}
