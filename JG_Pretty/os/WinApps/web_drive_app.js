/* Google Drive, Docs, Sheets and Slides for the browser (about:drive). web_drive_make.py puts this into web_drive_app.h.
 * The page never sees the sign-in token: web_drive.h adds it to requests that go to the hosts below.
 * Everything that comes from Google is shown with textContent, never as HTML. */
'use strict';
const DRIVE='https://www.googleapis.com/drive/v3/files', DOCS='https://docs.googleapis.com/v1/documents/',
      SHEETS='https://sheets.googleapis.com/v4/spreadsheets/', SLIDES='https://slides.googleapis.com/v1/presentations/';
const G='application/vnd.google-apps.', O='application/vnd.openxmlformats-officedocument.';
const T={doc:G+'document',sheet:G+'spreadsheet',slide:G+'presentation',folder:G+'folder',shortcut:G+'shortcut',
         docx:O+'wordprocessingml.document',xlsx:O+'spreadsheetml.sheet',pptx:O+'presentationml.presentation'};
const OFFICE={[T.docx]:T.doc,'application/msword':T.doc,[T.xlsx]:T.sheet,'application/vnd.ms-excel':T.sheet,[T.pptx]:T.slide,'application/vnd.ms-powerpoint':T.slide};
const AS={[T.doc]:[T.docx,'.docx','Word'],[T.sheet]:[T.xlsx,'.xlsx','Excel'],[T.slide]:[T.pptx,'.pptx','PowerPoint']};
const VIEW={[T.doc]:'doc',[T.sheet]:'sheet',[T.slide]:'slide'};
const enc=encodeURIComponent, $=id=>document.getElementById(id), Q=new URLSearchParams(location.href.split('?')[1]||'');
const bar=$('bar'), main=$('main');
for(const k of ['doc','sheet','slide','office','folder']) if(Q.get(k)&&!/^[\w-]+$/.test(Q.get(k))) Q.delete(k);     /* they become part of addresses */

function el(tag,props,...kids){
  const e=document.createElement(tag);
  for(const k in props||{}){ if(k==='css') e.style.cssText=props[k]; else if(k.startsWith('on')) e.addEventListener(k.slice(2),props[k]); else if(k==='cls') e.className=props[k]; else e[k]=props[k]; }
  for(const x of kids) if(x!=null) e.append(x);
  return e;
}
const btn=(t,f,c)=>el('button',{textContent:t,onclick:f,cls:c||''});
function say(t,bad){ $('msg').textContent=t||''; $('msg').className=bad?'bad':''; }
function go(q){ location.href='about:drive'+(q?'?'+q:''); }

/* One task at a time, so that two clicks never send edits made for the same version */
let busy=false;
async function run(label,f){
  if(busy){ say('앞의 작업이 끝나기를 기다리는 중입니다'); return false; }
  busy=true; say(label+'...');
  try{ const r=await f(); say(typeof r==='string'?r:''); return true; }
  catch(e){ if(e.login) login(e.message); else say(e.message||String(e),true); return false; }
  finally{ busy=false; }
}
function failure(st,d){
  const x=d&&d.error||{}, why=JSON.stringify(x.details||x.errors||''), e=new Error();
  let m=x.message||x.error_description||(typeof x==='string'?x:'');
  if(st===401||st===0&&d&&d.login){ e.login=true; m='구글 로그인이 필요합니다'; }
  else if(/SCOPE_INSUFFICIENT|insufficientPermissions|insufficient authentication/i.test(why+m)){ e.login=true; m='지금 로그인에는 드라이브 권한이 없습니다. 다시 로그인하세요'; }
  else if(/SERVICE_DISABLED|accessNotConfigured/.test(why)) m='구글 클라우드 프로젝트에서 이 API가 꺼져 있습니다. Drive, Docs, Sheets, Slides API를 켜세요. ('+m+')';
  else if(st===404) m='파일을 찾지 못했거나 이 로그인으로는 열 수 없습니다';
  else if(st===403) m='권한이 없습니다. '+m;
  else if(/revision/i.test(m)) m='다른 곳에서 문서가 바뀌었습니다. "새로 불러오기"를 누른 뒤 다시 하세요';
  e.message=m||'구글 서버 오류 '+st; e.status=st; return e;
}
async function api(method,url,body){
  for(let n=0;;n++){
    let r,d=null;
    try{ r=await fetch(url,{method,headers:body?{'Content-Type':'application/json; charset=UTF-8'}:{},body:body?JSON.stringify(body):undefined}); }
    catch(e){ throw new Error('구글에 연결하지 못했습니다. 인터넷 연결을 확인하세요'); }
    const t=await r.text();
    try{ d=t?JSON.parse(t):{}; }catch(e){ if(r.ok) throw new Error('구글의 답을 읽지 못했습니다'); }
    if(r.ok) return d;
    if((r.status===429||r.status===503)&&n<3&&(method==='GET'||r.status===429)){ await new Promise(s=>setTimeout(s,800<<n)); continue; }
    throw failure(r.status,d);
  }
}
/* What only the browser itself can do: files on the disk, sign-in */
async function host(op,args){
  const r=await fetch('about:drive-api/'+op+'?'+new URLSearchParams(args||{})), d=JSON.parse(await r.text());
  if(d.httpStatus>=400) throw failure(d.httpStatus,d.answer);
  if(d.error) throw d.login?failure(0,d):new Error(d.error);
  return d;
}
function ask(text,value){
  return new Promise(done=>{
    const key=e=>{ if(!document.body.contains(d)) return; e.stopPropagation(); if(e.key==='Enter'){ e.preventDefault(); end(i?i.value:true); } else if(e.key==='Escape'){ e.preventDefault(); end(null); } else if(!i) e.preventDefault(); };
    const back=document.activeElement, i=value===undefined?null:el('input',{value}), end=v=>{ document.removeEventListener('keydown',key,true); d.remove(); if(back&&back.focus&&document.body.contains(back)) back.focus(); done(v); };
    const d=el('div',{id:'dlg'},el('div',{cls:'in'},el('div',{textContent:text,css:'white-space:pre-wrap;margin-bottom:10px'}),i,
      el('div',{cls:'row'},btn('확인',()=>end(i?i.value:true),'main'),btn('취소',()=>end(null)))));
    document.addEventListener('keydown',key,true); if(back&&back.blur) back.blur();
    document.body.append(d); if(i){ i.focus(); i.select(); }
  });
}

/* ------------------------------------------------------------ text that the input box can hold
 * The box holds the letters of KS X 1001 only (list from the browser). Everything else (emoji, pictures) becomes HOLE; the parts
 * between holes are compared one by one, so what a hole stands for is never touched. */
const HOLE='□', BREAK='¶', OBJ='\uFFFC'; let known=null;
const letters=async()=>{ if(!known) known=new Set((await host('chars')).chars); };
function mask(s){
  let r=s.replace(/[□\uFFFC\uE000-\uF8FF¶]/g,HOLE).replace(/\u000b/g,BREAK);
  let o='';
  for(const c of r) o+=c>=' '&&c<='~'||c==='\n'||c==='\t'||known.has(c)?c:HOLE.repeat(c.length);
  return o;
}
/* Changes that make b out of a: [{at,del,ins}], the last one first. null: b lost or moved holes in a way that is unclear */
function changes(real,a,b){
  const one=(at,x,y)=>{ let p=0,s=0; while(p<x.length&&p<y.length&&x[p]===y[p]) p++;
    while(s<x.length-p&&s<y.length-p&&x[x.length-1-s]===y[y.length-1-s]) s++;
    return x===y?[]:[{at:at+p,del:x.length-p-s,ins:y.slice(p,y.length-s).split(BREAK).join('\u000b')}]; };
  const x=a.split(HOLE), y=b.split(HOLE);
  if(x.length===y.length){ let at=0,out=[]; x.forEach((v,i)=>{ out=one(at,v,y[i]).concat(out); at+=v.length+1; }); return out; }
  const r=one(0,a,b);
  if(y.length>x.length||r.some(c=>c.ins.includes(HOLE))) return null;
  for(const c of r){ if(/[\uDC00-\uDFFF]/.test(real[c.at]||'')&&c.at>0){ c.at--; c.del++; } if(/[\uDC00-\uDFFF]/.test(real[c.at+c.del]||'')) c.del++; }
  r.lossy=true; return r;
}
/* New text goes in behind the first letter it replaces, so that it looks like the old one */
function edits(cs,base,where,ins,del){
  const out=[];
  for(const c of cs){ const a=base+c.at;
    if(cs.lossy){ if(c.del) out.push(del(a,a+c.del)); if(c.ins) out.push(ins(a,c.ins)); }
    else if(c.ins&&c.del>1){ out.push(ins(a+1,c.ins),del(a+1+c.ins.length,a+c.del+c.ins.length),del(a,a+1)); }
    else if(c.ins&&c.del){ out.push(ins(a+1,c.ins),del(a,a+1)); }
    else if(c.ins) out.push(ins(a,c.ins)); else out.push(del(a,a+c.del)); }
  return out;
}
async function checked(real,old,now){
  const c=changes(real,old,now);
  if(!c) throw new Error('□는 그림이나 이 화면에 표시할 수 없는 글자입니다. 새로 넣거나 옮길 수 없습니다');
  if(c.lossy&&!await ask('지운 부분에 □(그림 또는 표시할 수 없는 글자)가 있습니다. 같이 지울까요?')) throw new Error('저장하지 않았습니다');
  return c;
}

/* ------------------------------------------------------------ sign-in */
let polling=0;
async function login(why){
  bar.textContent=''; main.textContent=''; bar.append(el('div',{cls:'title',textContent:'Google 드라이브 로그인'})); say(why||'',!!why);
  let s; try{ s=await host('status'); }catch(e){ say(e.message,true); return; }
  const c=el('div',{cls:'card'}); main.append(c);
  if(s.pending){
    c.append(el('p',{textContent:'1. 휴대폰이나 PC에서 이 주소를 엽니다: '+s.url}),el('p',{textContent:'2. 아래 코드를 넣고 허용합니다.'}),el('p',{cls:'code',textContent:s.code}),
             el('p',{textContent:'허용하면 이 화면이 저절로 넘어갑니다.'}));
    clearTimeout(polling);
    polling=setTimeout(async()=>{ try{ const r=await host('poll'); if(r.signed) return go(''); }catch(e){ say(e.message,true); return; } login(); },(s.interval||5)*1000);
    return;
  }
  const id=el('input',{value:s.clientId||'',placeholder:'xxxx.apps.googleusercontent.com',css:'width:420px'}), sec=el('input',{type:'password',placeholder:s.hasSecret?'저장되어 있음':'GOCSPX-...',css:'width:420px'});
  c.append(el('h3',{textContent:'방법 1. 휴대폰으로 허용하기'}),
    el('p',{textContent:'JG OS에서 새로 만들거나 올린 파일만 보고 고칠 수 있습니다. 구글이 이 방식에는 전체 드라이브 권한을 주지 않습니다.'}),
    el('p',{},'클라이언트 ID ',id),el('p',{},'클라이언트 보안 비밀 ',sec),
    btn('코드 받기',()=>run('구글에 묻는 중',async()=>{ await host('login',{id:id.value.trim(),secret:sec.value.trim()}); setTimeout(login,0); }),'main'),
    el('h3',{textContent:'방법 2. PC에서 한 번 로그인하기 (전체 드라이브)'}),
    el('p',{textContent:'PC에서 google-drive-login.ps1을 실행하면 지금 드라이브에 있는 모든 문서를 쓸 수 있습니다. 준비 방법은 Doc/JGOS_브라우저_구글_드라이브_문서.md에 있습니다.'}));
}

/* ------------------------------------------------------------ list of files */
const LIST_FIELDS='nextPageToken,files(id,name,mimeType,modifiedTime,size,shortcutDetails,appProperties,capabilities(canEdit))';
function kind(m){ return m===T.folder?['폴더','#5f6368']:m===T.doc?['문서','#1a73e8']:m===T.sheet?['시트','#188038']:m===T.slide?['슬라이드','#e37400']:
  OFFICE[m]===T.doc?['Word','#185abd']:OFFICE[m]===T.sheet?['Excel','#107c41']:OFFICE[m]===T.slide?['PPT','#c43e1c']:/pdf/.test(m)?['PDF','#b3261e']:/^image/.test(m)?['그림','#8430ce']:['파일','#80868b']; }
const quote=s=>"'"+s.replace(/\\/g,'\\\\').replace(/'/g,"\\'")+"'";
async function drive(){
  document.title='Google 드라이브';
  const folder=Q.get('folder')||'root', view=Q.get('view')||'', find=Q.get('q')||'';
  const s=await host('status'); if(!s.signed) return login();
  const key=el('input',{placeholder:'드라이브에서 검색',value:find,css:'width:230px',onkeydown:e=>{ if(e.key==='Enter'&&key.value.trim()) go('q='+enc(key.value.trim())); }});
  const tab=(t,q,on)=>btn(t,()=>go(q),on?'on':'');
  bar.append(el('div',{cls:'row'},el('span',{cls:'title',textContent:'Google 드라이브'}),tab('내 드라이브','',!view&&!find),tab('최근','view=recent',view==='recent'),
      tab('공유됨','view=shared',view==='shared'),tab('휴지통','view=trash',view==='trash'),key,btn('로그아웃',async()=>{ if(await ask('이 기기에서 구글 드라이브 로그인을 지울까요?')) run('로그아웃',async()=>{ await host('signout'); setTimeout(login,0); }); })),
    el('div',{cls:'row',css:'margin-top:6px'},btn('+ 문서',()=>create(T.doc),'main'),btn('+ 스프레드시트',()=>create(T.sheet),'main'),btn('+ 프레젠테이션',()=>create(T.slide),'main'),
      btn('+ 폴더',()=>create(T.folder)),btn('파일 올리기',()=>run('올리는 중',async()=>{ const r=await host('upload',{parent:folder}); if(!r.cancel) setTimeout(()=>location.reload(),300); return r.cancel?'':'올렸습니다'; }))));
  async function create(type){
    const name=await ask('이름을 넣으세요','제목 없음'); if(!name) return;
    run('만드는 중',async()=>{ const f=await api('POST',DRIVE+'?fields=id&supportsAllDrives=true',{name,mimeType:type,parents:[folder]}); type===T.folder?location.reload():go(VIEW[type]+'='+f.id); });
  }
  const body=el('tbody'), more=btn('더 보기',()=>run('불러오는 중',load)); more.style.display='none';
  const path=el('div',{cls:'row',css:'margin:4px 0 8px'});
  main.append(path,el('table',{cls:'files'},body),more);
  let token='';
  async function load(){
    let q='trashed='+(view==='trash'), order='folder,name';
    if(find) q+=' and (name contains '+quote(find)+' or fullText contains '+quote(find)+')', order='';
    else if(view==='shared') q+=' and sharedWithMe=true', order='folder,modifiedTime desc';
    else if(view==='recent') q+=" and mimeType!='"+T.folder+"'", order='viewedByMeTime desc';
    else if(!view) q+=' and '+quote(folder)+' in parents';
    const d=await api('GET',DRIVE+'?pageSize=60&supportsAllDrives=true&includeItemsFromAllDrives=true&fields='+enc(LIST_FIELDS)+'&q='+enc(q)+(order?'&orderBy='+enc(order):'')+(token?'&pageToken='+enc(token):''));
    for(const f of d.files||[]) body.append(line(f));
    token=d.nextPageToken||''; more.style.display=token?'':'none';
    return body.children.length?'':'파일이 없습니다';
  }
  function line(f){
    let m=f.mimeType,id=f.id; if(m===T.shortcut&&f.shortcutDetails){ m=f.shortcutDetails.targetMimeType; id=f.shortcutDetails.targetId; }
    const [t,c]=kind(m), open=()=>VIEW[m]?go(VIEW[m]+'='+id):m===T.folder?go('folder='+id):OFFICE[m]?office(id,f.name,m):null;
    const tr=el('tr'), act=el('td',{css:'width:330px'}), can=VIEW[m]||m===T.folder||OFFICE[m];
    if(view==='trash') act.append(btn('되돌리기',()=>change({trashed:false},'되돌리는 중')));
    else{
      if(can) act.append(btn(OFFICE[m]?'편집':'열기',open),' ');
      if(VIEW[m]) act.append(btn(AS[m][2]+'로 받기',()=>saveAs(id,f.name,m)),' '); else if(m!==T.folder) act.append(btn('받기',()=>run('받는 중',async()=>'저장: '+(await host('download',{url:DRIVE+'/'+id+'?alt=media&supportsAllDrives=true',name:f.name})).path)),' ');
      act.append(btn('이름',async()=>{ const n=await ask('새 이름',f.name); if(n&&n!==f.name) change({name:n},'이름을 바꾸는 중'); }),' ',btn('삭제',async()=>{ if(await ask('"'+f.name+'"을(를) 휴지통으로 옮길까요?')) change({trashed:true},'옮기는 중'); }));
    }
    const change=(b,l)=>run(l,async()=>{ const r=await api('PATCH',DRIVE+'/'+f.id+'?supportsAllDrives=true&fields=id,name',b); if(b.name){ f.name=r.name; name.textContent=r.name; } else tr.remove(); });
    const name=el('a',{textContent:f.name,css:can?'cursor:pointer':'color:#202124',onclick:open});
    tr.append(el('td',{},el('span',{cls:'kind',textContent:t,css:'background:'+c}),name),el('td',{css:'width:150px;color:#444746',textContent:(f.modifiedTime||'').slice(0,10)+(f.size?'  '+Math.ceil(f.size/1024)+'KB':'')}),act);
    return tr;
  }
  if(folder!=='root') api('GET',DRIVE+'/'+folder+'?supportsAllDrives=true&fields=name,parents').then(f=>path.append(btn('← 위로',()=>go(f.parents?'folder='+f.parents[0]:'')),el('b',{textContent:f.name})),()=>{});
  await run('불러오는 중',load);
}
const saveAs=(id,name,m,mime,ext)=>run('받는 중',async()=>{ const a=AS[m]; mime=mime||a[0]; ext=ext||a[1];
  return '저장: '+(await host('download',{url:DRIVE+'/'+id+'/export?mimeType='+enc(mime),name:name.replace(/\.(docx?|xlsx?|pptx?)$/i,'')+ext})).path; });

/* Word, Excel and PowerPoint files: Google can only edit its own formats, so a copy is edited and written back on request */
async function office(id,name,m){
  await run('Office 파일을 여는 중',async()=>{
    const d=await api('GET',DRIVE+'?supportsAllDrives=true&includeItemsFromAllDrives=true&fields=files(id,mimeType)&q='+enc("trashed=false and appProperties has {key='jgSource' and value='"+id+"'}"));
    let c=(d.files||[]).find(f=>f.mimeType===OFFICE[m]);
    if(c&&!await ask('전에 편집하던 사본이 있습니다. 이어서 할까요?\n취소를 누르면 원본에서 새 사본을 만듭니다.')) c=null;
    if(!c) c=await api('POST',DRIVE+'/'+id+'/copy?supportsAllDrives=true&fields=id',{name:name+' (JG OS 편집 사본)',mimeType:OFFICE[m],appProperties:{jgSource:id,jgMime:m}});
    go(VIEW[OFFICE[m]]+'='+c.id);
  });
}
/* Head of the three editors */
/* keep: saves what is being typed, false if that failed */
async function editor(id,type,name,reload,tools,keep){
  document.title=name; bar.textContent=''; let src=null;
  const f=await api('GET',DRIVE+'/'+id+'?supportsAllDrives=true&fields=appProperties,capabilities(canEdit)').catch(e=>{ if(e.login) throw e; return {}; });
  const p=f.appProperties||{}; if(p.jgSource&&OFFICE[p.jgMime]===type) src=p;
  const t=el('a',{cls:'title',css:'cursor:pointer;color:#202124',textContent:name,onclick:async()=>{ const n=await ask('새 이름',name); if(n) run('이름을 바꾸는 중',async()=>{ await api('PATCH',DRIVE+'/'+id+'?supportsAllDrives=true&fields=id',{name:n}); document.title=t.textContent=name=n; }); }});
  const orig={[T.doc]:T.docx,[T.sheet]:T.xlsx,[T.slide]:T.pptx}[type];
  bar.append(el('div',{cls:'row'},btn('← 드라이브',async()=>{ if(await keep()||await ask('저장하지 못한 내용을 버리고 나갈까요?')) go(''); }),t,btn('새로 불러오기',()=>run('불러오는 중',reload)),
    btn(AS[type][2]+'로 받기',async()=>{ if(await keep()) saveAs(id,name,type); }),btn('PDF로 받기',async()=>{ if(await keep()) saveAs(id,name,type,'application/pdf','.pdf'); }),
    src&&src.jgMime===orig?btn('원본 '+AS[type][2]+' 파일에 저장',async()=>{ if(await keep()&&await ask('편집한 내용으로 원본 '+AS[type][2]+' 파일을 덮어씁니다.\n구글이 형식을 바꾸므로 일부 모양이 달라질 수 있습니다. 이전 내용은 드라이브의 "버전 관리"에 남습니다.')) run('원본에 저장하는 중',async()=>{
      await host('transfer',{from:DRIVE+'/'+id+'/export?mimeType='+enc(src.jgMime),to:'https://www.googleapis.com/upload/drive/v3/files/'+src.jgSource+'?uploadType=media&supportsAllDrives=true&fields=id',type:src.jgMime}); return '원본 파일에 저장했습니다'; }); },'main'):null),
    el('div',{cls:'row',css:'margin-top:6px'},...tools));
  if(f.capabilities&&f.capabilities.canEdit===false) setTimeout(()=>say('읽기만 할 수 있는 파일입니다. 고쳐도 저장되지 않습니다',true),0);
}
const rgb=c=>{ c=c||{}; return 'rgb('+[c.red,c.green,c.blue].map(v=>Math.round((v||0)*255)).join(',')+')'; };
const unrgb=h=>({red:parseInt(h.slice(1,3),16)/255,green:parseInt(h.slice(3,5),16)/255,blue:parseInt(h.slice(5,7),16)/255});
const pick=(first,list,f)=>{ const s=el('select',{},el('option',{value:'',textContent:first}),...list.map(([v,t])=>el('option',{value:v,textContent:t}))); s.addEventListener('change',()=>{ const v=s.value; s.value=''; if(v) f(v); }); return s; };
const COLORS=[['#000000','검정'],['#b3261e','빨강'],['#e37400','주황'],['#188038','초록'],['#0b57d0','파랑'],['#8430ce','보라'],['#5f6368','회색']];
const FILLS=[['none','없음'],['#fff2cc','노랑'],['#d9ead3','초록'],['#c9daf8','파랑'],['#f4cccc','분홍'],['#efefef','회색']];

/* ------------------------------------------------------------ document */
async function docs(id){
  let doc, tabs=[], tab=0, paras=[], open=null, last=0;
  const at=i=>tabs[tab].id?{index:i,tabId:tabs[tab].id}:{index:i}, range=(a,b)=>Object.assign({startIndex:a,endIndex:b},tabs[tab].id?{tabId:tabs[tab].id}:{});
  async function load(){
    doc=await api('GET',DOCS+id+'?includeTabsContent=true'); tabs=[];
    (function walk(l){ for(const t of l||[]){ if(t.documentTab) tabs.push({id:t.tabProperties.tabId,name:t.tabProperties.title,d:t.documentTab}); walk(t.childTabs); } })(doc.tabs);
    if(!tabs.length) tabs=[{id:'',name:'',d:doc}];
    if(tab>=tabs.length) tab=0;
    draw();
  }
  const ins=(i,t)=>({insertText:{location:at(i),text:t}}), del=(a,b)=>({deleteContentRange:{range:range(a,b)}});
  const send=async r=>{ if(r.length) await api('POST',DOCS+id+':batchUpdate',{requests:r,writeControl:{requiredRevisionId:doc.revisionId}}); };
  function css(s,base){ s=Object.assign({},base,s); let c='';
    if(s.bold) c+='font-weight:700;'; if(s.italic) c+='font-style:italic;'; const u=(s.underline?'underline ':'')+(s.strikethrough?'line-through':''); if(u) c+='text-decoration:'+u+';';
    if(s.fontSize&&s.fontSize.magnitude) c+='font-size:'+Math.round(s.fontSize.magnitude*4/3)+'px;';
    if(s.foregroundColor&&s.foregroundColor.color) c+='color:'+rgb(s.foregroundColor.color.rgbColor)+';'; else if(s.link) c+='color:#0b57d0;';
    if(s.backgroundColor&&s.backgroundColor.color) c+='background:'+rgb(s.backgroundColor.color.rgbColor)+';'; return c; }
  function draw(){
    open=null; paras=[]; main.textContent=''; const d=tabs[tab].d, paper=el('div',{cls:'paper'}), names={}, count={};
    for(const s of d.namedStyles&&d.namedStyles.styles||[]) names[s.namedStyleType]=s.textStyle;
    if(tabs.length>1) main.append(el('div',{cls:'row'},...tabs.map((t,i)=>btn(t.name||'탭 '+(i+1),()=>leave(()=>{ tab=i; draw(); }),i===tab?'on':''))));
    (function walk(list,box){
      (list||[]).forEach((x,n)=>{
        if(x.paragraph) para(x,box,n===list.length-1,list[n+1]&&!list[n+1].paragraph);
        else if(x.table) box.append(el('table',{},el('tbody',{},...x.table.tableRows.map(r=>el('tr',{},...r.tableCells.map(c=>{ const td=el('td'); walk(c.content,td); return td; }))))));
        else if(x.tableOfContents) box.append(el('div',{css:'color:#5f6368',textContent:'[목차: 구글 문서에서 고칩니다]'}));
      });
    })(d.body.content,paper);
    main.append(paper);
    function para(x,box,end,wall){
      const p=x.paragraph, ps=p.paragraphStyle||{}, base=names[ps.namedStyleType||'NORMAL_TEXT']||{}, e=el('div',{cls:'p'}); let real='', st='';
      for(const r of p.elements||[]){
        if(r.textRun) real+=r.textRun.content; else real+=OBJ.repeat((r.endIndex||0)-(r.startIndex||0));
        if(r.textRun) e.append(el('span',{css:css(r.textRun.textStyle,base),textContent:r.textRun.content.replace(/\n$/,'').replace(/\u000b/g,'\n')}));
        else if(r.inlineObjectElement){ const o=(d.inlineObjects||{})[r.inlineObjectElement.inlineObjectId], m=o&&o.inlineObjectProperties.embeddedObject, u=m&&m.imageProperties&&m.imageProperties.contentUri; e.append(u?el('img',{src:u,css:'max-width:100%'}):'[그림]'); }
        else if(r.horizontalRule) e.append(el('hr')); else e.append(r.pageBreak?'--- 쪽 나눔 ---':HOLE);
      }
      if(ps.alignment==='CENTER') st+='text-align:center;'; else if(ps.alignment==='END') st+='text-align:right;';
      if(p.bullet){ const l=p.bullet.nestingLevel||0, k=p.bullet.listId+'/'+l, L=(d.lists||{})[p.bullet.listId], g=L&&(L.listProperties.nestingLevels||[])[l]||{};
        count[k]=(count[k]||0)+1; st+='margin-left:'+(24+l*24)+'px;'; e.prepend(g.glyphType&&g.glyphType!=='GLYPH_TYPE_UNSPECIFIED'&&g.glyphType!=='NONE'?count[k]+'. ':'• '); }
      e.style.cssText=st; if(/^HEADING|TITLE/.test(ps.namedStyleType||'')) e.style.marginTop='8px';
      if(p.elements&&p.elements.length){ real=real.replace(/\n$/,'');
        const o={start:p.elements[0].startIndex||0,real,runs:p.elements,end,wall,ps,bullet:p.bullet,e}; o.start=o.start||x.startIndex||1; paras.push(o); e.addEventListener('click',()=>edit(o)); }
      box.append(e);
    }
  }
  function edit(o,caret){
    if(open===o) return;
    if(open){ leave(()=>{ const n=paras.find(q=>q.start>=o.start&&q.real===o.real)||paras.find(q=>q.start>=o.start); if(n) edit(n); }); return; }
    if(busy) return;
    open=o; last=o.start; o.old=mask(o.real);
    const a=o.box=el('textarea',{value:o.old,rows:Math.min(16,1+Math.ceil(o.old.length/70)+o.old.split('\n').length-1)});
    a.addEventListener('click',e=>e.stopPropagation());
    a.addEventListener('keydown',e=>{ if(e.key==='Escape'){ e.preventDefault(); a.value===o.old?draw():ask('이 문단에서 고친 것을 버릴까요?').then(y=>y&&draw()); }
      else if(e.ctrlKey&&(e.key==='Enter'||e.key==='s')){ e.preventDefault(); leave(); } });
    o.e.textContent=''; o.e.append(a); a.focus(); if(caret===undefined) caret=o.old.length; a.setSelectionRange(caret,caret);
    say('Enter: 새 문단 · 저장: Ctrl+Enter 또는 다른 문단 누르기 · 취소: Esc'+(o.old.includes(HOLE)?' · □는 그림이나 표시할 수 없는 글자이며 그대로 보존됩니다':'')+(o.old.includes(BREAK)?' · ¶는 줄 바꿈':''));
  }
  /* Saves the open paragraph. extra: more requests, made after the text has its final place */
  async function leave(then,extra){
    const o=open; if(!o){ if(extra) await run('저장하는 중',async()=>{ const r=extra(); if(r) { await send(r); await load(); } }); if(then) then(); return; }
    const v=o.box.value.replace(/\r/g,''), a=o.box.selectionStart, b=o.box.selectionEnd;
    if(v===o.old&&!extra){ draw(); if(then) then(); return; }
    const ok=await run('저장하는 중',async()=>{
      const r=edits(await checked(o.real,o.old,v),o.start,0,ins,del);
      await send(r.concat(extra?extra(o,v,a,b)||[]:[])); await load(); return '저장했습니다'; });
    if(ok&&then) then();
  }
  /* Range to format: what is selected in the open paragraph, else all of it */
  const target=(o,v,a,b)=>a<b?[o.start+a,o.start+b]:[o.start,o.start+v.length+1];
  const need=()=>open||(say('먼저 문단을 눌러 고르세요',true),null);
  const again=()=>{ const n=paras.find(p=>p.start===last); if(n) edit(n); };
  function style(fields,make){ if(need()) leave(again,(o,v,a,b)=>{ const [x,y]=target(o,v,a,b); return [{updateTextStyle:{range:range(x,y),fields,textStyle:make(o,a)}}]; }); }
  const toggle=k=>style(k,(o,a)=>{ const r=o.runs.find(r=>r.textRun&&o.start+a<r.endIndex)||o.runs[0]; return {[k]:!(r.textRun&&r.textRun.textStyle&&r.textRun.textStyle[k])}; });
  const block=(fields,ps)=>need()&&leave(again,(o,v)=>[{updateParagraphStyle:{range:range(o.start,o.start+v.length+1),fields,paragraphStyle:ps}}]);
  const bullets=preset=>need()&&leave(again,(o,v)=>o.bullet&&!preset?[{deleteParagraphBullets:{range:range(o.start,o.start+v.length+1)}}]:preset?[{createParagraphBullets:{range:range(o.start,o.start+v.length+1),bulletPreset:preset}}]:[]);
  const tools=[btn('저장',()=>leave(),'main'),
    pick('문단 모양',[['NORMAL_TEXT','본문'],['TITLE','제목'],['SUBTITLE','부제목'],['HEADING_1','제목 1'],['HEADING_2','제목 2'],['HEADING_3','제목 3']],v=>block('namedStyleType',{namedStyleType:v})),
    btn('굵게',()=>toggle('bold')),btn('기울임',()=>toggle('italic')),btn('밑줄',()=>toggle('underline')),btn('취소선',()=>toggle('strikethrough')),
    pick('크기',[8,9,10,11,12,14,16,18,24,30,36,48].map(n=>[String(n),n+'pt']),v=>style('fontSize',()=>({fontSize:{magnitude:+v,unit:'PT'}}))),
    pick('글자색',COLORS,v=>style('foregroundColor',()=>({foregroundColor:{color:{rgbColor:unrgb(v)}}}))),
    pick('형광펜',FILLS,v=>style('backgroundColor',()=>v==='none'?{}:{backgroundColor:{color:{rgbColor:unrgb(v)}}})),
    pick('정렬',[['START','왼쪽'],['CENTER','가운데'],['END','오른쪽'],['JUSTIFIED','양쪽']],v=>block('alignment',{alignment:v})),
    pick('목록',[['BULLET_DISC_CIRCLE_SQUARE','글머리표'],['NUMBERED_DECIMAL_ALPHA_ROMAN','번호'],['-','없애기']],v=>bullets(v==='-'?'':v)),
    btn('링크',async()=>{ if(!need()) return; const [a,b]=[open.box.selectionStart,open.box.selectionEnd], u=await ask('연결할 주소 (비우면 링크를 없앱니다)','https://'); if(u!==null&&open){ open.box.setSelectionRange(a,b); style('link',()=>u&&u!=='https://'?{link:{url:u}}:{}); } }),
    btn('표',async()=>{ if(!need()) return; const v=await ask('표 크기 (줄x칸)','3x3'), m=/^\s*(\d+)\s*[xX*]\s*(\d+)\s*$/.exec(v||''); if(m&&open) leave(null,(o,t)=>[{insertTable:{rows:Math.min(50,+m[1]),columns:Math.min(20,+m[2]),location:at(o.start+t.length)}}]); }),
    btn('문단 추가',()=>{ if(open) leave(()=>{ const n=paras.filter(p=>p.start>last)[0]; if(n) edit(n); },(o,v)=>[ins(o.start+v.length,'\n')]); else if(paras.length){ const p=paras[paras.length-1]; last=p.start; leave(()=>edit(paras[paras.length-1]),()=>[ins(p.start+p.real.length,'\n')]); } }),
    btn('문단 삭제',async()=>{ const o=need(); if(!o||!await ask('이 문단을 지울까요?')) return; open=null;
      run('지우는 중',async()=>{ const n=o.real.length+(o.end||o.wall?0:1); if(n) await send([del(o.start,o.start+n)]); await load(); }); }),
    btn('찾아 바꾸기',async()=>{ const f=await ask('찾을 말',''); if(!f) return; const t=await ask('바꿀 말',''); if(t===null) return;
      leave(()=>run('바꾸는 중',async()=>{ const r=await api('POST',DOCS+id+':batchUpdate',{requests:[{replaceAllText:{containsText:{text:f,matchCase:true},replaceText:t}}],writeControl:{requiredRevisionId:doc.revisionId}}); await load(); return (((r.replies||[{}])[0].replaceAllText||{}).occurrencesChanged||0)+'곳을 바꿨습니다'; })); })];
  await run('문서를 여는 중',async()=>{ await letters(); await load(); await editor(id,T.doc,doc.title,async()=>{ if(open&&open.box.value!==open.old&&!await ask('저장하지 않은 문단을 버리고 다시 불러올까요?')) return; await load(); },tools,async()=>{ await leave(); return !open; }); return '문단을 누르면 고칠 수 있습니다'; });
}

/* ------------------------------------------------------------ spreadsheet */
async function sheets(id){
  const ROWS=24, COLS=9; let book, sh, r0=0, c0=0, cur=[0,0], far=[0,0], data=[], was='', cells=[];
  const col=c=>{ let s=''; for(c++;c>0;c=(c-1)/26|0) s=String.fromCharCode(65+(c-1)%26)+s; return s; };
  const a1=(r,c)=>col(c)+(r+1), name=()=>"'"+sh.title.replace(/'/g,"''")+"'!", P=()=>sh.gridProperties||{rowCount:0,columnCount:0};
  const box=()=>[Math.min(cur[0],far[0]),Math.min(cur[1],far[1]),Math.max(cur[0],far[0]),Math.max(cur[1],far[1])];
  const grid=()=>{ const [a,b,c,d]=box(); return {sheetId:sh.sheetId,startRowIndex:a,endRowIndex:c+1,startColumnIndex:b,endColumnIndex:d+1}; };
  const batch=r=>api('POST',SHEETS+id+':batchUpdate',{requests:r});
  const where=el('input',{css:'width:80px',onkeydown:e=>{ if(e.key==='Enter'){ const m=/^\s*([A-Za-z]{1,3})(\d+)\s*$/.exec(where.value); if(m){ let c=0; for(const x of m[1].toUpperCase()) c=c*26+x.charCodeAt(0)-64; commit(()=>move(+m[2]-1,c-1)); } } }});
  const line=el('input',{css:'flex-grow:1;min-width:300px',onkeydown:e=>{
    if(e.key==='Enter'){ e.preventDefault(); commit(()=>{ line.blur(); move(cur[0]+1,cur[1]); }); } else if(e.key==='Tab'){ e.preventDefault(); commit(()=>{ line.blur(); move(cur[0],cur[1]+1); }); }
    else if(e.key==='Escape'){ show(); line.blur(); } }});
  const tabs=el('div',{cls:'row',css:'margin:8px 0'}), table=el('table',{cls:'grid'});
  async function meta(keep){
    book=await api('GET',SHEETS+id+'?fields='+enc('properties.title,sheets.properties')); const l=book.sheets.map(s=>s.properties);
    sh=keep&&l.find(s=>s.sheetId===keep.sheetId)||l.find(s=>!s.hidden)||l[0];
    tabs.textContent=''; for(const s of l) if(!s.hidden) tabs.append(btn(s.title,()=>commit(()=>run('여는 중',async()=>{ sh=s; r0=c0=0; cur=[0,0]; far=[0,0]; await meta(s); })),s.sheetId===sh.sheetId?'on':''));
    tabs.append(btn('+ 시트',async()=>{ const n=await ask('새 시트 이름','시트'+(l.length+1)); if(n) commit(()=>run('만드는 중',async()=>{ const r=await batch([{addSheet:{properties:{title:n}}}]); r0=c0=0; cur=[0,0]; far=[0,0]; await meta(r.replies[0].addSheet.properties); })); }),
      btn('시트 이름',async()=>{ const n=await ask('시트 이름',sh.title); if(n&&n!==sh.title) commit(()=>run('바꾸는 중',async()=>{ await batch([{updateSheetProperties:{properties:{sheetId:sh.sheetId,title:n},fields:'title'}}]); await meta(sh); })); }));
    await load();
  }
  async function load(){
    if(sh.sheetType&&sh.sheetType!=='GRID'){ table.textContent=''; throw new Error('이 시트는 차트 시트라 여기서 볼 수 없습니다'); }
    const f='sheets.data.rowData.values(formattedValue,userEnteredValue,effectiveFormat(backgroundColor,horizontalAlignment,numberFormat.type,textFormat(bold,italic,strikethrough,foregroundColor)))';
    const R=Math.min(r0+ROWS,P().rowCount), C=Math.min(c0+COLS,P().columnCount);
    const d=await api('GET',SHEETS+id+'?ranges='+enc(name()+a1(r0,c0)+':'+a1(R-1,C-1))+'&fields='+enc(f));
    data=(((d.sheets||[])[0]||{}).data||[{}])[0].rowData||[]; draw(R,C);
  }
  const cell=(r,c)=>((data[r-r0]||{}).values||[])[c-c0]||{};
  function draw(R,C){
    const b=el('tbody',{},el('tr',{},el('th',{cls:'n'}),...Array.from({length:C-c0},(_,i)=>el('th',{textContent:col(c0+i)})))); cells=[];
    for(let r=r0;r<R;r++){ const tr=el('tr',{},el('th',{cls:'n',textContent:r+1})), k=[];
      for(let c=c0;c<C;c++){ const v=cell(r,c), f=v.effectiveFormat||{}, t=f.textFormat||{}; let s='';
        if(t.bold) s+='font-weight:700;'; if(t.italic) s+='font-style:italic;'; if(t.strikethrough) s+='text-decoration:line-through;';
        if(t.foregroundColor&&(t.foregroundColor.red||t.foregroundColor.green||t.foregroundColor.blue)) s+='color:'+rgb(t.foregroundColor)+';';
        const g=f.backgroundColor; if(g&&!(g.red===1&&g.green===1&&g.blue===1)) s+='background-color:'+rgb(g)+';';
        const h=f.horizontalAlignment||(v.userEnteredValue&&v.effectiveFormat===undefined&&'numberValue' in v.userEnteredValue?'RIGHT':''); if(h==='RIGHT'||h==='CENTER') s+='text-align:'+h.toLowerCase()+';';
        const td=el('td',{textContent:v.formattedValue||'',css:s,onclick:e=>{ if(e.shiftKey){ far=[r,c]; mark(); } else commit(()=>move(r,c)); },ondblclick:()=>line.focus()}); tr.append(td); k.push(td); }
      b.append(tr); cells.push(k); }
    table.textContent=''; table.append(b); mark(); show();
  }
  function mark(){ const [a,b,c,d]=box(); cells.forEach((k,i)=>k.forEach((t,j)=>{ const r=r0+i,x=c0+j, n=r===cur[0]&&x===cur[1]?'cur':r>=a&&r<=c&&x>=b&&x<=d?'sel':''; if(t.className!==n) t.className=n; }));
    where.value=a===c&&b===d?a1(a,b):a1(a,b)+':'+a1(c,d); }
  /* What the user would type to get the value of the cell */
  function typed(v){ const u=v.userEnteredValue||{}, n=((v.effectiveFormat||{}).numberFormat||{}).type;
    if(u.formulaValue!==undefined) return u.formulaValue; if(u.boolValue!==undefined) return u.boolValue?'TRUE':'FALSE';
    if(u.stringValue!==undefined) return /^\s*[=+'\-\d]/.test(u.stringValue)||/^(true|false)$/i.test(u.stringValue)?"'"+u.stringValue:u.stringValue;
    if(u.numberValue!==undefined) return n&&!/^(NUMBER|TEXT|SCIENTIFIC)$/.test(n)?v.formattedValue||'':String(u.numberValue); return ''; }
  function show(){ const full=typed(cell(cur[0],cur[1])); was=mask(full); line.value=was; line.readOnly=full!==was;
    if(full!==was) say('이 칸에는 입력 칸이 표시할 수 없는 글자(□)가 있어 여기서는 볼 수만 있습니다'); else if(!busy) say(''); }
  async function commit(then){
    if(line.value!==was&&!line.readOnly){ const v=line.value;
      if(!await run('저장하는 중',async()=>{ const g=name()+a1(cur[0],cur[1]); await api('PUT',SHEETS+id+'/values/'+enc(g)+'?valueInputOption=USER_ENTERED',{range:g,majorDimension:'ROWS',values:[[v]]}); was=v; await load(); return '저장했습니다'; })) return; }
    if(then) await then();
  }
  async function move(r,c,extend){
    r=Math.max(0,r); c=Math.max(0,c);
    if(r>=P().rowCount||c>=P().columnCount){ const row=r>=P().rowCount;
      if(!await ask(row?'시트 끝입니다. 행 100개를 더할까요?':'시트 끝입니다. 열 5개를 더할까요?')) return;
      if(!await run('늘리는 중',async()=>{ await batch([{appendDimension:{sheetId:sh.sheetId,dimension:row?'ROWS':'COLUMNS',length:row?100:5}}]); const k=await api('GET',SHEETS+id+'?fields=sheets.properties'); sh=k.sheets.map(s=>s.properties).find(s=>s.sheetId===sh.sheetId); })) return;
      if(r>=P().rowCount||c>=P().columnCount) return; }
    if(extend) far=[r,c]; else cur=[r,c], far=[r,c];
    let R=r0,C=c0; if(r<r0||r>=r0+ROWS) R=Math.max(0,r<r0?r-(r0-r>1?0:ROWS/2|0):r-(ROWS/2|0)); if(c<c0||c>=c0+COLS) C=Math.max(0,c<c0?c:c-COLS+1);
    if(R!==r0||C!==c0){ r0=R; c0=C; await run('불러오는 중',load); } else { mark(); if(!extend) show(); }
  }
  const page=(dr,dc)=>commit(()=>{ const r=Math.max(0,Math.min(P().rowCount-1,cur[0]+dr*ROWS)), c=Math.max(0,Math.min(P().columnCount-1,cur[1]+dc*COLS)); return move(r,c); });
  document.addEventListener('keydown',e=>{
    const t=e.target; if(t&&(t.tagName==='INPUT'||t.tagName==='SELECT')||$('dlg')) return;
    const d={ArrowUp:[-1,0],ArrowDown:[1,0],ArrowLeft:[0,-1],ArrowRight:[0,1],Tab:[0,1]}[e.key];
    if(d){ e.preventDefault(); if(busy) return; const b=e.shiftKey&&e.key!=='Tab', f=b?far:cur, r=f[0]+d[0], c=f[1]+d[1]; if(r>=0&&c>=0&&!(b&&(r>=P().rowCount||c>=P().columnCount))) move(r,c,b); }
    else if(e.key==='PageDown'||e.key==='PageUp'){ e.preventDefault(); if(!busy) page(e.key==='PageDown'?1:-1,0); }
    else if(e.key==='Enter'||e.key==='F2'){ e.preventDefault(); line.focus(); }
    else if(e.key==='Delete'){ e.preventDefault(); clear(); }
    else if(e.ctrlKey&&(e.key==='c'||e.key==='C')){ const [a,b,c,x]=box(); let o=[]; for(let r=a;r<=c;r++){ const l=[]; for(let k=b;k<=x;k++) l.push(cell(r,k).formattedValue||''); o.push(l.join('\t')); } navigator.clipboard.writeText(o.join('\n')); say('복사했습니다'); }
    else if(!e.ctrlKey&&!e.altKey&&e.key.length===1&&!line.readOnly){ line.value=''; line.focus(); }
  });
  const clear=()=>commit(()=>run('지우는 중',async()=>{ const [a,b,c,d]=box(); await api('POST',SHEETS+id+'/values/'+enc(name()+a1(a,b)+':'+a1(c,d))+':clear',{}); await load(); }));
  const look=(fields,f)=>commit(()=>run('바꾸는 중',async()=>{ await batch([{repeatCell:{range:grid(),cell:{userEnteredFormat:f},fields:'userEnteredFormat.'+fields}}]); await load(); }));
  const flip=k=>look('textFormat.'+k,{textFormat:{[k]:!(((cell(cur[0],cur[1]).effectiveFormat||{}).textFormat||{})[k])}});
  const dim=(add,rows)=>commit(async()=>{ const [a,b,c,d]=box(), n=rows?c-a+1:d-b+1; if(!add&&!await ask((rows?'행 ':'열 ')+n+'개를 지울까요?')) return;
    await run(add?'넣는 중':'지우는 중',async()=>{ const range={sheetId:sh.sheetId,dimension:rows?'ROWS':'COLUMNS',startIndex:rows?a:b,endIndex:rows?c+1:d+1};
      await batch([add?{insertDimension:{range,inheritFromBefore:(rows?a:b)>0}}:{deleteDimension:{range}}]); far=cur.slice(); await meta(sh); }); });
  const NUM={plain:{type:'NUMBER',pattern:'0.##########'},comma:{type:'NUMBER',pattern:'#,##0'},pct:{type:'PERCENT',pattern:'0.0%'},won:{type:'CURRENCY',pattern:'"₩"#,##0'},date:{type:'DATE',pattern:'yyyy-mm-dd'},text:{type:'TEXT'}};
  const tools=[btn('굵게',()=>flip('bold')),btn('기울임',()=>flip('italic')),
    pick('글자색',COLORS,v=>look('textFormat.foregroundColor',{textFormat:{foregroundColor:unrgb(v)}})),
    pick('칸 색',FILLS,v=>look('backgroundColor',v==='none'?{}:{backgroundColor:unrgb(v)})),
    pick('정렬',[['LEFT','왼쪽'],['CENTER','가운데'],['RIGHT','오른쪽']],v=>look('horizontalAlignment',{horizontalAlignment:v})),
    pick('숫자 모양',[['plain','숫자'],['comma','1,234'],['pct','12.3%'],['won','원화'],['date','날짜'],['text','글자']],v=>look('numberFormat',{numberFormat:NUM[v]})),
    pick('행/열',[['ar','행 넣기'],['ac','열 넣기'],['dr','행 지우기'],['dc','열 지우기']],v=>dim(v[0]==='a',v[1]==='r')),
    btn('합계',()=>{ const [a,b,c,d]=box(); if(line.readOnly) return; if(a===c&&b===d){ line.value='=SUM('; line.focus(); } else commit(async()=>{ await move(c+1,b); if(cur[0]===c+1&&!line.readOnly){ line.value='=SUM('+a1(a,b)+':'+a1(c,b)+')'; await commit(); } }); }),
    btn('지우기',clear),btn('▲',()=>page(-1,0)),btn('▼',()=>page(1,0)),btn('◀',()=>page(0,-1)),btn('▶',()=>page(0,1))];
  main.append(el('div',{cls:'row',css:'margin:4px 0 8px'},where,line),table,tabs);
  await run('스프레드시트를 여는 중',async()=>{ await letters(); await meta(); await editor(id,T.sheet,book.properties.title,()=>meta(sh),tools,async()=>{ let ok=false; await commit(()=>{ ok=true; }); return ok; }); return '칸을 누르고 바로 입력하세요. Enter: 저장하고 아래로 · Tab: 오른쪽으로 · Shift+화살표: 여러 칸 고르기'; });
}

/* ------------------------------------------------------------ presentation */
async function slides(id){
  let pres, n=0, boxes=[];
  const left=el('div',{cls:'list'}), right=el('div',{css:'flex-grow:1;min-width:0'});
  const send=r=>api('POST',SLIDES+id+':batchUpdate',{requests:r,writeControl:{requiredRevisionId:pres.revisionId}});
  const text=t=>((t||{}).textElements||[]).map(e=>e.textRun?e.textRun.content:e.autoText?OBJ.repeat((e.endIndex||0)-(e.startIndex||0)):'').join('');
  function parts(list,out){ for(const e of list||[]){
    if(e.elementGroup) parts(e.elementGroup.children,out);
    else if(e.shape&&(e.shape.text||e.shape.placeholder||e.shape.shapeType==='TEXT_BOX')) out.push({id:e.objectId,real:text(e.shape.text),label:{TITLE:'제목',CENTERED_TITLE:'제목',SUBTITLE:'부제목',BODY:'본문',SLIDE_NUMBER:'쪽 번호'}[(e.shape.placeholder||{}).type]||'글상자'});
    else if(e.table) e.table.tableRows.forEach((r,y)=>r.tableCells.forEach((c,x)=>out.push({id:e.objectId,cell:{rowIndex:y,columnIndex:x},real:text(c.text),label:'표 '+(y+1)+'줄 '+(x+1)+'칸'}))); }
    return out; }
  const dirty=()=>boxes.some(b=>b.box.value!==b.old);
  async function load(){ pres=await api('GET',SLIDES+id); n=Math.max(0,Math.min(n,(pres.slides||[]).length-1)); draw(); }
  function draw(){
    const l=pres.slides||[]; left.textContent=''; right.textContent=''; boxes=[];
    l.forEach((s,i)=>left.append(el('div',{cls:i===n?'on':'',textContent:(i+1)+'. '+((parts(s.pageElements,[]).find(p=>p.real.trim())||{}).real||'(글 없음)').trim().slice(0,40),onclick:()=>leave(()=>{ n=i; draw(); })})));
    const s=l[n]; if(!s){ right.append('슬라이드가 없습니다. "새 슬라이드"를 누르세요'); return; }
    const pic=el('div',{css:'min-height:60px;color:#5f6368',textContent:'미리 보기를 불러오는 중'}); right.append(pic);
    api('GET',SLIDES+id+'/pages/'+enc(s.objectId)+'/thumbnail?thumbnailProperties.thumbnailSize=LARGE').then(t=>{ pic.textContent=''; pic.append(el('img',{src:t.contentUrl,css:'width:100%;max-width:800px;border:1px solid #dadce0'})); },e=>{ pic.textContent='미리 보기를 받지 못했습니다: '+e.message; });
    const add=(p,label)=>{ p.real=p.real.replace(/\n$/,''); p.old=mask(p.real); p.box=el('textarea',{value:p.old,rows:Math.min(10,Math.max(1,p.old.split('\n').length)+(p.old.length>90?1:0))}); boxes.push(p); right.append(el('div',{cls:'box'},el('b',{textContent:label||p.label}),p.box)); };
    parts(s.pageElements,[]).forEach(p=>add(p));
    const np=(s.slideProperties||{}).notesPage, nid=np&&(np.notesProperties||{}).speakerNotesObjectId;
    if(nid) add({id:nid,real:text((((np.pageElements||[]).find(e=>e.objectId===nid)||{}).shape||{}).text)},'발표자 노트');
  }
  async function save(extra,label){
    return run(label||'저장하는 중',async()=>{ let r=[];
      for(const b of boxes) if(b.box.value!==b.old){ const at=x=>Object.assign({objectId:b.id},b.cell?{cellLocation:b.cell}:{},x);
        r=r.concat(edits(await checked(b.real,b.old,b.box.value.replace(/\r/g,'')),0,0,(i,t)=>({insertText:at({insertionIndex:i,text:t})}),(x,y)=>({deleteText:at({textRange:{type:'FIXED_RANGE',startIndex:x,endIndex:y}})}))); }
      if(extra) r=r.concat(extra); if(r.length) await send(r); await load(); return '저장했습니다'; });
  }
  async function leave(then){ if(dirty()&&!await save()) return; then(); }
  const here=()=>(pres.slides||[])[n], uid=()=>'jg_'+Date.now().toString(36)+Math.random().toString(36).slice(2,8);
  const tools=[btn('저장',()=>save(),'main'),
    pick('새 슬라이드',[['TITLE_AND_BODY','제목과 본문'],['TITLE','표지'],['SECTION_HEADER','구역 제목'],['TITLE_AND_TWO_COLUMNS','두 단'],['TITLE_ONLY','제목만'],['BLANK','빈 화면']],async v=>{ const k=here()?n+1:0; if(await save([{createSlide:{insertionIndex:k,slideLayoutReference:{predefinedLayout:v}}}],'만드는 중')){ n=k; draw(); } }),
    btn('복제',async()=>{ if(here()&&await save([{duplicateObject:{objectId:here().objectId}}],'복제하는 중')){ n++; draw(); } }),
    btn('슬라이드 삭제',async()=>{ const s=here(); if(!s||!await ask((n+1)+'번 슬라이드를 지울까요?')) return; run('지우는 중',async()=>{ await send([{deleteObject:{objectId:s.objectId}}]); await load(); }); }),
    btn('위로',async()=>{ if(n>0&&await save([{updateSlidesPosition:{slideObjectIds:[here().objectId],insertionIndex:n-1}}],'옮기는 중')){ n--; draw(); } }),
    btn('아래로',async()=>{ if(n<pres.slides.length-1&&await save([{updateSlidesPosition:{slideObjectIds:[here().objectId],insertionIndex:n+2}}],'옮기는 중')){ n++; draw(); } }),
    btn('글상자 넣기',async()=>{ const s=here(), t=s&&await ask('글상자에 넣을 글',''); if(!t) return; const o=uid(), e=(v)=>({magnitude:v,unit:'EMU'});
      save([{createShape:{objectId:o,shapeType:'TEXT_BOX',elementProperties:{pageObjectId:s.objectId,size:{width:e(4000000),height:e(600000)},transform:{scaleX:1,scaleY:1,translateX:900000,translateY:900000,unit:'EMU'}}}},{insertText:{objectId:o,text:t}}],'넣는 중'); })];
  main.append(el('div',{cls:'slides'},left,right));
  await run('프레젠테이션을 여는 중',async()=>{ await letters(); await load(); await editor(id,T.slide,pres.title,async()=>{ if(dirty()&&!await ask('저장하지 않은 글을 버리고 다시 불러올까요?')) return; await load(); },tools,async()=>!dirty()||save()); return '글을 고친 뒤 "저장"을 누르세요. 다른 슬라이드로 옮겨도 저장됩니다'; });
}

if(Q.get('doc')) docs(Q.get('doc')); else if(Q.get('sheet')) sheets(Q.get('sheet')); else if(Q.get('slide')) slides(Q.get('slide'));
else if(Q.get('office')) start(async()=>{ const id=Q.get('office'), f=await api('GET',DRIVE+'/'+id+'?supportsAllDrives=true&fields=name,mimeType');
  if(OFFICE[f.mimeType]) return office(id,f.name,f.mimeType);
  if(VIEW[f.mimeType]) return go(VIEW[f.mimeType]+'='+id);
  if(f.mimeType===T.folder) return go('folder='+id);
  throw new Error('이 형식은 여기서 열 수 없습니다. 드라이브 목록에서 받을 수 있습니다'); });
else start(drive);
function start(f){ f().catch(e=>e.login?login(e.message):say(e.message||String(e),true)); }
