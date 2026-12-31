"use strict";
const $=s=>document.querySelector(s), content=$("#content"), modal=$("#modal"), fields=$("#fields"), notice=$("#notice");
let tab="customers", current=null, generation=0;
const features={"apology.windows":["win.capture","win.core","win.frame_generation","win.performance","win.reshade_extras","win.sounds","win.training_desktop"],"apology.training.android":["training.arena"]};
const names={"apology.windows":"Windows","apology.training.android":"Android Training","win.core":"Основные функции","win.capture":"Запись","win.frame_generation":"Генерация кадров","win.performance":"Производительность","win.reshade_extras":"ReShade","win.sounds":"Звуки","win.training_desktop":"Windows Training","training.arena":"Тренировки"};
const statuses={active:"Активна",revoked:"Отозвана",disabled:"Заблокирована",expired:"Истекла",retired:"Сброшена"};
const errors={DEVICE_LIMIT:"Все места заняты",CONFLICT:"Данные изменились или операция конфликтует",ADMIN_FORBIDDEN:"Недостаточно прав",ADMIN_UNAUTHENTICATED:"Требуется вход",INVALID_REQUEST:"Проверьте введённые данные",SERVICE_UNAVAILABLE:"Сервис временно недоступен",RATE_LIMITED:"Слишком много запросов"};
function el(tag,cls,text){let a=document.createElement(tag);if(cls)a.className=cls;if(text!=null)a.textContent=String(text);return a}
function btn(text,fn,cls){let b=el("button",cls,text);b.type="button";b.onclick=async()=>{b.disabled=true;try{await fn()}catch(e){show(e.message,false)}finally{b.disabled=false}};return b}
function show(text,ok=true,key=null){notice.hidden=false;notice.className=ok?"ok":"";notice.replaceChildren(el("div",null,text));if(key){let k=el("pre",null,key);notice.append(k,btn("Скопировать ключ",async()=>{await navigator.clipboard.writeText(key)}));}notice.append(btn("Закрыть",()=>{notice.hidden=true;notice.replaceChildren()}))}
async function api(path,method="GET",body=null,iid=null){let options={method,credentials:"same-origin",redirect:"error",headers:{Accept:"application/json"}};if(body!==null){Object.assign(options.headers,{"Content-Type":"application/json","X-Apology-CSRF":"1","Idempotency-Key":iid||crypto.randomUUID()});options.body=JSON.stringify(body)}let r=await fetch("/admin/v1"+path,options);let v;try{v=await r.json()}catch{throw Error("Сессия истекла или сервер недоступен. Обновите страницу.")}if(!r.ok)throw Error((errors[v.error?.code]||"Ошибка")+" — "+(v.error?.message||r.status));return v}
const date=x=>x===null?"Бессрочно":new Date(x*1000).toLocaleString("ru-RU");
function field(label,type,value="",opts={}){let wrap=el("div"),lab=el("label",null,label),input=el(type==="select"?"select":"input");if(type==="select"){for(let [v,n] of opts.options){let op=el("option",null,n);op.value=v;input.append(op)}}else input.type=type;input.value=value??"";if(opts.required)input.required=true;if(opts.min!=null)input.min=opts.min;if(opts.max!=null)input.max=opts.max;if(opts.maxLength)input.maxLength=opts.maxLength;input.id=crypto.randomUUID();lab.htmlFor=input.id;wrap.append(lab,input);fields.append(wrap);return input}
function reason(){
    const input=field("Причина операции (необязательно)","text","",{maxLength:240});
    input.minLength=3;
    return input;
}
function confirmEdit(title,build,submit,submitLabel="Сохранить"){fields.replaceChildren();fields.className="fields";$("#modal-title").textContent=title;$("#save").textContent=submitLabel;let values=build(), iid=crypto.randomUUID(),lastBody;modal.showModal();$("#editor").onsubmit=async ev=>{ev.preventDefault();$("#save").disabled=true;try{let data=values();let body=JSON.stringify(data);if(lastBody!==undefined&&lastBody!==body)iid=crypto.randomUUID();lastBody=body;let res=await submit(data,iid);modal.close();show("Операция выполнена.",true,res?.license_key);await refresh()}catch(e){show(e.message,false)}finally{$("#save").disabled=false}}}
$("#cancel").onclick=()=>modal.close();
function row(title,subtitle,action,extra){let a=el("article","item"),left=el("div");left.append(el("strong",null,title),el("small",null,subtitle));a.append(left);if(extra)a.append(extra);if(action)a.append(action);return a}
function panel(title){let p=el("section","panel");if(title)p.append(el("h3",null,title));return p}
function grantFields(p,g,optional=false){let fs=el("fieldset"),le=el("legend",null,names[p]);fs.append(le);fields.append(fs);let enabled=el("input");enabled.type="checkbox";enabled.checked=!!g||p==="apology.windows";if(optional){let l=el("label","check","Включить продукт");l.prepend(enabled);fs.append(l)}let expiry=el("input");expiry.type="datetime-local";if(g?.expires_at!=null){let d=new Date(g.expires_at*1000);expiry.value=new Date(d.getTime()-d.getTimezoneOffset()*60000).toISOString().slice(0,16)}fs.append(el("p",null,"Срок действия (пусто — бессрочно)"),expiry);let slots=el("input");slots.type="number";slots.min=1;slots.max=10;slots.value=g?.max_devices||1;fs.append(el("p",null,"Места"),slots);let checks=[];for(let f of features[p]){let x=el("input");x.type="checkbox";x.checked=g?g.features.includes(f):true;let l=el("label","check",names[f]);l.prepend(x);fs.append(l);checks.push([f,x])}return ()=>optional&&!enabled.checked?null:{product:p,expires_at:expiry.value?Math.floor(new Date(expiry.value).getTime()/1000):null,max_devices:Number(slots.value),features:checks.filter(x=>x[1].checked).map(x=>x[0]).sort()}}
function createCustomer(){confirmEdit("Добавить покупателя",()=>{let ref=field("Номер заказа / псевдоним","text","",{required:true,maxLength:80}),em=field("Email (необязательно)","email"),r=reason();return ()=>({reference:ref.value,email:em.value||null,reason:r.value})},(data,k)=>api("/customers","POST",data,k))}
function editCustomer(c){confirmEdit("Изменить покупателя",()=>{let em=field("Email","email",c.email),st=field("Статус","select",c.state,{options:[["active","Активен"],["disabled","Заблокирован"]]}),r=reason();return ()=>({email:em.value||null,state:st.value,expected_revision:c.revision,reason:r.value})},(data,k)=>{if(data.state!==c.state&&!confirm("Подтвердить изменение статуса покупателя?"))throw Error("Отменено");return api("/customers/"+c.id,"PATCH",data,k)})}
function issue(c){confirmEdit("Выдать ключ — "+c.reference,()=>{let gs=Object.keys(features).map(p=>grantFields(p,null,true)),r=reason();return ()=>({customer_id:c.id,grants:gs.map(g=>g()).filter(Boolean),reason:r.value})},(data,k)=>api("/licenses","POST",data,k))}
function saveGrant(license, product, data, key) {
    return api("/licenses/"+license.id+"/grants/"+product,"PATCH",
        {...data,expected_revision:license.revision},key);
}
function editGrant(license, product, grant) {
    confirmEdit("Права — "+names[product],()=>{
        const get=grantFields(product,grant), why=reason();
        return ()=>{
            const {expires_at,features,max_devices}=get();
            return {expires_at,features,max_devices,state:grant?.state||"active",reason:why.value};
        };
    },(data,key)=>saveGrant(license,product,data,key));
}
function grantAction(license, grant) {
    const revoke=grant.state==="active";
    const label=revoke?"Отозвать доступ":"Восстановить доступ";
    return btn(label,()=>confirmEdit(label+" — "+names[grant.product],()=>{
        const expired=!revoke && grant.expires_at!==null && grant.expires_at<=Date.now()/1000;
        if (!revoke) fields.append(el("p",null,
            "На уже привязанном устройстве нажмите «Повторить проверку» в окне лицензии Apology."));
        let expiry=null;
        if (expired) {
            fields.append(el("p",null,"Срок действия истёк. Укажите новую дату или явно выберите бессрочный доступ."));
            expiry=field("Действует до","datetime-local","",{required:true});
            const unlimited=field("Бессрочный доступ","checkbox");
            unlimited.onchange=()=>{expiry.disabled=unlimited.checked;};
        }
        const why=reason();
        return ()=>({state:revoke?"revoked":"active",
            expires_at:expiry?(expiry.disabled?null:Math.floor(new Date(expiry.value).getTime()/1000)):grant.expires_at,
            features:grant.features,max_devices:grant.max_devices,reason:why.value});
    },(data,key)=>saveGrant(license,grant.product,data,key),label),revoke?"danger":"primary");
}
function productPanel(license, product) {
    const grant=license.grants.find(item=>item.product===product);
    const box=panel(names[product]);
    box.append(el("p",null,grant
        ? statuses[grant.effective_state]+" · "+date(grant.expires_at)+" · мест: "+grant.max_devices
        : "Нет доступа"));
    if (grant) for (const feature of grant.features) box.append(el("span","chip",names[feature]||feature));
    const actions=el("div","actions");
    if (grant?.state==="revoked") {
        box.append(el("p",null,"Чтобы снова разрешить запуск, восстановите доступ к этому продукту."));
        actions.append(grantAction(license,grant));
    }
    if (grant?.effective_state==="disabled") {
        box.append(el("p",null,"Доступ заблокирован на уровне покупателя. Проверьте его статус."));
        actions.append(btn("Открыть покупателя",()=>{
            current={type:"customer",id:license.customer_id};
            return refresh();
        }));
    }
    actions.append(btn(grant?"Изменить права":"Добавить продукт",()=>editGrant(license,product,grant)));
    if (grant?.state==="active") actions.append(grantAction(license,grant));
    box.append(actions);
    return box;
}
function rotate(l){confirmEdit("Перевыпустить ключ",()=>{fields.append(el("p",null,"Предыдущий код больше не подойдёт для активации. Состояние прав и привязки устройств сохранятся."));let r=reason();return ()=>({expected_revision:l.revision,reason:r.value})},(data,k)=>api("/licenses/"+l.id+"/rotate-key","POST",data,k))}
function reset(a){confirmEdit("Сбросить устройство",()=>{fields.append(el("p",null,"Старое устройство останется заблокированным для повторной активации тем же ключом устройства."));let r=reason();return ()=>({expected_revision:a.revision,reason:r.value})},(data,k)=>api("/activations/"+a.id+"/reset","POST",data,k))}
const diagnosticStates={pending:"Ожидает согласия",accepted:"Замер разрешён",declined:"Пользователь отказался",cancelled:"Отменён",expired:"Срок истёк",uploaded:"Отчёт получен"};
function deviceActions(device){
 const actions=el("div","toolbar");
 if(device.state==="active")actions.append(btn("Сбросить",()=>reset(device),"danger"));
 if(device.product==="apology.windows")actions.append(btn("Диагностика",()=>{
  current={type:"diagnostics",device,license:current.id};return refresh();
 }));
 return actions;
}
function requestDiagnostic(device){
 confirmEdit("Запросить диагностику",()=>{
  fields.append(el("p",null,"Запрос действует 24 часа. Пользователь отдельно подтвердит замер и отправку."));
  const why=reason();return ()=>({activation_id:device.id,reason:why.value});
 },(data,key)=>api("/diagnostics","POST",data,key),"Создать запрос");
}
function diagnosticReportView(data){
 const view=panel("Отчёт · "+date(data.uploaded_at));
 const report=data.report;
 if(!report){view.append(el("p",null,"Отчёт больше недоступен."));return view;}
 const readiness={ready:"Готова",warning:"Есть замечания",missing:"Нет проверки",unknown:"Неизвестно"};
 view.append(el("p",null,"Версия "+report.version+" · установка: "+readiness[report.installation]+" · Android: "+({connected:"подключён",unavailable:"недоступен",unknown:"неизвестно"})[report.guest]));
 const table=el("table","diagnostic-table"),head=el("thead"),header=el("tr"),body=el("tbody");
 for(const label of ["Экран","Windows","Qt","Android","Курсор и оверлей"]){const cell=el("th",null,label);cell.scope="col";header.append(cell);}
 head.append(header);table.append(head,body);
 const count=value=>value===null?"Нет данных":String(value);
 for(const phase of report.phases){
  const line=el("tr"),app=phase.app==="training"?"Training":"Google Play / Настройки";
  for(const value of [app,"Замеры ЛКМ: "+count(phase.held),"Нажатия: "+count(phase.qt_down)+" · отпускания: "+count(phase.qt_up),
   "События: "+count(phase.guest_down)+" · касания: "+count(phase.dispatch_touch)+" · "+({ok:"evdev доступен",permission_limited:"evdev ограничен",unavailable:"evdev недоступен"})[phase.guest_access],
   ({inside:"Внутри области",outside:"Вне области",unknown:"Область не определена"})[phase.viewport]+" · "+({active:"Оверлей активен",clear:"Оверлей не активен",unknown:"Статус оверлея неизвестен"})[phase.overlay]])line.append(el("td",null,value));
  body.append(line);
 }
 if(report.phases.length){const scroll=el("div","diagnostic-scroll");scroll.append(table);view.append(scroll);}
 else view.append(el("p",null,"Замер ввода не состоялся."));
 return view;
}
async function diagnosticDevice(context,g){
 const {device,license}=context;
 $("#title").textContent="Диагностика Windows → Qt → Android";$("#sub").textContent=device.id;
 const toolbar=el("div","toolbar"),report=el("div"),history=el("div","list");
 toolbar.append(btn("← К лицензии",()=>{current={type:"license",id:license};return refresh();}),btn("Обновить статусы",refresh));
 if(device.state==="active")toolbar.append(btn("Запросить отчёт",()=>requestDiagnostic(device),"primary"));
 const section=panel("История запросов");section.append(history);content.append(toolbar,report,section);
 await appendPages(history,"/diagnostics/history/"+device.id,item=>{
  const controls=el("div","toolbar");
  if(item.has_report)controls.append(btn("Открыть отчёт",async()=>{const detail=await api("/diagnostics/"+item.id);if(g===generation)report.replaceChildren(diagnosticReportView(detail));}));
  if(item.state==="pending"||item.state==="accepted")controls.append(btn("Отменить",()=>{
   confirmEdit("Отменить запрос",()=>{const why=reason();return ()=>({reason:why.value});},(data,key)=>api("/diagnostics/"+item.id+"/cancel","POST",data,key),"Отменить запрос");
  }));
  const info="Создан "+date(item.created_at)+(item.uploaded_at?" · получен "+date(item.uploaded_at):" · до "+date(item.expires_at));
  return row(diagnosticStates[item.state]||item.state,info+(item.state==="uploaded"&&!item.has_report?" · срок хранения истёк":""),controls);
 },g);
}
async function appendPages(parent,path,render,guard){let cursor=null;const more=btn("Показать ещё",load);async function load(){let url=path+(cursor?(path.includes("?")?"&":"?")+"cursor="+encodeURIComponent(cursor):"");let res=await api(url);if(guard!==generation)return;more.remove();for(let x of res.items)parent.append(render(x));cursor=res.next_cursor;if(cursor)parent.append(more);else if(!parent.children.length)parent.append(el("div","empty","Нет записей"))}await load()}
function back(){return btn("← Назад",()=>{current=null;refresh()},"back")}
async function refresh(){let g=++generation;content.replaceChildren();$("#connection").textContent="Подключено";$("#create").hidden=true;$("#sub").textContent="";$("#title").textContent=({customers:"Покупатели",licenses:"Лицензии",policies:"Версии клиента",releases:"Релизы",audit:"Журнал операций"})[tab];
 try{
 if(current?.type==="customer"){let c=await api("/customers/"+current.id);if(g!==generation)return;content.append(back());$("#title").textContent=c.reference;let p=panel("Покупатель");p.append(el("p",null,(c.email||"Email не указан")+" · "+statuses[c.state]),btn("Изменить",()=>editCustomer(c)),btn("Выдать лицензию",()=>issue(c),"primary"));content.append(p);let list=el("div","list");content.append(list);await appendPages(list,"/licenses?customer_id="+c.id,licenseRow,g);return}
 if(current?.type==="license"){let l=await api("/licenses/"+current.id);if(g!==generation)return;content.append(back());$("#title").textContent="Лицензия";$("#sub").textContent=l.id;for(let product of Object.keys(features))content.append(productPanel(l,product));let p=panel("Продажный код");p.append(el("p",null,"Перевыпуск заменяет код. Доступом к каждому продукту можно управлять выше."),btn("Перевыпустить ключ",()=>rotate(l),"danger"));content.append(p);let devices=panel("Устройства");content.append(devices);let list=el("div","list");devices.append(list);await appendPages(list,"/licenses/"+l.id+"/activations",a=>row(names[a.product]+" · "+a.provider,statuses[a.state]+" · "+a.device_thumbprint.slice(0,16)+"… · "+date(a.last_exchange_at),deviceActions(a)),g);return}
 if(current?.type==="diagnostics"){await diagnosticDevice(current,g);return}
 if(current?.type==="downloads"){
  content.append(back());
  $("#title").textContent="Загрузки · "+current.version;
  const list=el("div","list");
  content.append(list);
  await appendPages(list,"/releases/"+current.id+"/downloads",event=>{
   const label={served:"Поток передан",interrupted:"Прервано",storage_error:"Ошибка хранилища"}[event.outcome]
    ?? (event.deadline<=Date.now()/1000?"Истёк срок передачи":"В процессе");
   return row(label+" · "+date(event.at),formatBytes(event.bytes)+" · смещение "+event.offset+" · лицензия "+event.license_id);
  },g);
  return;
 }
 if(tab==="releases"){await showReleases(g);return}
 if(tab==="customers"){let c=$("#create");c.hidden=false;c.textContent="Добавить покупателя";c.onclick=createCustomer;let toolbar=el("div","toolbar"),search=el("input");search.placeholder="Точный номер заказа / псевдоним";toolbar.append(search,btn("Найти",()=>{++generation;list.replaceChildren();return appendPages(list,"/customers"+(search.value?"?reference="+encodeURIComponent(search.value):""),customerRow,generation)}));content.append(toolbar);let list=el("div","list");content.append(list);await appendPages(list,"/customers",customerRow,g)}
 else if(tab==="licenses"){let list=el("div","list");content.append(list);await appendPages(list,"/licenses",licenseRow,g)}
 else if(tab==="policies"){let res=await api("/policies");if(g!==generation)return;for(let p of res.items)content.append(row(names[p.product],"Минимальная сборка: "+p.min_build,btn("Изменить",()=>confirmEdit("Минимальная версия",()=>{let inp=field("Номер сборки","number",p.min_build,{required:true,min:1,max:2147483647}),r=reason();return ()=>({min_build:Number(inp.value),expected_revision:p.revision,reason:r.value})},(data,k)=>{if(!confirm("Изменить минимальную версию?"))throw Error("Отменено");return api("/policies/"+p.product,"PATCH",data,k)}))))}
 else{let list=el("div","list");content.append(list);await appendPages(list,"/audit",a=>row(a.action+" · "+date(a.at),(a.reason==="No reason provided."?"Причина не указана":a.reason)+" · "+a.scope_id+" · "+a.actor),g)}
 }catch(e){if(g===generation){$("#connection").textContent="Проверьте доступ";show(e.message,false)}}
}
function customerRow(c){return row(c.reference,statuses[c.state]+" · "+(c.email||"Без email"),btn("Открыть",()=>{current={type:"customer",id:c.id};return refresh()}))}
function licenseRow(l){return row(l.id,l.grants.map(g=>names[g.product]+": "+statuses[g.effective_state]).join(" · "),btn("Открыть",()=>{current={type:"license",id:l.id};return refresh()}))}
document.querySelectorAll("[data-tab]").forEach(b=>b.onclick=()=>{document.querySelectorAll("[data-tab]").forEach(x=>x.classList.toggle("selected",x===b));tab=b.dataset.tab;current=null;refresh()});
refresh();


const releaseStates = {draft:"Черновик",published:"Опубликован",paused:"Приостановлен",retired:"Снят",purged:"Удалён из хранилища"};
const formatBytes = value => new Intl.NumberFormat("ru-RU").format(value)+" Б";

async function showReleases(g) {
 const control = await api("/releases/control");
 if (g!==generation) return;
 const summary = panel("Раздача и лимиты");
 summary.append(row(control.enabled?"Общая раздача включена":"Общая раздача выключена",
  "Зарезервировано "+formatBytes(control.reserved_bytes)+" из "+formatBytes(control.storage_limit)));
 summary.append(row("Сегодня по UTC",
  "Сессии "+control.usage.sessions+"/"+control.daily_limits.sessions+" · чтения "+control.usage.reads+"/"+control.daily_limits.reads+
  " · разрешено "+formatBytes(control.usage.authorized_bytes)));
 if (control.can_manage) {
  const label = control.enabled?"Остановить общую раздачу":"Разрешить общую раздачу";
  summary.append(btn(label,()=>confirmEdit(label,()=>{
   const why=reason();
   return ()=>({enabled:!control.enabled,expected_revision:control.revision,reason:why.value});
  },(data,k)=>api("/releases/control","PATCH",data,k),label),control.enabled?"danger":"primary"));
 }
 const list = el("div","list");
 content.append(summary,list);
 await appendPages(list,"/releases",release=>{
  const label=releaseStates[release.state];
  const scope=release.pilot_license_id?"Доступ по одной лицензии":"Общая раздача";
  const subtitle=[label,scope,formatBytes(release.bytes),release.published_at?date(release.published_at):"Дата публикации отсутствует"].join(" · ");
  const actions=el("div","actions");
  if (control.can_manage) {
   actions.append(btn("Загрузки",()=>{current={type:"downloads",id:release.id,version:release.version};return refresh()}));
   const changes={draft:release.uploaded?[["published","Опубликовать"],["retired","Снять"]]:[["retired","Снять"]],
    published:[["paused","Приостановить"],["retired","Снять"]],paused:[["published","Возобновить"],["retired","Снять"]]};
   for (const [state,caption] of changes[release.state]??[]) {
    actions.append(btn(caption,()=>confirmEdit(caption+" · "+release.version,()=>{
     const why=reason();
     return ()=>({state,expected_revision:release.revision,reason:why.value});
    },(data,k)=>api("/releases/"+release.id,"PATCH",data,k),caption)));
   }
  }
  return row(release.version,subtitle,actions);
 },g);
}
