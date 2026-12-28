import json, pathlib
P=pathlib.Path('.')
def obj(props,optional=()):
 return {"type":"object","additionalProperties":False,"properties":props,"required":[k for k in props if k not in optional]}
def s(pattern=None,**kw): return {"type":"string",**({"pattern":pattern} if pattern else {}),**kw}
def enum(*vals):return {"enum":list(vals)}
def integer(lo=1,hi=2147483647):return {"type":"integer","minimum":lo,"maximum":hi}
def nullable(x):return {"anyOf":[x,{"type":"null"}]}
def arr(x,mi=0,ma=None):return {"type":"array","items":x,"minItems":mi,**({"maxItems":ma} if ma else {})}
Id=s(r"^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$")
T=integer(0,4102444800)
B32=s(r"^[A-Za-z0-9_-]{43}$")
Kid=s(r"^[a-z0-9_-]{1,32}$")
Product=enum("apology.windows","apology.training.android")
Provider=enum("windows_tpm","windows_software","android_keystore","android_software")
Aud=enum("apology.license.prod","apology.license.staging","apology.license.test")
Features={**arr(s("^[a-z][a-z0-9_.]{0,63}$")),"uniqueItems":True}
JWS=s(r"^[A-Za-z0-9_-]+\.[A-Za-z0-9_-]+\.[A-Za-z0-9_-]+$")
LicenseKey=s(r"^AP1-[A-Za-z0-9_-]{32}$")
Ref=s(r"^[A-Za-z0-9_.-]{1,80}$")
Email=nullable(s(minLength=1,maxLength=254))
Reason=s(minLength=3,maxLength=240)
GrantInput=obj({"product":Product,"expires_at":nullable(T),"features":Features,"max_devices":integer(1,10)})
Grant=obj({**GrantInput["properties"],"state":enum("active","revoked"),"effective_state":enum("active","revoked","disabled","expired"),"epoch":integer()})
Customer=obj({"id":Id,"reference":Ref,"email":Email,"state":enum("active","disabled"),"revision":integer()})
License=obj({"id":Id,"customer_id":Id,"revision":integer(),"grants":arr(Grant,1,2),"created_at":T})
Activation=obj({"id":Id,"license_id":Id,"product":Product,"device_thumbprint":B32,"provider":Provider,"state":enum("active","retired"),"revision":integer(),"created_at":T,"last_exchange_at":T})
Policy=obj({"product":Product,"min_build":integer(),"revision":integer()})
Audit=obj({"id":Id,"at":T,"actor":s(),"action":s(),"scope_id":s(),"reason":Reason,"request_id":Id})
page=lambda x:obj({"items":arr(x,0,100),"next_cursor":nullable(s())})
Decision=obj({"v":{"const":1},"aud":Aud,"decision":enum("allow","deny"),"reason":nullable(enum("LICENSE_REVOKED","LICENSE_EXPIRED","CUSTOMER_DISABLED","ACTIVATION_RESET","UPDATE_REQUIRED")),"product":Product,"challenge_id":Id,"license_id":Id,"activation_id":Id,"device_thumbprint":B32,"provider":Provider,"seq":integer(),"epoch":integer(),"issued_at":T,"refresh_after":T,"offline_until":T,"license_expires_at":nullable(T),"min_build":integer(),"features":Features,"keyset_generation":integer()})
Decision["allOf"]=[{"if":{"properties":{"decision":{"const":"allow"}}},"then":{"properties":{"reason":{"type":"null"},"features":{"minItems":1}}},"else":{"properties":{"reason":{"type":"string"},"features":{"maxItems":0}}}}]
Keyset=obj({"v":{"const":1},"aud":Aud,"generation":integer(),"iat":T,"exp":T,"keys":arr(obj({"kid":Kid,"public_key":B32,"not_before":T,"not_after":T}),0,16),"revoked_kids":{**arr(Kid,0,256),"uniqueItems":True}})
for name,schema in (("decision",Decision),("keyset",Keyset)):
 (P/"schemas"/(name+".schema.json")).write_text(json.dumps({"$schema":"https://json-schema.org/draft/2020-12/schema",**schema},indent=2)+"\n")
Error=obj({"error":obj({"code":s(),"message":s(maxLength=160),"request_id":Id,"retry_after":nullable(integer(0)),"min_build":integer()},["min_build"])})
paths={}
def add(path,method,output,input=None,status=200,role=None,filters=()):
 params=[{"name":v,"in":"path","required":True,"schema":Product if v=="product" else Id} for v in ("id","product") if "{"+v+"}" in path]
 for f in filters:params.append({"name":f,"in":"query","schema":integer(1,100) if f=="limit" else Product if f=="product" else s()})
 if role and input:params.extend([{"name":"Idempotency-Key","in":"header","required":True,"schema":Id},{"name":"X-Apology-CSRF","in":"header","required":True,"schema":{"const":"1"}},{"name":"Origin","in":"header","required":True,"schema":s()}])
 operation={"operationId":method+"_"+path.replace("/","_").replace("{","").replace("}",""),"parameters":params,"responses":{str(status):{"description":"Success","headers":{"X-Request-Id":{"schema":Id}},"content":{"application/json":{"schema":output}}},"default":{"description":"Protocol error","content":{"application/json":{"schema":Error}}}}}
 if input:operation["requestBody"]={"required":True,"content":{"application/json":{"schema":input}}}
 if role:operation.update({"security":[{"AccessJWT":[]}],"x-minimum-role":role})
 else:operation["security"]=[]
 paths.setdefault(path,{})[method]=operation
ch= {"oneOf":[obj({"op":{"const":"activate"},"product":Product,"build":integer(),"device_key":s(r"^[A-Za-z0-9_-]{87}$"),"provider":Provider,"license_key":LicenseKey}),obj({"op":{"const":"refresh"},"product":Product,"build":integer(),"activation_id":Id})]}
add("/v1/challenges","post",obj({"challenge_id":Id,"nonce":B32,"aud":Aud,"op":enum("activate","refresh"),"product":Product,"build":integer(),"device_thumbprint":B32,"activation_id":nullable(Id),"expires_at":T}),ch,201)
add("/v1/exchanges","post",obj({"decision":JWS,"keyset_generation":integer()}),obj({"challenge_id":Id,"proof":s(r"^[A-Za-z0-9_-]{86}$")}))
add("/v1/keyset","get",obj({"keyset":JWS}))
a="/admin/v1"
add(a+"/customers","get",page(Customer),role="viewer",filters=("reference","limit","cursor"))
add(a+"/customers/{id}","get",Customer,role="viewer")
add(a+"/customers","post",Customer,obj({"reference":Ref,"email":Email,"reason":Reason}),201,"support")
add(a+"/customers/{id}","patch",Customer,obj({"email":Email,"state":enum("active","disabled"),"reason":Reason,"expected_revision":integer()}),role="support")
add(a+"/licenses","get",page(License),role="viewer",filters=("customer_id","limit","cursor"))
add(a+"/licenses/{id}","get",License,role="viewer")
issue=obj({"license":License,"license_key":LicenseKey})
add(a+"/licenses","post",issue,obj({"customer_id":Id,"grants":arr(GrantInput,1,2),"reason":Reason}),201,"owner")
revision=obj({"expected_revision":integer(),"reason":Reason})
add(a+"/licenses/{id}/rotate-key","post",issue,revision,role="owner")
add(a+"/licenses/{id}/grants/{product}","patch",License,obj({**{k:v for k,v in GrantInput["properties"].items() if k!="product"},"state":enum("active","revoked"),**revision["properties"]}),role="owner")
add(a+"/licenses/{id}/activations","get",page(Activation),role="viewer",filters=("product","limit","cursor"))
add(a+"/activations/{id}/reset","post",Activation,revision,role="support")
add(a+"/policies","get",obj({"items":arr(Policy)}),role="viewer")
add(a+"/policies/{product}","patch",Policy,obj({"min_build":integer(),**revision["properties"]}),role="owner")
add(a+"/audit","get",page(Audit),role="owner",filters=("scope_id","limit","cursor"))
spec={"openapi":"3.1.0","info":{"title":"Apology License API","version":"1.0.0","description":"JSON is valid YAML. See docs/APOLOGY-LICENSE-API.md for semantic constraints, canonical base64, authorization and signed wire formats."},"servers":[{"url":"https://license.apology.example"},{"url":"https://admin.apology.example"}],"paths":paths,"components":{"securitySchemes":{"AccessJWT":{"type":"apiKey","in":"header","name":"Cf-Access-Jwt-Assertion"}}}}
(P/"openapi.yaml").write_text(json.dumps(spec,indent=2)+"\n")
