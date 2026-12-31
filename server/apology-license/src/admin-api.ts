import {db,q,first,rows,revision,commit,now,uuid,rand,hash,bytes,unb64,b64,utf8,strictJson,id,int,time,str,exact,obj,product,featureList,codeDigest,checkMethod,readBody,response,errorResponse,fail,invalid,unavailable,PRODUCTS,FEATURES,type Env,type DB,type Obj,type Product} from "./common";
import {authenticate,accessSubject,type Identity,type Auth,type Role} from "./access";
import { prepareRelease, releaseControl, releaseRecord, releaseView, reserved } from "./release-admin";
import { readDaily, sessionDaily, storageCap, type Release } from "./release-common";
import { archiveLicenseKey, openLicenseKey } from "./license-key-archive";
type Customer={id:string;reference:string;email:string|null;state:"active"|"disabled";revision:number};
type Grant={license_id:string;product:Product;state:"active"|"revoked";expires_at:number|null;features:string;max_devices:number;epoch:number};
type License={id:string;customer_id:string;revision:number;created_at:number};
type Activation={id:string;license_id:string;product:Product;device_thumbprint:string;provider:string;state:"active"|"retired";revision:number;created_at:number;last_exchange_at:number};
type Policy={product:Product;min_build:number;revision:number};
const customerFields="id,reference,email,state,revision";
const licenseFields="id,customer_id,revision,created_at";
const activationFields="id,license_id,product,device_thumbprint,provider,state,revision,created_at,last_exchange_at";
const notFound=()=>fail("NOT_FOUND",404,"Not found.");
const conflict=(msg="Resource has changed.")=>fail("CONFLICT",409,msg);
const forbidden=()=>fail("ADMIN_FORBIDDEN",403,"Access denied.");
const rrank:Record<Role,number>={viewer:0,support:1,owner:2};
function requireRole(a:Identity,r:Role){if(rrank[a.role]<rrank[r])forbidden()}
const customer=async(d:DB,i:string)=>await first<Customer>(d,`SELECT ${customerFields} FROM customers WHERE id=?`,i)??notFound();
const getLicense=async(d:DB,i:string)=>await first<License>(d,`SELECT ${licenseFields} FROM licenses WHERE id=?`,i)??notFound();
const getActivation=async(d:DB,i:string)=>await first<Activation>(d,`SELECT ${activationFields} FROM activations WHERE id=?`,i)??notFound();
const getPolicy=async(d:DB,p:Product)=>await first<Policy>(d,"SELECT * FROM product_policy WHERE product=?",p)??notFound();
const grantRows=(d:DB,i:string)=>rows<Grant>(d,"SELECT * FROM grants WHERE license_id=? ORDER BY product",i);
function grantView(g:Grant,customerState:string,t=now()){return {product:g.product,state:g.state,effective_state:g.state==="revoked"?"revoked":customerState==="disabled"?"disabled":g.expires_at!==null&&g.expires_at<=t?"expired":"active",expires_at:g.expires_at,features:JSON.parse(g.features),max_devices:g.max_devices,epoch:g.epoch}}
async function licenseView(d:DB,l:License){let c=await customer(d,l.customer_id);return {...l,customer_reference:c.reference,grants:(await grantRows(d,l.id)).map(g=>grantView(g,c.state))}}
function custView(c:Customer,a:Identity){return {...c,email:a.role==="viewer"?null:c.email}}
function reason(x:unknown):string {
    if (x===undefined) return "No reason provided.";
    const value=str(x,/^[^\x00-\x1f\x7f]{0,240}$/u).trim();
    return value ? str(value,/^[^\x00-\x1f\x7f]{3,240}$/u) : "No reason provided.";
}
function reference(x:unknown){return str(x,/^[A-Za-z0-9_.-]{1,80}$/)}
function email(x:unknown){return x===null?null:str(x,/^[^\x00-\x20\x7f]{1,254}$/)}
function expected(o:Obj,r:number){if(int(o.expected_revision)!==r)conflict()}
function expiry(x:unknown,old?:number|null){if(x===null)return null;let t=time(x);if(t<=now()&&t!==old)invalid();return t}
function grantInput(x:unknown,old?:Grant){let o=exact(x,["product","expires_at","features","max_devices"]),p=product(o.product);return {product:p,expires_at:expiry(o.expires_at,old?.expires_at),features:JSON.stringify(featureList(p,o.features)),max_devices:int(o.max_devices,1,10)}}
function pageParams(url:URL, filterNames:string[], scope:string,
                   position=scope==="audit"||scope.startsWith("downloads:") ? "time" : "id") {
 const params=url.searchParams;
 for (const key of params.keys()) {
  if (![...filterNames,"limit","cursor"].includes(key)||params.getAll(key).length!==1) invalid();
 }
 const rawLimit=params.get("limit")??"25";
 if (!/^[1-9][0-9]*$/.test(rawLimit)) invalid();
 const limit=int(Number(rawLimit),1,100), filters=filterNames.map(key=>params.get(key));
 const f=JSON.stringify([scope,...filters]);
 let pos:string|null=null, at:string|number|null=null;
 if (params.has("cursor")) {
  const cursor=exact(strictJson(utf8(unb64(params.get("cursor")))),["f","id","at"]);
  if (cursor.f!==f) invalid();
  pos=id(cursor.id);
  if (position==="time") at=time(cursor.at);
  else if (position==="reference") at=reference(cursor.at);
  else if (cursor.at!==null) invalid();
 }
 return {limit,filters,pos,at,f};
}
function page<T extends {id:string;at?:string|number}>(items:T[],p:ReturnType<typeof pageParams>){let more=items.length>p.limit,output=items.slice(0,p.limit),last=output.at(-1);return {items:output,next_cursor:more&&last?b64(bytes(JSON.stringify({f:p.f,id:last.id,at:last.at??null}))):null}}

function searchFilter(term:string|null, mode:string|null, columns:string[]) {
 if (mode!==null&&mode!=="exact"&&mode!=="contains") invalid();
 if (term===null||term.trim()==="") return {where:"", args:[]};
 const search=str(term.trim(),/^[^\x00-\x1f\x7f]{1,254}$/u);
 const conditions=columns.map(column=>mode==="exact"
  ? `lower(${column})=lower(?)` : `instr(lower(${column}),lower(?))>0`);
 return {where:conditions.join(" OR "),args:columns.map(()=>search)};
}

async function listCustomers(u:URL,a:Identity,d:DB) {
 const searchable=u.searchParams.has("q")||u.searchParams.has("match");
 const p=pageParams(u,searchable?["reference","q","match"]:["reference"],"customers");
 const filter=p.filters[0]===null?null:reference(p.filters[0]);
 const columns=a.role==="viewer"?["reference","id"]:["reference","id","email"];
 const search=searchFilter(p.filters[1]??null,p.filters[2]??null,columns);
 const result=await rows<Customer>(d,`SELECT ${customerFields} FROM customers
  WHERE (? IS NULL OR reference=?) AND id>? ${search.where?`AND (${search.where})`:""}
  ORDER BY id LIMIT ?`,filter,filter,p.pos??"",...search.args,p.limit+1);
 return page(result.map(c=>custView(c,a)),p);
}

async function listLicenses(u:URL,d:DB) {
 const sort=u.searchParams.get("sort");
 if (sort!==null&&sort!=="newest"&&sort!=="oldest"&&sort!=="customer") invalid();
 const searchable=["q","match","sort"].some(key=>u.searchParams.has(key));
 const p=pageParams(u,searchable?["customer_id","q","match","sort"]:["customer_id"],"licenses",
  sort==="customer"?"reference":sort===null?"id":"time");
 const customerId=p.filters[0]===null?null:id(p.filters[0]);
 const term=p.filters[1]??null, mode=p.filters[2]??null;
 const licenseSearch=searchFilter(term,mode,["l.id","c.reference","c.id"]);
 const activationSearch=searchFilter(term,mode,["a.id","a.device_thumbprint"]);
 const where:string[]=[], args:(string|number|null)[]=[];
 if (customerId!==null) {
  where.push("l.customer_id=?");
  args.push(customerId);
 }
 if (licenseSearch.where) {
  where.push(`(${licenseSearch.where} OR EXISTS (SELECT 1 FROM activations a
   WHERE a.license_id=l.id AND (${activationSearch.where})))`);
  args.push(...licenseSearch.args,...activationSearch.args);
 }
 const order=sort==="customer"?"lower(c.reference)":sort===null?"l.id":"l.created_at";
 const direction=sort==="newest"?"DESC":"ASC", after=sort==="newest"?"<":">";
 if (p.pos!==null) {
  where.push(sort===null?"l.id>?":`(${order}, l.id) ${after} (?, ?)`);
  if (sort!==null) args.push(p.at);
  args.push(p.pos);
 }
 const entries=await rows<License & {customer_reference:string;at?:number|string}>(d,`
  SELECT l.id,l.customer_id,l.revision,l.created_at,c.reference AS customer_reference${sort===null?"":`,${order} AS at`}
  FROM licenses l JOIN customers c ON c.id=l.customer_id
  ${where.length?`WHERE ${where.join(" AND ")}`:""}
  ORDER BY ${order} ${direction}${sort===null?"":`, l.id ${direction}`} LIMIT ?`,...args,p.limit+1);
 const result=page(entries,p);
 if (!result.items.length) return result;

 const ids=result.items.map(license=>license.id);
 const grants=await rows<Grant & {customer_state:string}>(d,`SELECT g.*,c.state AS customer_state
  FROM grants g JOIN licenses l ON l.id=g.license_id JOIN customers c ON c.id=l.customer_id
  WHERE g.license_id IN (${ids.map(()=>"?").join(",")}) ORDER BY g.product`,...ids);
 return {...result,items:result.items.map(({at,...license})=>({...license,
  grants:grants.filter(g=>g.license_id===license.id).map(g=>grantView(g,g.customer_state))}))};
}

async function archivedKey(d:DB,licenseId:string) {
 return await first<{digest:string; ciphertext:string}>(d,`SELECT k.digest,k.ciphertext FROM license_key_archive k
  JOIN licenses l ON l.id=k.license_id AND l.digest=k.digest WHERE k.license_id=?`,licenseId);
}
async function read(req:Request,a:Identity,d:DB,parts:string[],rid:string){let u=new URL(req.url),[res,i,sub]=parts;let data:unknown;
 if(res==="customers"&&parts.length===1)data=await listCustomers(u,a,d);
 else if(res==="customers"&&parts.length===2){if(u.search)invalid();data=custView(await customer(d,id(i)),a)}
 else if(res==="licenses"&&parts.length===1)data=await listLicenses(u,d);
 else if(res==="licenses"&&parts.length===2){
  if(u.search)invalid();const license=await licenseView(d,await getLicense(d,id(i)));
  data={...license,key_available:a.role==="owner"?Boolean(await archivedKey(d,license.id)):null};
 }
 else if(res==="licenses"&&sub==="activations"&&parts.length===3){let l=id(i);await getLicense(d,l);let p=pageParams(u,["product"],"activations:"+l),f=p.filters[0]===null?null:product(p.filters[0]);data=page(await rows<Activation>(d,`SELECT ${activationFields} FROM activations WHERE license_id=? AND (? IS NULL OR product=?) AND (? IS NULL OR id>?) ORDER BY id LIMIT ?`,l,f,f,p.pos,p.pos,p.limit+1),p)}
 else if(res==="policies"&&parts.length===1){if(u.search)invalid();data={items:await rows<Policy>(d,"SELECT * FROM product_policy ORDER BY product")}}
 else if(res==="releases"&&parts.length===1){
  const p=pageParams(u,[],"releases");
  const list=page(await rows<Release>(d,"SELECT * FROM releases WHERE id>? ORDER BY id LIMIT ?",p.pos??"",p.limit+1),p);
  data={...list,items:list.items.map(releaseView)};
 }
 else if(res==="releases"&&i==="control"&&parts.length===2){
  if(u.search)invalid();
  const day=Math.floor(now()/86400);
  data={...await releaseControl(d),can_manage:a.role==="owner",reserved_bytes:await reserved(d),storage_limit:storageCap,day,
   daily_limits:{sessions:sessionDaily,reads:readDaily},
   usage:await first(d,"SELECT sessions,reads,authorized_bytes FROM download_usage WHERE day=?",day)
    ?? {sessions:0,reads:0,authorized_bytes:0}};
 }
 else if(res==="releases"&&sub==="downloads"&&parts.length===3){
  requireRole(a,"owner");
  const release=await releaseRecord(d,i),p=pageParams(u,[],"downloads:"+release.id);
  data=page(await rows<{id:string;at:number}>(d,
   "SELECT id,at,license_id,offset,bytes,deadline,ended_at,outcome FROM download_events WHERE release_id=? AND (at<? OR (at=? AND id<?)) ORDER BY at DESC,id DESC LIMIT ?",
   release.id,p.at??4102444800,p.at,p.pos,p.limit+1),p);
 }
 else if(res==="audit"&&parts.length===1){requireRole(a,"owner");let p=pageParams(u,["scope_id"],"audit"),f=p.filters[0];if(f!==null&&f!=="release-control"&&!PRODUCTS.includes(f as Product))id(f);data=page(await rows<{id:string;at:number}>(d,"SELECT id,at,actor,action,scope_id,reason,request_id FROM admin_audit WHERE (? IS NULL OR scope_id=?) AND (? IS NULL OR at<? OR (at=? AND id<?)) ORDER BY at DESC,id DESC LIMIT ?",f,f,p.at,p.at,p.at,p.pos,p.limit+1),p)}
 else return notFound();
 return response(data,200,rid)
}
import {createDiagnostic,diagnosticHistory,diagnosticsEnabled,getDiagnostic,latestDiagnostic} from "./diagnostics";

export type Mutation={status:number;result:unknown;scope:string;action:string;before:unknown;after:unknown;statements:D1PreparedStatement[];secret:boolean};
async function prepare(d:DB,e:Env,a:Identity,method:string,parts:string[],o:Obj):Promise<Mutation>{
 const [res,i,op,pcode]=parts,t=now();let base={status:200,secret:false,statements:[] as D1PreparedStatement[],before:null as unknown,after:null as unknown};let stmt=base.statements;
 if(res==="diagnostics"){
  if(!diagnosticsEnabled(e))return notFound();
  if(parts.length===1){
   exact(o,["activation_id"]);const activation=id(o.activation_id);
   const outcome=await createDiagnostic(d,activation,uuid());
   return {...base,status:201,scope:activation,action:"diagnostic.request",result:outcome.record,after:outcome.record,statements:[outcome.statement]};
  }
  exact(o,[]);const request=id(i);
  const row=await first<{activation_id:string;state:string}>(d,"SELECT activation_id,state FROM diagnostic_requests WHERE id=?",request);
  if(!row)return notFound();if(!["pending","accepted"].includes(row.state))return conflict();
  const outcome={id:request,state:"cancelled"};
  return {...base,scope:row.activation_id,action:"diagnostic.cancel",result:outcome,after:outcome,statements:[q(d,"UPDATE diagnostic_requests SET state=\u0027cancelled\u0027 WHERE id=?",request)]};
 }
 if(res==="customers"&&parts.length===1&&method==="POST"){requireRole(a,"support");exact(o,["reference","email"]);let c:Customer={id:uuid(),reference:reference(o.reference),email:email(o.email),state:"active",revision:1};stmt.push(q(d,"INSERT INTO customers VALUES(?,?,?,?,?)",c.id,c.reference,c.email,c.state,c.revision));return {...base,status:201,scope:c.id,action:"customer.create",result:c,after:{...c,email:null}}}
 if(res==="customers"&&parts.length===2&&method==="PATCH"){requireRole(a,"support");exact(o,["email","state","expected_revision"]);let c=await customer(d,id(i));expected(o,c.revision);if(o.state!=="active"&&o.state!=="disabled")invalid();if(o.state!==c.state)requireRole(a,"owner");let n:Customer={...c,email:email(o.email),state:o.state,revision:c.revision+1};stmt.push(q(d,"UPDATE customers SET email=?,state=?,revision=? WHERE id=?",n.email,n.state,n.revision,c.id));return {...base,scope:c.id,action:"customer.update",result:n,before:{...c,email:null},after:{...n,email:null}}}
 if(res==="licenses"&&parts.length===1&&method==="POST"){requireRole(a,"owner");exact(o,["customer_id","grants"]);let c=await customer(d,id(o.customer_id));if(c.state!=="active")conflict("Customer disabled.");if(!Array.isArray(o.grants)||o.grants.length<1||o.grants.length>2)invalid();let gs=o.grants.map(v=>grantInput(v));if(new Set(gs.map(g=>g.product)).size!==gs.length)invalid();let l:License={id:uuid(),customer_id:c.id,revision:1,created_at:t},key="AP1-"+rand(24);
 const digest=await codeDigest(e,key);
 stmt.push(q(d,"INSERT INTO licenses VALUES(?,?,?,?,?,?)",l.id,l.customer_id,digest,e.PEPPER_ID,l.revision,l.created_at),
  q(d,"INSERT INTO license_key_archive VALUES(?,?,?)",l.id,digest,await archiveLicenseKey(e,l.id,digest,key)));
 let grants=gs.map(g=>({...g,license_id:l.id,state:"active" as const,epoch:1}));for(let g of grants)stmt.push(q(d,"INSERT INTO grants VALUES(?,?,?,?,?,?,?)",l.id,g.product,g.state,g.expires_at,g.features,g.max_devices,g.epoch));
 let view={...l,grants:grants.sort((x,y)=>x.product.localeCompare(y.product)).map(g=>grantView(g,c.state))};return {...base,status:201,secret:true,scope:l.id,action:"license.create",result:{license:view,license_key:key},after:view}}
 if(res==="licenses"&&parts.length===3&&op==="rotate-key"&&method==="POST"){
  requireRole(a,"owner");exact(o,["expected_revision"]);
  const l=await getLicense(d,id(i));expected(o,l.revision);
  const key="AP1-"+rand(24),view=await licenseView(d,l),next={...view,revision:l.revision+1};
  const digest=await codeDigest(e,key);
  stmt.push(q(d,"UPDATE licenses SET digest=?,pepper_id=?,revision=? WHERE id=?",digest,e.PEPPER_ID,next.revision,l.id),
   q(d,`INSERT INTO license_key_archive VALUES(?,?,?) ON CONFLICT(license_id)
    DO UPDATE SET digest=excluded.digest,ciphertext=excluded.ciphertext`,l.id,digest,await archiveLicenseKey(e,l.id,digest,key)));
  return {...base,secret:true,scope:l.id,action:"license.rotate",result:{license:next,license_key:key},before:view,after:next};
 }
 if(res==="licenses"&&parts.length===3&&op==="reveal-key"&&method==="POST"){
  requireRole(a,"owner");exact(o,[]);
  const l=await getLicense(d,id(i));
  const saved=await archivedKey(d,l.id);
  if(!saved) return fail("LICENSE_KEY_UNAVAILABLE",404,"This key was issued before key storage was enabled. Reissue to store a replacement.");
  const license_key=await openLicenseKey(e,l.id,saved.digest,saved.ciphertext);
  return {...base,secret:true,scope:l.id,action:"license.key.reveal",result:{license_key}};
 }
 if(res==="licenses"&&parts.length===4&&op==="grants"&&method==="PATCH"){requireRole(a,"owner");exact(o,["state","expires_at","features","max_devices","expected_revision"]);let l=await getLicense(d,id(i)),p=product(pcode);expected(o,l.revision);if(o.state!=="active"&&o.state!=="revoked")invalid();let current=await grantRows(d,l.id),old=current.find(g=>g.product===p),g=grantInput({product:p,expires_at:o.expires_at,features:o.features,max_devices:o.max_devices},o.state==="revoked"?old:undefined);
 let n=await first<{n:number}>(d,"SELECT count(*) n FROM activations WHERE license_id=? AND product=? AND state='active'",l.id,p);if(n!.n>g.max_devices)conflict("Reset excess activation slots first.");let next:Grant={...g,license_id:l.id,state:o.state,epoch:(old?.epoch??0)+1};stmt.push(q(d,"INSERT INTO grants VALUES(?,?,?,?,?,?,?) ON CONFLICT(license_id,product) DO UPDATE SET state=excluded.state,expires_at=excluded.expires_at,features=excluded.features,max_devices=excluded.max_devices,epoch=excluded.epoch",l.id,p,next.state,next.expires_at,next.features,next.max_devices,next.epoch),q(d,"UPDATE licenses SET revision=revision+1 WHERE id=?",l.id));let c=await customer(d,l.customer_id),view={...l,revision:l.revision+1,grants:[...current.filter(x=>x.product!==p),next].sort((x,y)=>x.product.localeCompare(y.product)).map(x=>grantView(x,c.state))};return {...base,scope:l.id,action:"grant.update",result:view,before:{...l,grants:current.map(x=>grantView(x,c.state))},after:view}}
 if(res==="activations"&&parts.length===3&&op==="reset"&&method==="POST"){requireRole(a,"support");exact(o,["expected_revision"]);let b=await getActivation(d,id(i));expected(o,b.revision);if(b.state==="retired")conflict("Activation already retired.");let n:Activation={...b,state:"retired",revision:b.revision+1};stmt.push(q(d,"UPDATE activations SET state='retired',revision=revision+1 WHERE id=?",b.id),q(d,"UPDATE grants SET epoch=epoch+1 WHERE license_id=? AND product=?",b.license_id,b.product),q(d,"UPDATE licenses SET revision=revision+1 WHERE id=?",b.license_id));return {...base,scope:b.id,action:"activation.reset",result:n,before:b,after:n}}
 if(res==="policies"&&parts.length===2&&method==="PATCH"){requireRole(a,"owner");exact(o,["min_build","expected_revision"]);let p=product(i),old=await getPolicy(d,p);expected(o,old.revision);let next={...old,min_build:int(o.min_build),revision:old.revision+1};stmt.push(q(d,"UPDATE product_policy SET min_build=?,revision=? WHERE product=?",next.min_build,next.revision,p));return {...base,scope:p,action:"policy.update",result:next,before:old,after:next}}
 return notFound()
}
function minimumRole(method:string,parts:string[]):Role{if(method==="GET")return parts[0]==="audit"?"owner":"viewer";if(parts[0]==="customers"||parts[0]==="activations"||parts[0]==="diagnostics")return "support";return "owner"}
async function mutate(req:Request,e:Env,a:Identity,d:DB,parts:string[],rid:string){
 const {raw,data}=await readBody(req,16384),{reason:suppliedReason,...o}=obj(data),why=reason(suppliedReason),iid=id(req.headers.get("Idempotency-Key")),path=new URL(req.url).pathname,digest=await hash(bytes(raw));requireRole(a,minimumRole(req.method,parts));
 for(let n=0;n<4;n++){
  let rev=await revision(d),old=await first<{method:string;path:string;digest:string;expires_at:number;status:number;response:string|null}>(d,"SELECT method,path,digest,expires_at,status,response FROM admin_idempotency WHERE actor=? AND id=?",a.actor,iid);
  if(old&&old.expires_at>now()){if(old.method!==req.method||old.path!==path||old.digest!==digest)conflict("Idempotency key reused.");if(old.response===null)conflict("Operation already completed. Open the license to view the current key.");return response(JSON.parse(old.response!),old.status,rid)}
  let m=parts[0]==="releases"?await prepareRelease(d,e,req.method,parts,o):await prepare(d,e,a,req.method,parts,o);
  let statements=[...m.statements,q(d,"INSERT INTO admin_audit VALUES(?,?,?,?,?,?,?,?,?)",uuid(),now(),a.actor,m.action,m.scope,why,rid,m.before===null?null:JSON.stringify(m.before),m.after===null?null:JSON.stringify(m.after)),q(d,"DELETE FROM admin_idempotency WHERE actor=? AND id=? AND expires_at<=?",a.actor,iid,now()),q(d,"INSERT INTO admin_idempotency VALUES(?,?,?,?,?,?,?,?)",a.actor,iid,req.method,path,digest,now()+86400,m.status,m.secret?null:JSON.stringify(m.result))];
  try{await commit(d,rev,statements)}catch(err){if(await revision(d)!==rev)continue;let msg=String(err);if(/UNIQUE constraint failed/i.test(msg))return conflict("Unique value already exists.");return unavailable()}
  return response(m.result,m.status,rid)
 }
 return conflict("Concurrent change; retry.")
}
export async function handleAdmin(req:Request,e:Env,auth:Auth=authenticate,assets?:Record<string,{body:string;type:string}>){const rid=uuid();let actor:string|undefined;try{let u=new URL(req.url);if(u.origin!==e.ADMIN_ORIGIN)return forbidden();
 if(u.pathname==="/whoami"&&auth===authenticate){checkMethod(req,["GET"]);if(u.search)invalid();let s=await accessSubject(req,e);return response({iss:s.iss,sub:s.sub},200,rid)}
 const a=await auth(req,e);actor=a.actor;
 if(assets&&Object.hasOwn(assets,u.pathname)){checkMethod(req,["GET"]);const asset=assets[u.pathname];return new Response(asset.body,{headers:{"Content-Type":asset.type,"Cache-Control":"no-store","X-Request-Id":rid,"Content-Security-Policy":"default-src 'self'; script-src 'self'; style-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'self'","X-Content-Type-Options":"nosniff","Referrer-Policy":"no-referrer"}})}
 if(!u.pathname.startsWith("/admin/v1/"))return notFound();const parts=u.pathname.slice(10).split("/");if(parts.some(x=>!x))return notFound();let [r,i,op,pc]=parts;let methods:string[]=[];
 if(r==="diagnostics"&&parts.length===1)methods=["POST"];
 else if(r==="diagnostics"&&(parts.length===2||(i==="device"||i==="history")&&parts.length===3))methods=["GET"];
 else if(r==="diagnostics"&&op==="cancel"&&parts.length===3)methods=["POST"];
 else if(r==="releases"&&parts.length===1)methods=["GET","POST"];
 else if(r==="releases"&&i==="control"&&parts.length===2)methods=["GET","PATCH"];
 else if(r==="releases"&&parts.length===2)methods=["PATCH"];
 else if(r==="releases"&&op==="downloads"&&parts.length===3)methods=["GET"];
 else if(r==="releases"&&(op==="seal"||op==="promote")&&parts.length===3)methods=["PATCH"];
 else if(r==="customers"&&parts.length===1||r==="licenses"&&parts.length===1)methods=["GET","POST"];
 else if(r==="customers"&&parts.length===2)methods=["GET","PATCH"];
 else if(r==="licenses"&&parts.length===2||r==="licenses"&&op==="activations"&&parts.length===3||r==="policies"&&parts.length===1||r==="audit"&&parts.length===1)methods=["GET"];
 else if(r==="licenses"&&(op==="rotate-key"||op==="reveal-key")&&parts.length===3||r==="activations"&&op==="reset"&&parts.length===3)methods=["POST"];
 else if(r==="licenses"&&op==="grants"&&parts.length===4||r==="policies"&&parts.length===2)methods=["PATCH"];
 else return notFound();
 checkMethod(req,methods);let d=db(e);if(req.method==="GET"){if(r==="diagnostics"){requireRole(a,"support");if(i==="history")return await diagnosticHistory(d,e,id(op),u,rid);if(u.search)invalid();return i==="device"?await latestDiagnostic(d,e,id(op),rid):await getDiagnostic(d,e,id(i),rid)}return await read(req,a,d,parts,rid)}if(u.search)invalid();if(req.headers.get("Origin")!==e.ADMIN_ORIGIN||req.headers.get("X-Apology-CSRF")!=="1")return forbidden();return await mutate(req,e,a,d,parts,rid)
 }catch(err){return errorResponse(err,rid)}finally{console.log(JSON.stringify({request_id:rid,actor:actor??"unauthenticated",method:req.method,area:"admin"}))}
}
