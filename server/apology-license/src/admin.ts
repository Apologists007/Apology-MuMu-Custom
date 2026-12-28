import {handleAdmin} from "./admin-api";
import assets from "./assets.generated";
import type {Env} from "./common";
export default {fetch(req:Request,e:Env){return handleAdmin(req,e,undefined,assets)}};
