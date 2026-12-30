import {handleAdmin} from "./admin-api";
import assets from "./assets.generated";
import {fail,type Env} from "./common";
export default {fetch(req:Request,e:Env){return handleAdmin(req,e,async()=>{if(e.AUD!=="apology.license.test"||!["http://localhost","http://127.0.0.1"].some(x=>e.ADMIN_ORIGIN.startsWith(x+":")))fail("ADMIN_FORBIDDEN",403,"Local test only.");return {actor:"local-test-owner",role:"owner"}},assets)}};
