import {execFileSync} from "node:child_process";
import {createServer} from "node:http";
import {local} from "./local-env.mjs";
execFileSync(process.execPath,["scripts/build.mjs"],{stdio:"inherit"});
let x=await local({persist:true});
let server=createServer(async(req,res)=>{try{let body=[];for await(let chunk of req)body.push(chunk);let headers=new Headers();for(let [k,v] of Object.entries(req.headers))if(v!==undefined)headers.set(k,Array.isArray(v)?v.join(","):v);let r=await x.admin.fetch(x.adminOrigin+req.url,{method:req.method,headers,...(["GET","HEAD"].includes(req.method)?{}:{body:Buffer.concat(body)})});res.writeHead(r.status,Object.fromEntries(r.headers));res.end(Buffer.from(await r.arrayBuffer()))}catch{res.writeHead(500);res.end("Local proxy error")}});
server.listen(8788,"127.0.0.1",()=>console.log("TEST ONLY: API http://127.0.0.1:8787/v1 | Admin http://127.0.0.1:8788/ (no authentication; loopback only)"));
process.on("SIGINT",async()=>{server.close();await x.mf.dispose();process.exit(0)});
