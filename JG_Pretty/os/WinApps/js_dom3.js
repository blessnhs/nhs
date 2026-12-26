/* js_dom3.js - third part of js_dom.js, put behind js_dom2.js by js_dom_make.py: requests that run beside the page (fetch,
 * XMLHttpRequest, WebSocket, EventSource), text encodings, databases, XPath, ciphers and compression */
var dec0=g.__dec, enc0=g.__enc, zip0=g.__zip, aes0=g.__aes, sha0=g.__sha, net0=g.__net;
['__dec','__enc','__zip','__aes','__sha','__net'].forEach(function(k){ delete g[k]; });
function hide(o,m){ for(var k in m) Object.defineProperty(o,k,{value:m[k],writable:true,configurable:true,enumerable:false}); return o; }
function bad(m,n){ return new DOMException(m,n); }

/* ---- text encodings */
var LABELS={'utf-8':0,utf8:0,'unicode-1-1-utf-8':0,'windows-1252':1,'iso-8859-1':1,latin1:1,ascii:1,'us-ascii':1,'iso8859-1':1,cp1252:1,l1:1,'euc-kr':2,'ks_c_5601-1987':2,ksc5601:2,'ks_c_5601':2,korean:2,cseuckr:2,'windows-949':2,cp949:2,'utf-16':3,'utf-16le':3,'utf-16be':4};
var ENCODINGS=['utf-8','windows-1252','euc-kr','utf-16le','utf-16be'];
function encodingOf(l){ l=String(l).trim().toLowerCase(); return Object.prototype.hasOwnProperty.call(LABELS,l)?LABELS[l]:-1; }
class TextDecoder{
  constructor(l,o){ var k=encodingOf(l===undefined?'utf-8':l); if(k<0) throw new RangeError("Failed to construct 'TextDecoder': The encoding label provided ('"+l+"') is invalid."); o=o||{}; hide(this,{_k:k,_r:null,_bom:false,_e:ENCODINGS[k],_f:!!o.fatal,_i:!!o.ignoreBOM}); }
  get encoding(){ return this._e; } get fatal(){ return this._f; } get ignoreBOM(){ return this._i; }
  decode(b,o){
    b=b===undefined?new Uint8Array(0):b instanceof ArrayBuffer?new Uint8Array(b):ArrayBuffer.isView(b)?new Uint8Array(b.buffer,b.byteOffset,b.byteLength):null; if(!b) throw new TypeError("Failed to execute 'decode' on 'TextDecoder': The provided value is not of type '(ArrayBuffer or ArrayBufferView)'.");
    var k=this._k, more=!!(o&&o.stream), n, cut=0;
    if(this._r){ var j=new Uint8Array(this._r.length+b.length); j.set(this._r); j.set(b,this._r.length); b=j; this._r=null; }
    if(more){ n=b.length;
      if(k===0){ for(var i=1;i<=3&&i<=n;i++){ var c=b[n-i]; if(c>=0xC0){ if((c>=0xF0?4:c>=0xE0?3:2)>i) cut=i; break; } if(c<0x80) break; } }
      else if(k===2){ for(i=0;i<n;i++) if(b[i]>=0x81){ if(i+1===n) cut=1; else i++; } }
      else if(k>2) cut=n&1;
      if(cut){ this._r=b.slice(n-cut); b=b.subarray(0,n-cut); } }
    if(!this._bom&&b.length){ if(!this._i&&((k===0&&b[0]===0xEF&&b[1]===0xBB&&b[2]===0xBF)||(k===3&&b[0]===0xFF&&b[1]===0xFE)||(k===4&&b[0]===0xFE&&b[1]===0xFF))) b=b.subarray(k===0?3:2); this._bom=true; }
    if(!more) this._bom=false;
    var s=dec0(b,k,this._f); if(s===null) throw new TypeError("Failed to execute 'decode' on 'TextDecoder': The encoded data was not valid."); return s;
  }
}
class TextEncoder{ get encoding(){ return 'utf-8'; } encode(s){ return new Uint8Array(enc0(s===undefined?'':String(s))); }
  encodeInto(s,d){ s=String(s); var r=0, w=0; for(var c of s){ var b=new Uint8Array(enc0(c)); if(w+b.length>d.length) break; d.set(b,w); w+=b.length; r+=c.length; } return {read:r,written:w}; } }
utf8=function(s){ return new Uint8Array(enc0(String(s))); }; text8=function(b){ return dec0(b,0,false); };

/* ---- requests. What happens comes in through __netev(number, what, status, headers, address, bytes): 0 failed, 1 head, 2 data, 3 end */
var netNo=0, netOn=new Map();
hide(g,{__netev:function(id,what,status,h,u,b){ var f=netOn.get(id); if(!f) return; if(what===0||what===3) netOn.delete(id); try{ f(what,status,h,u,b); }catch(e){ report(e); } }});
var N_STREAM=1, N_SOCKET=2, N_NOCORS=4, N_MANUAL=8, N_ERROR=16;
function netGo(m,u,h,b,flags,f){
  var id=++netNo; netOn.set(id,f);
  if(/^(blob|data):/i.test(u)){ st(function(){ if(!netOn.has(id)) return; var r; try{ r=http('GET',u,'',''); }catch(e){} g.__netev(id,r&&r.status?3:0,r?r.status:0,r?r.headers:'',u,r&&r.bytes?r.bytes.slice().buffer:new ArrayBuffer(0)); },0); }
  else if(!net0(0,id,m,u,h,b,flags)) st(function(){ g.__netev(id,0,0,'','Failed to fetch',new ArrayBuffer(0)); },0);
  return id;
}
function netStop(id){ if(netOn.delete(id)) net0(1,id); }
function headText(s){ var l=[]; String(s||'').split(/\r?\n/).forEach(function(x){ var c=x.indexOf(':'); if(c>0) l.push([x.slice(0,c).trim().toLowerCase(),x.slice(c+1).trim()]); }); return l; }
var REASON={200:'OK',201:'Created',202:'Accepted',204:'No Content',206:'Partial Content',301:'Moved Permanently',302:'Found',304:'Not Modified',400:'Bad Request',401:'Unauthorized',403:'Forbidden',404:'Not Found',405:'Method Not Allowed',409:'Conflict',410:'Gone',413:'Payload Too Large',422:'Unprocessable Content',429:'Too Many Requests',500:'Internal Server Error',502:'Bad Gateway',503:'Service Unavailable',504:'Gateway Timeout'};

class FormData{
  constructor(f,by){ hide(this,{p:[]}); if(f===undefined) return; if(!(f instanceof HTMLFormElement)) throw new TypeError("Failed to construct 'FormData': parameter 1 is not of type 'HTMLFormElement'.");
    for(var e of f.elements){ var t=e.type; if(!e.name||e.disabled||(e.closest&&e.closest('fieldset[disabled]'))) continue; if(t==='submit'||t==='button'||t==='reset'||t==='image'){ if(e===by) this.append(e.name,e.value); continue; } if((t==='checkbox'||t==='radio')&&!e.checked) continue;
      if(t==='file'){ var l=e.files; if(l&&l.length) for(var x of l) this.append(e.name,x); else this.append(e.name,new File([],'',{type:'application/octet-stream'})); continue; }
      if(e.nodeName==='SELECT'){ for(var o of e.options) if(o.selected&&!o.disabled) this.append(e.name,o.value); continue; } if(e.nodeName==='FIELDSET'||e.nodeName==='OUTPUT'||e.nodeName==='OBJECT') continue; this.append(e.name,e.value); }
    var ev=new FormDataEvent('formdata',{formData:this,bubbles:true}); dispatch(f,ev); }
  append(k,v,n){ this.p.push([String(k),v instanceof Blob?(v instanceof File&&n===undefined?v:new File([v],n===undefined?'blob':String(n),{type:v.type})):String(v)]); }
  set(k,v,n){ k=String(k); var i=this.p.findIndex(function(p){ return p[0]===k; }); if(i<0) return this.append(k,v,n); this.p=this.p.filter(function(p,j){ return p[0]!==k||j===i; }); var t=new FormData(); t.append(k,v,n); this.p[i]=t.p[0]; }
  get(k){ k=String(k); var x=this.p.find(function(p){ return p[0]===k; }); return x?x[1]:null; } getAll(k){ k=String(k); return this.p.filter(function(p){ return p[0]===k; }).map(function(p){ return p[1]; }); }
  has(k){ k=String(k); return this.p.some(function(p){ return p[0]===k; }); } delete(k){ k=String(k); this.p=this.p.filter(function(p){ return p[0]!==k; }); }
  forEach(f,t){ this.p.slice().forEach(function(p){ f.call(t,p[1],p[0],this); },this); } entries(){ return this.p.map(function(p){ return p.slice(); })[Symbol.iterator](); } keys(){ return this.p.map(function(p){ return p[0]; })[Symbol.iterator](); } values(){ return this.p.map(function(p){ return p[1]; })[Symbol.iterator](); }
  [Symbol.iterator](){ return this.entries(); }
}
class FormDataEvent extends Event{ constructor(t,o){ super(t,o); this.formData=o&&o.formData; } }
function join(l){ var n=0, at=0; l.forEach(function(x){ n+=x.length; }); if(l.length===1) return l[0]; var r=new Uint8Array(n); l.forEach(function(x){ r.set(x,at); at+=x.length; }); return r; }
/* What is sent for a body: {b: bytes, t: type} */
function bodyOf(b){
  if(b===undefined||b===null) return {b:null,t:''};
  if(b instanceof FormData){
    var m='----WebKitFormBoundary'+Array.from(g.crypto.getRandomValues(new Uint8Array(16)),function(x){ return 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789AB'[x&63]; }).join(''), a=[], q=function(s){ return s.replace(/\r?\n/g,'%0D%0A').replace(/"/g,'%22'); };
    b.p.forEach(function(p){ var h='--'+m+'\r\nContent-Disposition: form-data; name="'+q(p[0])+'"'; if(p[1] instanceof Blob) a.push(utf8(h+'; filename="'+q(p[1].name)+'"\r\nContent-Type: '+(p[1].type||'application/octet-stream')+'\r\n\r\n'),p[1]._b,utf8('\r\n')); else a.push(utf8(h+'\r\n\r\n'+p[1].replace(/\r?\n/g,'\r\n')+'\r\n')); });
    a.push(utf8('--'+m+'--\r\n')); return {b:join(a),t:'multipart/form-data; boundary='+m};
  }
  if(b instanceof g.URLSearchParams) return {b:utf8(b),t:'application/x-www-form-urlencoded;charset=UTF-8'};
  if(b instanceof Blob) return {b:b._b,t:b.type}; if(b instanceof ArrayBuffer) return {b:new Uint8Array(b.slice(0)),t:''}; if(ArrayBuffer.isView(b)) return {b:new Uint8Array(b.buffer.slice(b.byteOffset,b.byteOffset+b.byteLength)),t:''};
  if(b instanceof Document) return {b:utf8(new XMLSerializer().serializeToString(b)),t:'text/html;charset=UTF-8'};
  return {b:utf8(b),t:'text/plain;charset=UTF-8'};
}
function parseForm(b,type){
  var f=new FormData(); if(/^application\/x-www-form-urlencoded/i.test(type)){ new g.URLSearchParams(text8(b)).forEach(function(v,k){ f.append(k,v); }); return f; }
  var m=/^multipart\/form-data.*boundary="?([^";]+)/i.exec(type); if(!m) throw new TypeError('Failed to fetch');
  var s=latin(b), l=s.split('--'+m[1]); l.slice(1,-1).forEach(function(p){ var i=p.indexOf('\r\n\r\n'), h=text8(btes(p.slice(0,i))), v=p.slice(i+4,-2), n=/ name="([^"]*)"/i.exec(h), fn=/ filename="([^"]*)"/i.exec(h), t=/content-type:\s*([^\r\n]+)/i.exec(h); if(!n) return; if(fn) f.append(n[1],new File([btes(v)],fn[1],{type:t?t[1]:''})); else f.append(n[1],text8(btes(v))); });
  return f;
}
function btes(s){ var b=new Uint8Array(s.length); for(var i=0;i<s.length;i++) b[i]=s.charCodeAt(i); return b; }

var TOKEN=/^[!#$%&'*+\-.^_`|~0-9A-Za-z]+$/;
class Headers{
  constructor(i){ hide(this,{m:new Map()}); if(i===undefined||i===null) return; if(typeof i!=='object') throw new TypeError("Failed to construct 'Headers': The provided value is not of type '(record<ByteString, ByteString> or sequence<sequence<ByteString>>)'.");
    var s=this; if(typeof i[Symbol.iterator]==='function') for(var p of i){ p=Array.from(p); if(p.length!==2) throw new TypeError("Failed to construct 'Headers': Invalid value"); s.append(p[0],p[1]); } else Object.keys(i).forEach(function(k){ s.append(k,i[k]); }); }
  _n(k){ k=String(k); if(!TOKEN.test(k)) throw new TypeError("Failed to execute 'append' on 'Headers': Invalid name"); return k.toLowerCase(); } _v(v){ v=String(v).replace(/^[\t\n\r ]+|[\t\n\r ]+$/g,''); if(/[\0\r\n]/.test(v)) throw new TypeError("Failed to execute 'append' on 'Headers': Invalid value"); return v; }
  append(k,v){ k=this._n(k); v=this._v(v); if(this.m.has(k)) this.m.get(k).push(v); else this.m.set(k,[v]); } set(k,v){ this.m.set(this._n(k),[this._v(v)]); } get(k){ var v=this.m.get(this._n(k)); return v?v.join(', '):null; } has(k){ return this.m.has(this._n(k)); } delete(k){ this.m.delete(this._n(k)); } getSetCookie(){ return (this.m.get('set-cookie')||[]).slice(); }
  _l(){ var l=[]; this.m.forEach(function(v,k){ if(k==='set-cookie') v.forEach(function(x){ l.push([k,x]); }); else l.push([k,v.join(', ')]); }); return l.sort(function(a,b){ return a[0]<b[0]?-1:a[0]>b[0]?1:0; }); }
  forEach(f,t){ this._l().forEach(function(p){ f.call(t,p[1],p[0],this); },this); } entries(){ return this._l()[Symbol.iterator](); } keys(){ return this._l().map(function(p){ return p[0]; })[Symbol.iterator](); } values(){ return this._l().map(function(p){ return p[1]; })[Symbol.iterator](); } [Symbol.iterator](){ return this.entries(); }
}
/* Request and Response: _y bytes, or _s a stream */
function takeBody(o,b,kind){ var x; hide(o,{_y:null,_s:null,_u:false}); if(b===undefined||b===null) return ''; if(b instanceof ReadableStream){ o._s=b; return ''; } x=bodyOf(b); o._y=x.b; return x.t; }
class Body{
  get bodyUsed(){ return this._u; }
  get body(){ var y=this._y, o=this; if(!this._s&&y) this._s=new ReadableStream({start:function(c){ if(y.length) c.enqueue(y.slice()); c.close(); }}); return this._s||null; }
  _all(){ var o=this; if(o._u||(o._s&&o._s.locked)) return Promise.reject(new TypeError('body stream already read')); if(o._y||o._s) o._u=true;
    if(o._y) return Promise.resolve(o._y); if(!o._s) return Promise.resolve(new Uint8Array(0));
    var r=o._s.getReader(), l=[]; return (function f(){ return r.read().then(function(x){ if(x.done) return l.length?join(l):new Uint8Array(0); l.push(x.value instanceof Uint8Array?x.value:bytesOf(x.value)); return f(); }); })(); }
  text(){ return this._all().then(function(b){ return new TextDecoder().decode(b); }); } json(){ return this.text().then(function(s){ return JSON.parse(s); }); }
  arrayBuffer(){ return this._all().then(function(b){ return b.slice().buffer; }); } bytes(){ return this._all().then(function(b){ return b.slice(); }); }
  blob(){ var t=this.headers.get('content-type')||''; return this._all().then(function(b){ return new Blob([b],{type:t}); }); }
  formData(){ var t=this.headers.get('content-type')||''; return this._all().then(function(b){ return parseForm(b,t); }); }
  _copy(o){ if(this._u||(this._s&&this._s.locked)) throw new TypeError('body is already used'); if(this._y) o._y=this._y; else if(this._s){ var t=this._s.tee(); this._s=t[0]; o._s=t[1]; } return o; }
}
class Response extends Body{
  constructor(b,o){ super(); o=o||{}; var s=o.status===undefined?200:Number(o.status), t; if(s<200||s>599) throw new RangeError("Failed to construct 'Response': The status provided ("+o.status+") is outside the range [200, 599]."); if(b!==undefined&&b!==null&&(s===204||s===205||s===304)) throw new TypeError("Failed to construct 'Response': Response with null body status cannot have body");
    hide(this,{_t:s,_x:o.statusText===undefined?'':String(o.statusText),_h:new Headers(o.headers),_a:'',_k:'default',_r:false}); t=takeBody(this,b); if(t&&!this._h.has('content-type')) this._h.set('content-type',t); }
  get status(){ return this._t; } get statusText(){ return this._x; } get ok(){ return this._t>=200&&this._t<300; } get headers(){ return this._h; } get url(){ return this._a; } get type(){ return this._k; } get redirected(){ return this._r; }
  clone(){ var r=new Response(null,{statusText:this._x,headers:this._h}); this._copy(r); r._t=this._t; r._a=this._a; r._k=this._k; r._r=this._r; return r; }
  static json(d,o){ var s=JSON.stringify(d); if(s===undefined) throw new TypeError("Failed to execute 'json' on 'Response': The data is not JSON serializable"); o=Object.assign({},o); o.headers=new Headers(o.headers); if(!o.headers.has('content-type')) o.headers.set('content-type','application/json'); return new Response(s,o); }
  static error(){ var r=new Response(); r._t=0; r._k='error'; return r; } static redirect(u,s){ s=s===undefined?302:s; if([301,302,303,307,308].indexOf(s)<0) throw new RangeError('Invalid status code'); var r=new Response(null,{headers:{location:abs(u)}}); r._t=s; return r; }
}
class Request extends Body{
  constructor(u,o){ super(); o=o||{}; var q=u instanceof Request?u:null, a=q?q.url:abs(String(u)), m=String(o.method||q&&q.method||'GET'), U=m.toUpperCase(), t; if(!TOKEN.test(m)) throw new TypeError("Failed to construct 'Request': '"+m+"' is not a valid HTTP method."); if(/^(CONNECT|TRACE|TRACK)$/.test(U)) throw new TypeError("Failed to construct 'Request': '"+m+"' HTTP method is unsupported."); if(/^(GET|HEAD|POST|PUT|DELETE|OPTIONS)$/.test(U)) m=U;
    if(!q&&!/^[a-z][a-z0-9+.-]*:/i.test(a)) throw new TypeError("Failed to construct 'Request': Failed to parse URL from "+u); if(/^https?:\/\/[^\/]*@/i.test(a)) throw new TypeError("Failed to construct 'Request': Request cannot be constructed from a URL that includes credentials: "+u);
    if((m==='GET'||m==='HEAD')&&o.body!==undefined&&o.body!==null) throw new TypeError("Failed to construct 'Request': Request with GET/HEAD method cannot have body.");
    var s=this, d={mode:'cors',credentials:'same-origin',cache:'default',redirect:'follow',referrer:'about:client',referrerPolicy:'',integrity:'',keepalive:false,destination:'',duplex:'half'}; hide(s,{_m:m,_a:a,_h:new Headers(o.headers!==undefined?o.headers:q?q.headers:undefined),_g:o.signal!==undefined?o.signal:q?q.signal:null,_o:{}});
    Object.keys(d).forEach(function(k){ s._o[k]=o[k]!==undefined?o[k]:q?q._o[k]:d[k]; }); if(!s._g) s._g=new AbortController().signal;
    t=takeBody(s,o.body); if(t&&!s._h.has('content-type')) s._h.set('content-type',t); if(q&&o.body===undefined&&(q._y||q._s)){ q._copy(s); q._u=true; } }
  get method(){ return this._m; } get url(){ return this._a; } get headers(){ return this._h; } get signal(){ return this._g; } clone(){ var r=new Request(this._a,Object.assign({},this._o,{method:this._m,headers:this._h,signal:this._g})); return this._copy(r); }
}
['mode','credentials','cache','redirect','referrer','referrerPolicy','integrity','keepalive','destination','duplex'].forEach(function(k){ Object.defineProperty(Request.prototype,k,{configurable:true,enumerable:true,get:function(){ return this._o[k]; }}); });
function headLines(h,cred){ var s='\u0001cred='+cred+'\r\n'; h.forEach(function(v,k){ s+=k+': '+v+'\r\n'; }); return s; }
function fetch(u,o){
  return new Promise(function(ok,no){
    var q=new Request(u,o), sig=q.signal, id=0, ctl=null, why=function(){ return sig.reason!==undefined?sig.reason:bad('The user aborted a request.','AbortError'); }, over=false;
    if(sig.aborted) return no(why());
    var gone=function(){ if(over) return; over=true; netStop(id); no(why()); if(ctl) ctl.error(why()); }; add(sig,'abort',gone,{once:true});
    var end=function(){ over=true; del(sig,'abort',gone); };
    q._all().then(function(body){
      if(over) return; var f=N_STREAM|(q.mode==='no-cors'?N_NOCORS:0)|(q.redirect==='manual'?N_MANUAL:q.redirect==='error'?N_ERROR:0), h=new Headers(q.headers); if(q.cache==='no-store'||q.cache==='reload'){ h.set('pragma','no-cache'); h.set('cache-control','no-cache'); }
      id=netGo(q.method,q.url,headLines(h,q.credentials),body.length||!/^(GET|HEAD)$/.test(q.method)?body:null,f,function(what,status,hd,url,b){
        if(what===0){ end(); if(ctl) ctl.error(new TypeError('network error')); else{ console.error('fetch '+q.url+': '+url); no(new TypeError('Failed to fetch')); } return; }
        if(what===2){ if(ctl) ctl.enqueue(new Uint8Array(b)); return; }
        if(what===3&&ctl){ end(); ctl.close(); return; }
        var r=new Response(); r._t=status<0?0:status; r._x=REASON[status]||''; r._a=url; r._r=url!==q.url.replace(/#.*$/,''); r._k=status===-1?'opaqueredirect':status===-2?'opaque':!/^https?:/i.test(url)||originOf(url)===g.location.origin?'basic':'cors';
        headText(hd).forEach(function(p){ try{ r._h.append(p[0],p[1]); }catch(e){} });
        if(what===1&&q.method!=='HEAD'&&status!==204) r._s=new ReadableStream({start:function(c){ ctl=c; },cancel:function(){ end(); netStop(id); }}); else{ end(); if(status>0&&status!==204&&q.method!=='HEAD') r._y=new Uint8Array(b); }
        ok(r);
      });
    },function(e){ end(); no(e); });
  });
}
function originOf(u){ var m=/^([a-z][a-z0-9+.-]*:)\/\/([^\/?#]*)/i.exec(u); return m?(m[1]+'//'+m[2]).toLowerCase():'null'; }
function request(m,u,b,h,cred){ var x=bodyOf(b), l=new Headers(h||undefined); if(x.t&&!l.has('content-type')) l.set('content-type',x.t); var r=http(m,abs(u),headLines(l,cred),x.b?text8(x.b):''); return {status:r.status,body:r.body||'',headers:headText(r.headers)}; }

class XMLHttpRequestEventTarget extends EventTarget{} handlers(XMLHttpRequestEventTarget,'loadstart progress abort error load timeout loadend');
class XMLHttpRequestUpload extends XMLHttpRequestEventTarget{}
class XMLHttpRequest extends XMLHttpRequestEventTarget{
  constructor(){ super(); hide(this,{_s:0,_c:0,_x:'',_a:'',_t:'',_f:[],_h:null,_p:[],_n:0,_id:0,_to:0,_tm:0,_res:undefined,_mime:'',_sent:false,_wc:false}); this.upload=new XMLHttpRequestUpload(); }
  get readyState(){ return this._s; } get status(){ return this._c; } get statusText(){ return this._x; } get responseURL(){ return this._a; }
  get timeout(){ return this._to; } set timeout(v){ this._to=Number(v)||0; } get withCredentials(){ return this._wc; } set withCredentials(v){ if(this._s>1||this._sent) throw bad('The value may only be set if the object\'s state is UNSENT or OPENED.','InvalidStateError'); this._wc=!!v; }
  get responseType(){ return this._t; } set responseType(v){ v=String(v); if(['','text','json','arraybuffer','blob','document'].indexOf(v)<0) return; if(this._s>2) throw bad('The response type cannot be set if the object\'s state is LOADING or DONE.','InvalidStateError'); this._t=v; }
  _bytes(){ if(this._p.length>1) this._p=[join(this._p)]; return this._p[0]||new Uint8Array(0); }
  _cs(){ var m=/charset\s*=\s*"?([^";\s]+)/i.exec(this._mime||this.getResponseHeader('content-type')||''), k=m?encodingOf(m[1]):0; return ENCODINGS[k<0?0:k]; }
  get responseText(){ if(this._t&&this._t!=='text') throw bad("Failed to read the 'responseText' property from 'XMLHttpRequest': The value is only accessible if the object's 'responseType' is '' or 'text' (was '"+this._t+"').",'InvalidStateError'); if(this._s<3) return ''; if(this._txt===undefined||this._tn!==this._n){ hide(this,{_txt:new TextDecoder(this._cs()).decode(this._bytes()),_tn:this._n}); } return this._txt; }
  get response(){ if(!this._t||this._t==='text') return this.responseText; if(this._s!==4||this._err) return null; if(this._res!==undefined) return this._res; var b=this._bytes(), r=null;
    if(this._t==='arraybuffer') r=b.slice().buffer; else if(this._t==='blob') r=new Blob([b],{type:this._mime||this.getResponseHeader('content-type')||'text/xml'}); else if(this._t==='json') try{ r=JSON.parse(new TextDecoder().decode(b)); }catch(e){ r=null; } else if(this._t==='document') r=this._doc(); this._res=r; return r; }
  _doc(){ var t=(this._mime||this.getResponseHeader('content-type')||'text/xml').split(';')[0].trim().toLowerCase(), s; if(!/xml$|^text\/html$/.test(t)||(t==='text/html'&&!this._t)) return null; s=new TextDecoder(this._cs()).decode(this._bytes()); var d=new DOMParser2().parseFromString(s,t==='text/html'?t:'application/xml'); return d&&d.querySelector&&d.querySelector('parsererror')?null:d; }
  get responseXML(){ if(this._t&&this._t!=='document') throw bad("The value is only accessible if the object's 'responseType' is '' or 'document'.",'InvalidStateError'); if(this._s!==4||this._err) return null; if(this._xd===undefined) hide(this,{_xd:this._doc()}); return this._xd; }
  open(m,u,a){ m=String(m); if(!TOKEN.test(m)) throw bad("'"+m+"' is not a valid HTTP method.",'SyntaxError'); if(/^(connect|trace|track)$/i.test(m)) throw bad("'"+m+"' HTTP method is unsupported.",'SecurityError'); netStop(this._id); this._m=/^(get|head|post|put|delete|options)$/i.test(m)?m.toUpperCase():m; this._u=abs(String(u)); this._async=a===undefined||!!a; this._h=new Headers(); this._f=[]; this._p=[]; this._c=0; this._x=this._a=''; this._res=this._xd=this._txt=undefined; this._err=this._sent=false; this._n++; if(this._s!==1){ this._go(1); } }
  setRequestHeader(k,v){ if(this._s!==1||this._sent) throw bad("Failed to execute 'setRequestHeader' on 'XMLHttpRequest': The object's state must be OPENED.",'InvalidStateError'); this._h.append(k,v); } overrideMimeType(t){ this._mime=String(t); }
  getAllResponseHeaders(){ if(this._s<2||this._err) return ''; var h=new Map(); this._f.forEach(function(p){ h.set(p[0],h.has(p[0])?h.get(p[0])+', '+p[1]:p[1]); }); return Array.from(h).sort(function(a,b){ return a[0]<b[0]?-1:1; }).map(function(p){ return p[0]+': '+p[1]+'\r\n'; }).join(''); }
  getResponseHeader(k){ if(this._s<2||this._err) return null; k=String(k).toLowerCase(); var v=this._f.filter(function(p){ return p[0]===k; }).map(function(p){ return p[1]; }); return v.length?v.join(', '):null; }
  _go(s){ this._s=s; dispatch(this,new Event('readystatechange')); }
  _say(t,o){ var n=this._got||0, all=Number(this._len)||0; dispatch(o||this,new ProgressEvent(t,{lengthComputable:!!all,loaded:n,total:all})); }
  _fail(t){ g.clearTimeout(this._tm); this._sent=false; this._err=true; this._p=[]; this._c=0; this._x=this._a=''; this._got=0; this._len=0; this._go(4); if(this._upl){ this._upl=false; this._say(t,this.upload); this._say('loadend',this.upload); } this._say(t); this._say('loadend'); }
  abort(){ netStop(this._id); if((this._s===1&&this._sent)||this._s===2||this._s===3) this._fail('abort'); if(this._s===4) this._s=0; }
  send(b){
    if(this._s!==1||this._sent) throw bad("Failed to execute 'send' on 'XMLHttpRequest': The object's state must be OPENED.",'InvalidStateError');
    var x=this, n=x._n, y=/^(GET|HEAD)$/.test(x._m)?{b:null,t:''}:bodyOf(b), h=x._h, cred=x._wc?'include':'same-origin'; if(y.t&&!h.has('content-type')) h.set('content-type',y.t); if(!h.has('accept')) h.set('accept','*/*'); x._sent=true; x._got=0; x._len=0;
    var head=function(status,hd,url){ x._c=status; x._x=REASON[status]||''; x._a=url; x._f=headText(hd); x._len=x.getResponseHeader('content-encoding')?0:Number(x.getResponseHeader('content-length'))||0; if(x._upl){ x._upl=false; dispatch(x.upload,new ProgressEvent('progress',{lengthComputable:true,loaded:y.b.length,total:y.b.length})); dispatch(x.upload,new ProgressEvent('load',{lengthComputable:true,loaded:y.b.length,total:y.b.length})); dispatch(x.upload,new ProgressEvent('loadend',{lengthComputable:true,loaded:y.b.length,total:y.b.length})); } x._s=2; x._f=headText(hd); dispatch(x,new Event('readystatechange')); };
    if(!x._async){ var r=http(x._m,x._u,headLines(h,cred),y.b?text8(y.b):''); if(!r.status){ x._err=true; x._s=4; throw bad("Failed to execute 'send' on 'XMLHttpRequest': Failed to load '"+x._u+"'.",'NetworkError'); } x._c=r.status; x._x=REASON[r.status]||''; x._a=x._u; x._f=headText(r.headers); x._s=2; x._f=headText(r.headers); x._p=[r.bytes||utf8(r.body||'')]; x._sent=false; x._go(4); x._say('load'); x._say('loadend'); return; }
    x._upl=!!(y.b&&y.b.length); x._say('loadstart'); if(x._upl) dispatch(x.upload,new ProgressEvent('loadstart',{lengthComputable:true,loaded:0,total:y.b.length})); if(n!==x._n) return;
    var data=function(b){ if(b.byteLength){ x._p.push(new Uint8Array(b)); x._got+=b.byteLength; x._txt=undefined; } };
    x._id=netGo(x._m,x._u,headLines(h,cred),y.b||(/^(GET|HEAD)$/.test(x._m)?null:new Uint8Array(0)),N_STREAM,function(what,status,hd,url,b){
      if(n!==x._n) return; if(what===0){ console.error('XMLHttpRequest '+x._u+': '+url); return x._fail('error'); }
      if(what===1) return head(status,hd,url); if(what===2){ data(b); x._go(3); if(n===x._n) x._say('progress'); return; }
      if(x._s<2){ head(status,hd,url); if(n!==x._n) return; data(b); if(b.byteLength){ x._go(3); if(n!==x._n) return; x._say('progress'); } }
      if(n!==x._n) return; g.clearTimeout(x._tm); x._sent=false; x._go(4); if(n!==x._n) return; x._say('load'); x._say('loadend');
    });
    if(x._to) x._tm=st(function(){ if(n===x._n&&x._s<4){ netStop(x._id); x._fail('timeout'); } },x._to);
  }
}
handlers(XMLHttpRequest,'readystatechange');
[['UNSENT',0],['OPENED',1],['HEADERS_RECEIVED',2],['LOADING',3],['DONE',4]].forEach(function(p){ [XMLHttpRequest,XMLHttpRequest.prototype].forEach(function(o){ Object.defineProperty(o,p[0],{value:p[1],enumerable:true}); }); });

/* ---- WebSocket: the frames are put together here (RFC 6455) */
class WebSocket extends EventTarget{
  constructor(u,p){ super(); var a; u=String(u).replace(/^http(s?):/i,'ws$1:'); if(!/^wss?:/i.test(u)) u=abs(u).replace(/^http(s?):/i,'ws$1:'); if(!/^wss?:\/\/[^\/?#]/i.test(u)) throw bad("Failed to construct 'WebSocket': The URL '"+u+"' is invalid.",'SyntaxError'); if(/#/.test(u)) throw bad("Failed to construct 'WebSocket': The URL contains a fragment identifier.",'SyntaxError');
    p=p===undefined?[]:Array.isArray(p)?p.map(String):[String(p)]; if(p.some(function(x,i){ return !TOKEN.test(x)||p.indexOf(x)!==i; })) throw bad("Failed to construct 'WebSocket': The subprotocol is invalid.",'SyntaxError');
    a=/^(wss?:\/\/[^\/?#]+)(.*)$/i.exec(u); var s=this, key=base64(g.crypto.getRandomValues(new Uint8Array(16)));
    hide(s,{_u:a[1].toLowerCase()+(a[2][0]==='/'?a[2]:'/'+a[2]),_s:0,_p:'',_q:0,_in:[],_n:0,_msg:null,_op:0,_bt:'blob'});
    s._id=netGo('GET',s._u,'\u0001cred=include\r\n\u0001ws=Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: '+key+'\r\n'+(p.length?'Sec-WebSocket-Protocol: '+p.join(', ')+'\r\n':'')+'\u0001\r\n',null,N_STREAM|N_SOCKET,function(what,status,h,url,b){
      if(what===1){ var l=new Headers(headText(h)), want=base64(new Uint8Array(sha0(1,utf8(key+'258EAFA5-E914-47DA-95CA-C5AB0DC85B11')))), pr=l.get('sec-websocket-protocol')||''; if(status!==101||l.get('sec-websocket-accept')!==want||(pr&&p.indexOf(pr)<0)) return s._lost(1006); s._p=pr; s._s=1; dispatch(s,new Event('open')); return; }
      if(what===2){ s._in.push(new Uint8Array(b)); s._n+=b.byteLength; return s._read(); }
      s._lost(s._cc||1006,s._cr);
    }); }
  get url(){ return this._u; } get readyState(){ return this._s; } get protocol(){ return this._p; } get extensions(){ return ''; } get bufferedAmount(){ return this._q; } get binaryType(){ return this._bt; } set binaryType(v){ if(v==='blob'||v==='arraybuffer') this._bt=v; }
  _lost(c,r){ if(this._s===3) return; var clean=c!==1006; netStop(this._id); this._s=3; if(!clean){ console.error("WebSocket connection to '"+this._u+"' failed"); dispatch(this,new Event('error')); } dispatch(this,new CloseEvent('close',{code:c,reason:r||'',wasClean:clean})); }
  _frame(op,b){ var n=b.length, h=n<126?2:n<65536?4:10, f=new Uint8Array(h+4+n), k=g.crypto.getRandomValues(new Uint8Array(4)), v=new DataView(f.buffer), i; f[0]=128|op; f[1]=128|(n<126?n:n<65536?126:127); if(h===4) v.setUint16(2,n); if(h===10){ v.setUint32(2,Math.floor(n/4294967296)); v.setUint32(6,n>>>0); } f.set(k,h); for(i=0,h+=4;i<n;i++) f[h+i]=b[i]^k[i&3]; return net0(2,this._id,null,null,null,f); }
  _read(){ for(;;){ if(this._s===3||this._n<2) return; if(this._in.length>1) this._in=[join(this._in)]; var b=this._in[0], v=new DataView(b.buffer,b.byteOffset,b.byteLength), n=b[1]&127, h=2, op=b[0]&15; if(n===126){ if(b.length<4) return; n=v.getUint16(2); h=4; } else if(n===127){ if(b.length<10) return; n=v.getUint32(2)*4294967296+v.getUint32(6); h=10; }
      if(b[1]&128||b[0]&112||n>1e8) return this._lost(1006); if(b.length<h+n) return; var d=b.slice(h,h+n), fin=b[0]&128; this._in=[b.subarray(h+n)]; this._n-=h+n;
      if(op===8){ var c=d.length>=2?d[0]<<8|d[1]:1005; this._cc=c; this._cr=text8(d.subarray(2)); if(this._s===1){ this._s=2; this._frame(8,d.subarray(0,2)); } this._lost(c,this._cr); return; }
      if(op===9){ this._frame(10,d); continue; } if(op===10) continue; if(op){ this._op=op; this._msg=[]; } if(!this._msg) return this._lost(1006); this._msg.push(d); if(!fin) continue;
      var m=join(this._msg), t=this._op; this._msg=null; if(this._s!==1) continue; dispatch(this,new MessageEvent('message',{data:t===1?text8(m):this._bt==='blob'?new Blob([m]):m.slice().buffer,origin:originOf(this._u)})); } }
  send(d){ if(!this._s) throw bad("Failed to execute 'send' on 'WebSocket': Still in CONNECTING state.",'InvalidStateError'); if(this._s!==1) return; var t=typeof d==='string'||!(d instanceof Blob||d instanceof ArrayBuffer||ArrayBuffer.isView(d)); if(!this._frame(t?1:2,t?utf8(d):bytesOf(d))) this._lost(1006); }
  close(c,r){ if(c!==undefined&&c!==1000&&!(c>=3000&&c<=4999)) throw bad("Failed to execute 'close' on 'WebSocket': The close code must be either 1000, or between 3000 and 4999. "+c+" is neither.",'InvalidAccessError'); r=r===undefined?new Uint8Array(0):utf8(r); if(r.length>123) throw bad("Failed to execute 'close' on 'WebSocket': The close reason must not be greater than 123 UTF-8 bytes.",'SyntaxError'); var s=this; if(s._s>1) return; if(!s._s){ s._s=2; st(function(){ s._lost(1006); },0); return; }
    s._s=2; var b=new Uint8Array(c===undefined?0:2+r.length); if(c!==undefined){ b[0]=c>>8; b[1]=c&255; b.set(r,2); } s._frame(8,b); st(function(){ s._lost(1006); },4000); }
}
handlers(WebSocket,'open message error close');
class EventSource extends EventTarget{
  constructor(u,o){ super(); hide(this,{_u:abs(String(u)),_s:0,_w:!!(o&&o.withCredentials),_i:'',_wait:3000,_id:0}); this._open(); }
  get url(){ return this._u; } get readyState(){ return this._s; } get withCredentials(){ return this._w; }
  _open(){ var s=this, d=new TextDecoder(), buf='', ev='', data=[], line=function(l){ if(l===''){ if(data.length&&s._s===1){ var e=new MessageEvent(ev||'message',{data:data.join('\n'),origin:originOf(s._u)}); e.lastEventId=s._i; dispatch(s,e); } ev=''; data=[]; return; } if(l[0]===':') return; var c=l.indexOf(':'), k=c<0?l:l.slice(0,c), v=c<0?'':l.slice(c+1).replace(/^ /,''); if(k==='data') data.push(v); else if(k==='event') ev=v; else if(k==='id'){ if(v.indexOf('\0')<0) s._i=v; } else if(k==='retry'&&/^\d+$/.test(v)) s._wait=Number(v); };
    var h=new Headers({accept:'text/event-stream','cache-control':'no-cache'}); if(s._i) h.set('last-event-id',s._i);
    s._id=netGo('GET',s._u,headLines(h,s._w?'include':'same-origin'),null,N_STREAM,function(what,status,hd,url,b){
      if(s._s===2) return; if(what===1||(what===3&&!s._s)){ if(status!==200||!/^text\/event-stream/i.test(new Headers(headText(hd)).get('content-type')||'')){ s._s=2; netStop(s._id); return dispatch(s,new Event('error')); } s._s=1; dispatch(s,new Event('open')); }
      if(b.byteLength){ buf+=d.decode(b,{stream:true}); var l=buf.split(/\r\n|\n|\r(?!$)/); buf=l.pop(); l.forEach(line); }
      if((what===0||what===3)&&s._s!==2){ s._s=0; dispatch(s,new Event('error')); st(function(){ if(!s._s) s._open(); },s._wait); } }); }
  close(){ this._s=2; netStop(this._id); }
}
handlers(EventSource,'open message error');
[WebSocket,EventSource].forEach(function(C,i){ (i?['CONNECTING','OPEN','CLOSED']:['CONNECTING','OPEN','CLOSING','CLOSED']).forEach(function(n,k){ [C,C.prototype].forEach(function(o){ Object.defineProperty(o,n,{value:k,enumerable:true}); }); }); });
g.navigator.sendBeacon=function(u,d){ var b=bodyOf(d), h=new Headers(); if(b.t) h.set('content-type',b.t); netGo('POST',abs(String(u)),headLines(h,'include'),b.b||new Uint8Array(0),N_NOCORS,NO); return true; };

/* ---- compression */
function inflate(kind,b){
  var r; if(kind==='gzip'){ if(b[0]!==31||b[1]!==139) return null; var f=b[3], i=10; if(f&4) i+=2+(b[i]|b[i+1]<<8); if(f&8){ while(b[i++]); } if(f&16){ while(b[i++]); } if(f&2) i+=2; r=zip0(b.subarray(i,b.length-8),1); } else if(kind==='deflate') r=zip0(b.subarray(2,b.length-4),1); else r=zip0(b,1); return r&&new Uint8Array(r); }
function deflate(kind,b){ var d=new Uint8Array(zip0(b,0)), t, v; if(kind==='deflate-raw') return d; t=new Uint8Array(kind==='gzip'?8:4); v=new DataView(t.buffer); if(kind==='gzip'){ v.setUint32(0,zip0(b,2),true); v.setUint32(4,b.length,true); return join([new Uint8Array([31,139,8,0,0,0,0,0,0,3]),d,t]); } v.setUint32(0,zip0(b,3)); return join([new Uint8Array([0x78,0x9c]),d,t]); }
function packer(name,f){ return ({[name]:class{ constructor(k){ if(['gzip','deflate','deflate-raw'].indexOf(k)<0) throw new TypeError("Failed to construct '"+name+"': Unsupported compression format: '"+k+"'"); var l=[], t=new TransformStream({transform:function(x){ if(!(x instanceof ArrayBuffer||ArrayBuffer.isView(x))) throw new TypeError('The chunk is not a buffer'); l.push(bytesOf(x).slice()); },flush:function(c){ var r=f(k,l.length?join(l):new Uint8Array(0)); if(!r) throw new TypeError('The compressed data was not valid.'); c.enqueue(r); }}); this.readable=t.readable; this.writable=t.writable; } }})[name]; }
var CompressionStream=packer('CompressionStream',deflate), DecompressionStream=packer('DecompressionStream',inflate);

/* ---- crypto.subtle: SHA, HMAC, AES (CBC, CTR, GCM), PBKDF2, HKDF */
sha=function(name,m){ name=String(name&&name.name||name).toUpperCase(); var k={'SHA-1':1,'SHA-256':256,'SHA-384':384,'SHA-512':512}[name]; if(!k) throw bad('Unrecognized name.','NotSupportedError'); return new Uint8Array(sha0(k,bytesOf(m))); };
hmac=function(h,k,m,n){ var b={'SHA-1':1,'SHA-256':256,'SHA-384':384,'SHA-512':512}[String(h).toUpperCase()]; if(!b) throw bad('Unrecognized name.','NotSupportedError'); return new Uint8Array(sha0(b,bytesOf(k),bytesOf(m),n||1)); };
class CryptoKey{ constructor(t,a,x,u,k){ hide(this,{_t:t,_a:a,_x:!!x,_us:u,_k:k}); } get type(){ return this._t; } get algorithm(){ return this._a; } get extractable(){ return this._x; } get usages(){ return this._us; } }
class SubtleCrypto{} class Crypto{}
(function(){
  if(!g.crypto) return; var A=function(a){ return String(a&&a.name||a).toUpperCase(); }, H=function(a){ var h=a&&a.hash; return h?A(h):'SHA-256'; }, no=function(m){ return bad(m||'Unrecognized name.','NotSupportedError'); }, hl=function(h){ return {'SHA-1':20,'SHA-256':32,'SHA-384':48,'SHA-512':64}[h]; };
  var fail=function(){ return bad('The operation failed for an operation-specific reason','OperationError'); }, need=function(k,u){ if(!(k instanceof CryptoKey)) throw new TypeError("parameter is not of type 'CryptoKey'."); if(k.usages.indexOf(u)<0) throw bad('key.usages does not permit this operation','InvalidAccessError'); };
  var b64u=function(b){ return base64(b).replace(/\+/g,'-').replace(/\//g,'_').replace(/=+$/,''); }, ub64u=function(s){ return new Uint8Array(unb64(s.replace(/-/g,'+').replace(/_/g,'/'))); }, xor=function(a,b){ var r=new Uint8Array(a.length); for(var i=0;i<r.length;i++) r[i]=a[i]^b[i]; return r; };
  var ghash=function(h,d){ var v=new DataView(h.buffer), H0=v.getUint32(0), H1=v.getUint32(4), H2=v.getUint32(8), H3=v.getUint32(12), T=[]; for(var i=0,a=[H0,H1,H2,H3];i<128;i++){ T.push(a[0],a[1],a[2],a[3]); var c=a[3]&1; a=[a[0]>>>1,(a[1]>>>1|a[0]<<31)>>>0,(a[2]>>>1|a[1]<<31)>>>0,(a[3]>>>1|a[2]<<31)>>>0]; if(c) a[0]=(a[0]^0xE1000000)>>>0; } T=Uint32Array.from(T);
    /* tables of 4 bits */ var M=new Uint32Array(32*16*4); for(var p=0;p<32;p++) for(var n=1;n<16;n++) for(var k=0;k<4;k++) if(n&(8>>k)) for(var w=0;w<4;w++) M[(p*16+n)*4+w]^=T[(p*4+k)*4+w];
    var y=new Uint8Array(16), z=new Uint32Array(4), Z=new DataView(y.buffer); for(var o=0;o<d.length;o+=16){ for(i=0;i<16;i++) y[i]^=d[o+i]||0; z.fill(0); for(i=0;i<32;i++){ n=i&1?y[i>>1]&15:y[i>>1]>>4; if(n){ k=(i*16+n)*4; z[0]^=M[k]; z[1]^=M[k+1]; z[2]^=M[k+2]; z[3]^=M[k+3]; } } for(i=0;i<4;i++) Z.setUint32(i*4,z[i]); } return y; };
  var pad16=function(b){ return b.length%16?join([b,new Uint8Array(16-b.length%16)]):b; };
  var gcm=function(k,iv,ad,d,tagN,dec){ var h=new Uint8Array(aes0(k,new Uint8Array(16),0)), j=new Uint8Array(16), l=new DataView(new ArrayBuffer(16)), c, t, s; if(iv.length===12){ j.set(iv); j[15]=1; } else{ l.setUint32(12,iv.length*8); j=ghash(h,join([pad16(iv),new Uint8Array(l.buffer)])); }
    var ctr=j.slice(), cv=new DataView(ctr.buffer); cv.setUint32(12,cv.getUint32(12)+1>>>0); if(dec){ if(d.length<tagN) throw fail(); t=d.subarray(d.length-tagN); c=d.slice(0,d.length-tagN); s=new Uint8Array(aes0(k,c,2,ctr)); } else{ s=null; c=new Uint8Array(aes0(k,d,2,ctr)); }
    l=new DataView(new ArrayBuffer(16)); l.setUint32(0,Math.floor(ad.length/536870912)); l.setUint32(4,ad.length*8>>>0); l.setUint32(8,Math.floor(c.length/536870912)); l.setUint32(12,c.length*8>>>0); var tag=xor(ghash(h,join([pad16(ad),pad16(c),new Uint8Array(l.buffer)])),new Uint8Array(aes0(k,j,0))).slice(0,tagN); if(!dec) return join([c,tag]); for(var i=0,x=0;i<tagN;i++) x|=tag[i]^t[i]; if(x) throw fail(); return s; };
  var aes=function(a,k,d,dec){ var n=A(a), iv; d=bytesOf(d).slice(); if(n!==A(k.algorithm)) throw bad('key.algorithm does not match that of operation','InvalidAccessError'); k=k._k;
    if(n==='AES-GCM') return gcm(k,bytesOf(a.iv),a.additionalData===undefined?new Uint8Array(0):bytesOf(a.additionalData),d,(a.tagLength||128)/8,dec);
    if(n==='AES-CTR') return new Uint8Array(aes0(k,d,2,bytesOf(a.counter))); if(n!=='AES-CBC') throw no(); iv=bytesOf(a.iv).slice(); if(iv.length!==16) throw fail(); var i, p, r;
    if(dec){ if(!d.length||d.length%16) throw fail(); r=new Uint8Array(aes0(k,d,1)); for(i=0;i<r.length;i++) r[i]^=i<16?iv[i]:d[i-16]; p=r[r.length-1]; if(p<1||p>16) throw fail(); for(i=1;i<=p;i++) if(r[r.length-i]!==p) throw fail(); return r.slice(0,r.length-p); }
    p=16-d.length%16; r=new Uint8Array(d.length+p); r.set(d); r.fill(p,d.length); for(i=0;i<r.length;i+=16){ iv=new Uint8Array(aes0(k,xor(r.subarray(i,i+16),iv),0)); r.set(iv,i); } return r; };
  var bits=function(a,k,n){ var t=A(a), h=H(a), L=hl(h), N=n/8, r=[], i, x; if(t==='PBKDF2'){ for(i=1;(i-1)*L<N;i++) r.push(hmac(h,k._k,join([bytesOf(a.salt),new Uint8Array([i>>>24,i>>>16,i>>>8,i])]),a.iterations)); return join(r).slice(0,N); } if(t==='HKDF'){ var pr=hmac(h,a.salt.byteLength?a.salt:new Uint8Array(L),k._k); x=new Uint8Array(0); for(i=1;(i-1)*L<N;i++){ x=hmac(h,pr,join([x,bytesOf(a.info),new Uint8Array([i])])); r.push(x); } return join(r).slice(0,N); } throw no(); };
  var len=function(a){ return a.length||(A(a)==='HMAC'?(/384|512/.test(H(a))?1024:512):256); }, algo=function(a,k){ var n=A(a); if(n==='HMAC') return {name:'HMAC',hash:{name:H(a)},length:k.length*8}; if(/^AES-(CBC|CTR|GCM|KW)$/.test(n)){ if([16,24,32].indexOf(k.length)<0) throw bad('AES key data must be 128 or 256 bits','DataError'); return {name:n,length:k.length*8}; } if(n==='PBKDF2'||n==='HKDF') return {name:n}; throw no(); };
  var p=function(f){ return function(){ var s=this, a=arguments; return new Promise(function(ok){ var r=f.apply(s,a); ok(r instanceof Uint8Array?r.slice().buffer:r); }); }; }, S={
    digest:p(function(a,d){ return sha(a,d); }),
    importKey:p(function(f,d,a,x,u){ var k; if(f==='jwk'){ if(d.kty!=='oct') throw no('only symmetric keys are supported'); k=ub64u(d.k); } else if(f==='raw') k=bytesOf(d).slice(); else throw no('only symmetric keys are supported'); return new CryptoKey('secret',algo(a,k),x,Array.from(u),k); }),
    exportKey:p(function(f,k){ if(!k.extractable) throw bad('key is not extractable','InvalidAccessError'); if(f==='raw') return k._k; if(f!=='jwk') throw no(); var n=k.algorithm.name; return {kty:'oct',k:b64u(k._k),alg:n==='HMAC'?'HS'+k.algorithm.hash.name.slice(4):'A'+k._k.length*8+n.slice(4),ext:true,key_ops:k.usages.slice()}; }),
    generateKey:p(function(a,x,u){ var k=g.crypto.getRandomValues(new Uint8Array(len(a)/8)); return new CryptoKey('secret',algo(a,k),x,Array.from(u),k); }),
    encrypt:p(function(a,k,d){ need(k,'encrypt'); return aes(a,k,d,false); }), decrypt:p(function(a,k,d){ need(k,'decrypt'); return aes(a,k,d,true); }),
    sign:p(function(a,k,d){ need(k,'sign'); if(A(a)!=='HMAC') throw no(); return hmac(k.algorithm.hash.name,k._k,d); }), verify:p(function(a,k,s,d){ need(k,'verify'); if(A(a)!=='HMAC') throw no(); var r=hmac(k.algorithm.hash.name,k._k,d), x; s=bytesOf(s); if(s.length!==r.length) return false; x=0; r.forEach(function(b,i){ x|=b^s[i]; }); return !x; }),
    deriveBits:p(function(a,k,n){ need(k,'deriveBits'); return bits(a,k,n); }), deriveKey:p(function(a,k,t,x,u){ need(k,'deriveKey'); var b=bits(a,k,len(t)); return new CryptoKey('secret',algo(t,b),x,Array.from(u),b); }),
    wrapKey:function(f,k,w,a){ return this.exportKey(f,k).then(function(d){ return aes(a,w,f==='jwk'?utf8(JSON.stringify(d)):d,false).slice().buffer; }); }, unwrapKey:function(f,d,w,a,t,x,u){ var s=this; return soon(function(){ d=aes(a,w,d,true); return s.importKey(f,f==='jwk'?JSON.parse(text8(d)):d,t,x,u); }); } };
  hide(SubtleCrypto.prototype,S); var C=g.crypto, sub=new SubtleCrypto(), R=C.getRandomValues, U=C.randomUUID; hide(Crypto.prototype,{getRandomValues:function(a){ if(!ArrayBuffer.isView(a)||a instanceof Float32Array||a instanceof Float64Array||a instanceof DataView) throw bad("The provided ArrayBufferView is not an integer array type",'TypeMismatchError'); if(a.byteLength>65536) throw bad("The ArrayBufferView's byte length ("+a.byteLength+") exceeds the number of bytes of entropy available via this API (65536)",'QuotaExceededError'); R.call(C,new Uint8Array(a.buffer,a.byteOffset,a.byteLength)); return a; },randomUUID:function(){ return U.call(C); }}); Object.defineProperty(Crypto.prototype,'subtle',{get:function(){ return sub; },configurable:true}); g.crypto=new Crypto();
})();

/* ---- IndexedDB: in memory, and kept as text in the store of the browser */
class IDBKeyRange{ constructor(l,u,lo,uo){ this.lower=l; this.upper=u; this.lowerOpen=!!lo; this.upperOpen=!!uo; } includes(k){ k=idbKey(k); return (this.lower===undefined||(this.lowerOpen?idbCmp(k,this.lower)>0:idbCmp(k,this.lower)>=0))&&(this.upper===undefined||(this.upperOpen?idbCmp(k,this.upper)<0:idbCmp(k,this.upper)<=0)); }
  static only(k){ k=idbKey(k); return new IDBKeyRange(k,k); } static lowerBound(k,o){ return new IDBKeyRange(idbKey(k),undefined,o,true); } static upperBound(k,o){ return new IDBKeyRange(undefined,idbKey(k),true,o); } static bound(a,b,c,d){ a=idbKey(a); b=idbKey(b); if(idbCmp(a,b)>0) throw bad('The lower key is greater than the upper key.','DataError'); return new IDBKeyRange(a,b,c,d); } }
function idbType(k){ return typeof k==='number'?1:k instanceof Date?2:typeof k==='string'?3:k instanceof ArrayBuffer||ArrayBuffer.isView(k)?4:Array.isArray(k)?5:0; }
function idbKey(k){ var t=idbType(k); if(!t||(t===1&&k!==k)||(t===2&&isNaN(k))) throw bad('The parameter is not a valid key.','DataError'); return t===5?k.map(idbKey):t===4?bytesOf(k).slice().buffer:t===2?new Date(+k):k; }
function idbCmp(a,b){ var s=idbType(a), t=idbType(b), i, r; if(s!==t) return s>t?1:-1; if(s===5||s===4){ if(s===4){ a=bytesOf(a); b=bytesOf(b); } for(i=0;i<a.length&&i<b.length;i++){ r=s===4?a[i]-b[i]:idbCmp(a[i],b[i]); if(r) return r>0?1:-1; } return a.length>b.length?1:a.length<b.length?-1:0; } a=s===2?+a:a; b=s===2?+b:b; return a>b?1:a<b?-1:0; }
function idbPath(v,p){ if(Array.isArray(p)){ var r=[]; for(var x of p){ x=idbPath(v,x); if(x===undefined) return undefined; r.push(x); } return r; } if(p==='') return v; for(var k of p.split('.')){ if(v===undefined||v===null) return undefined; v=k==='length'&&(typeof v==='string'||Array.isArray(v))?v.length:v instanceof Blob&&(k==='size'||k==='type')?v[k]:v[k]; } return v; }
function idbFind(a,k,after){ var l=0, h=a.length; while(l<h){ var m=l+h>>1, c=idbCmp(a[m][0],k); if(c<0||(after&&!c)) l=m+1; else h=m; } return l; }
/* Values as text: what JSON does not know becomes {"$": kind, v: ...} */
function pack(v){ if(v===undefined) return {$:'u'}; if(v===null||typeof v==='boolean'||typeof v==='string') return v; if(typeof v==='number') return isFinite(v)?v:{$:'n',v:String(v)}; if(typeof v==='bigint') return {$:'i',v:String(v)}; if(v instanceof Date) return {$:'d',v:+v}; if(v instanceof RegExp) return {$:'r',v:[v.source,v.flags]}; if(v instanceof ArrayBuffer) return {$:'b',v:base64(new Uint8Array(v))};
  if(ArrayBuffer.isView(v)) return {$:'t',k:v.constructor.name,v:base64(new Uint8Array(v.buffer,v.byteOffset,v.byteLength))}; if(v instanceof Blob) return {$:'f',v:base64(v._b),t:v.type,n:v.name,m:v.lastModified}; if(v instanceof Map) return {$:'m',v:Array.from(v,function(p){ return [pack(p[0]),pack(p[1])]; })}; if(v instanceof Set) return {$:'s',v:Array.from(v,pack)}; if(Array.isArray(v)) return v.map(pack); var r={}; Object.keys(v).forEach(function(k){ r[k]=pack(v[k]); }); return '$' in r?{$:'o',v:r}:r; }
function unpack(v){ if(v===null||typeof v!=='object') return v; if(Array.isArray(v)) return v.map(unpack); switch(v.$){ case undefined: var r={}; Object.keys(v).forEach(function(k){ r[k]=unpack(v[k]); }); return r; case 'u': return undefined; case 'n': return Number(v.v); case 'i': return BigInt(v.v); case 'd': return new Date(v.v); case 'r': return new RegExp(v.v[0],v.v[1]); case 'b': return new Uint8Array(unb64(v.v)).buffer; case 't': r=new Uint8Array(unb64(v.v)); return new g[v.k](r.buffer);
  case 'f': r=new Uint8Array(unb64(v.v)); return v.n===undefined?new Blob([r],{type:v.t}):new File([r],v.n,{type:v.t,lastModified:v.m}); case 'm': return new Map(v.v.map(function(p){ return [unpack(p[0]),unpack(p[1])]; })); case 's': return new Set(v.v.map(unpack)); } r={}; Object.keys(v.v).forEach(function(k){ r[k]=unpack(v.v[k]); }); return r; }
var storeOp=g.__qjs_storage_op, bases=new Map();
function baseLoad(n){ var b=bases.get(n), t, o; if(b) return b; b={n:n,v:0,s:new Map(),open:[],wait:[],q:[]}; bases.set(n,b); t=storeOp(2,0,n,null,0); if(t) try{ o=JSON.parse(t); b.v=o.v; o.s.forEach(function(s){ var x={n:s.n,p:s.p,a:s.a,k:s.k,i:new Map(),r:s.r.map(function(p){ return [unpack(p[0]),unpack(p[1])]; })}; s.i.forEach(function(i){ x.i.set(i.n,i); }); b.s.set(s.n,x); }); }catch(e){ b.v=0; b.s.clear(); } return b; }
function baseSave(b){ if(b.t) return; b.t=st(function(){ b.t=0; var o={v:b.v,s:Array.from(b.s.values(),function(s){ return {n:s.n,p:s.p,a:s.a,k:s.k,i:Array.from(s.i.values()),r:s.r.map(function(p){ return [pack(p[0]),pack(p[1])]; })}; })}; storeOp(2,1,b.n,JSON.stringify(o),0); },400); }
class DOMStringList extends Array{ contains(x){ return this.indexOf(x)>=0; } item(i){ return i in this?this[i]:null; } }
function names2(m){ var l=new DOMStringList(); Array.from(m).sort().forEach(function(x){ l.push(x); }); return l; }
class IDBRequest extends EventTarget{ constructor(src,tx){ super(); hide(this,{_d:false,_r:undefined,_e:null}); this.source=src||null; this.transaction=tx||null; } get readyState(){ return this._d?'done':'pending'; } get result(){ if(!this._d) throw bad("The request has not finished.",'InvalidStateError'); return this._r; } get error(){ if(!this._d) throw bad("The request has not finished.",'InvalidStateError'); return this._e; } }
handlers(IDBRequest,'success error'); class IDBOpenDBRequest extends IDBRequest{} handlers(IDBOpenDBRequest,'blocked upgradeneeded');
class IDBVersionChangeEvent extends Event{ constructor(t,o){ super(t,o); this.oldVersion=o&&o.oldVersion||0; this.newVersion=o&&o.newVersion!==undefined?o.newVersion:null; } }
class IDBTransaction extends EventTarget{
  constructor(db,names,mode){ super(); hide(this,{_q:[],_undo:[],_st:0,_names:names,_b:db._b,_run:false,_go:false}); this.db=db; this.mode=mode; this.error=null; this.durability='default'; }
  get objectStoreNames(){ return names2(this._names); }
  objectStore(n){ n=String(n); if(this._st>1) throw bad('The transaction has finished.','InvalidStateError'); if(this._names.indexOf(n)<0||!this._b.s.has(n)) throw bad("The specified object store was not found.",'NotFoundError'); this._os=this._os||{}; return this._os[n]||(this._os[n]=new IDBObjectStore(this,this._b.s.get(n))); }
  _ask(src,f){ if(this._st>0&&!this._act) throw bad('The transaction is not active.','TransactionInactiveError'); var r=new IDBRequest(src,this); this._q.push([r,f]); if(this._go) this._next(); return r; }
  _next(){ var t=this; if(t._run||t._st>1) return; t._run=true; st(function(){ t._step(); },0); }
  _step(){ var t=this, n=0; while(t._q.length&&t._st<2&&n++<200){ var x=t._q.shift(), r=x[0], e; try{ r._r=x[1](); r._e=null; }catch(q){ r._e=q; r._r=undefined; } r._d=true; t._act=true;
      if(r._e){ e=new Event('error',{bubbles:true,cancelable:true}); dispatch(r,e); if(!e.__stop) dispatch2(t,'error',r); if(!e.defaultPrevented&&t._st<2){ t._act=false; t._stop(r._e); break; } } else dispatch(r,new Event('success')); micro(); t._act=false; }
    t._run=false; if(t._st>1) return; if(t._q.length) return t._next(); Promise.resolve().then(function(){ if(t._st<2){ if(t._q.length) t._next(); else t._done(); } }); }
  _done(){ this._st=2; if(this.mode!=='readonly') baseSave(this._b); dispatch(this,new Event('complete')); this._free(); }
  _stop(e){ if(this._st>1) return; this._st=3; this.error=e||null; for(var i=this._undo.length;i--;) this._undo[i](); var q=this._q; this._q=[]; q.forEach(function(x){ x[0]._d=true; x[0]._e=bad('The transaction was aborted.','AbortError'); dispatch(x[0],new Event('error',{bubbles:true,cancelable:true})); }); dispatch(this,new Event('abort',{bubbles:true})); this._free(); }
  _free(){ var b=this._b, t=this; b.q=b.q.filter(function(x){ return x!==t; }); if(this._after) this._after(this._st===2); baseRun(b); }
  abort(){ if(this._st>1) throw bad('The transaction has finished.','InvalidStateError'); this._stop(null); } commit(){}
}
function micro(){} function dispatch2(t,n,r){ var e=new Event(n,{bubbles:true}); dispatch(t,e); }
handlers(IDBTransaction,'complete error abort');
function baseRun(b){ var busy={}; b.q.forEach(function(t){ var free=t._names.every(function(n){ return !(n in busy)||(t.mode==='readonly'&&busy[n]===1); }); t._names.forEach(function(n){ busy[n]=t.mode==='readonly'?Math.max(1,busy[n]||0):2; }); if(free&&!t._go){ t._go=true; st(function(){ if(t._st<2) t._step(); },0); } }); }
function inRange(q){ return q===undefined||q===null?null:q instanceof IDBKeyRange?q:IDBKeyRange.only(q); }
function rowsOf(src){ var s=src._s, i=src._x; if(!i) return s.r.map(function(p){ return [p[0],p[0],p[1]]; }); var l=[]; s.r.forEach(function(p){ var k=idbPath(p[1],i.p), a; if(k===undefined) return; if(i.m&&Array.isArray(k)){ a=[]; k.forEach(function(x){ if(idbType(x)&&!a.some(function(y){ return !idbCmp(x,y); })) a.push(x); }); a.forEach(function(x){ l.push([x,p[0],p[1]]); }); } else{ try{ k=idbKey(k); }catch(e){ return; } l.push([k,p[0],p[1]]); } }); return l.sort(function(a,b){ return idbCmp(a[0],b[0])||idbCmp(a[1],b[1]); }); }
function pick(src,q){ var s=src._s, r=inRange(q); if(!src._x&&r&&r.lower!==undefined&&r.upper!==undefined&&!idbCmp(r.lower,r.upper)){ var i=idbFind(s.r,r.lower); return s.r[i]&&!idbCmp(s.r[i][0],r.lower)?[[s.r[i][0],s.r[i][0],s.r[i][1]]]:[]; } var l=rowsOf(src); return r?l.filter(function(p){ return r.includes(p[0]); }):l; }
class IDBSource{
  get keyPath(){ return this._x?this._x.p:this._s.p; } get(q){ var s=this; if(q===undefined) throw bad('No key or key range specified.','DataError'); q=inRange(q); return this._t._ask(this,function(){ var p=pick(s,q)[0]; return p&&clone(p[2]); }); } getKey(q){ var s=this; q=inRange(q); return this._t._ask(this,function(){ var p=pick(s,q)[0]; return p&&p[1]; }); }
  getAll(q,n){ var s=this; q=inRange(q); return this._t._ask(this,function(){ var l=pick(s,q); return (n?l.slice(0,n):l).map(function(p){ return clone(p[2]); }); }); } getAllKeys(q,n){ var s=this; q=inRange(q); return this._t._ask(this,function(){ var l=pick(s,q); return (n?l.slice(0,n):l).map(function(p){ return p[1]; }); }); } count(q){ var s=this; q=inRange(q); return this._t._ask(this,function(){ return pick(s,q).length; }); }
  openCursor(q,d){ return this._cur(q,d,true); } openKeyCursor(q,d){ return this._cur(q,d,false); }
  _cur(q,d,val){ var s=this, t=s._t, r, c=null, last=null; q=inRange(q); d=d||'next'; var find=function(want,wantP){ var l=pick(s,q), back=/^prev/.test(d), uniq=/unique$/.test(d), i, p, x; if(back) l.reverse(); for(i=0;i<l.length;i++){ p=l[i]; if(last){ x=idbCmp(p[0],last[0])||(uniq?0:idbCmp(p[1],last[1])); if(back) x=-x; if(x<=0) continue; } if(want!==undefined){ x=idbCmp(p[0],want); if(back) x=-x; if(x<0) continue; if(wantP!==undefined&&!x){ x=idbCmp(p[1],wantP); if(back) x=-x; if(x<0) continue; } } if(uniq&&back) while(i+1<l.length&&!idbCmp(l[i+1][0],p[0])) p=l[++i]; return p; } return null; };
    var step=function(want,wantP){ return function(){ var p=find(want,wantP); if(!p) return null; last=p; c=c||new (val?IDBCursorWithValue:IDBCursor)(); c._g=true; c.key=p[0]; c.primaryKey=p[1]; if(val) c.value=clone(p[2]); return c; }; }, again=function(f){ if(!c._g) throw bad('The cursor is being iterated or has iterated past its end.','InvalidStateError'); if(t._st>1) throw bad('The transaction is not active.','TransactionInactiveError'); c._g=false; r._d=false; t._q.push([r,f]); };
    r=t._ask(s,function(){ var x=step()(); if(x){ hide(x,{_step:step,_again:again}); x.source=s; x.direction=d; x.request=r; } return x; }); return r; }
}
class IDBCursor{ constructor(){ hide(this,{_g:true,_step:null,_again:null}); } continue(k){ this._again(this._step(k===undefined?undefined:idbKey(k))); } continuePrimaryKey(k,p){ this._again(this._step(idbKey(k),idbKey(p))); } advance(n){ var s=this; if(!(n>0)) throw new TypeError('A count argument with value 0 (zero) was supplied, must be greater than 0.'); s._again(function(){ var r=null; for(var i=0;i<n;i++){ r=s._step()(); if(!r) break; } return r; }); }
  _os(){ return this.source._x?this.source.objectStore:this.source; } update(v){ var o=this._os(); return o._s.p!==null?o.put(v):o.put(v,this.primaryKey); } delete(){ return this._os().delete(this.primaryKey); } }
class IDBCursorWithValue extends IDBCursor{}
class IDBObjectStore extends IDBSource{
  constructor(t,s){ super(); hide(this,{_t:t,_s:s,_x:null}); this.transaction=t; this.autoIncrement=s.a; } get name(){ return this._s.n; } get indexNames(){ return names2(this._s.i.keys()); }
  _w(){ if(this._t.mode==='readonly') throw bad('The transaction is read-only.','ReadOnlyError'); }
  _put(v,k,over){ this._w(); var o=this, s=o._s, t=o._t; v=clone(v); if(s.p!==null){ if(k!==undefined) throw bad('The object store uses in-line keys and the key parameter was provided.','DataError'); k=idbPath(v,s.p); if(k===undefined&&!s.a) throw bad("Evaluating the object store's key path did not yield a value.",'DataError'); } else if(k===undefined&&!s.a) throw bad('The object store uses out-of-line keys and has no key generator and the key parameter was not provided.','DataError'); if(k!==undefined) k=idbKey(k);
    return t._ask(o,function(){ var key=k; if(key===undefined){ key=++s.k; if(s.p!==null){ var p=s.p.split('.'), x=v; p.slice(0,-1).forEach(function(n){ x=x[n]=x[n]||{}; }); x[p[p.length-1]]=key; } } else if(s.a&&typeof key==='number'&&key>s.k) s.k=Math.floor(key);
      var i=idbFind(s.r,key), had=s.r[i]&&!idbCmp(s.r[i][0],key), old=had?s.r[i]:null; if(had&&!over) throw bad('Key already exists in the object store.','ConstraintError');
      s.i.forEach(function(x){ if(!x.u) return; var n=idbPath(v,x.p); if(n===undefined) return; if(rowsOf({_s:s,_x:x}).some(function(p){ return idbCmp(p[1],key)&&(x.m&&Array.isArray(n)?n:[n]).some(function(y){ return idbType(y)&&!idbCmp(p[0],y); }); })) throw bad("Unable to add key to index '"+x.n+"': at least one key does not satisfy the uniqueness requirements.",'ConstraintError'); });
      var row=[key,v]; if(had) s.r[i]=row; else s.r.splice(i,0,row); t._undo.push(function(){ var j=idbFind(s.r,key); if(old) s.r[j]=old; else s.r.splice(j,1); }); return key; }); }
  add(v,k){ return this._put(v,k,false); } put(v,k){ return this._put(v,k,true); }
  delete(q){ this._w(); var s=this._s, t=this._t; if(q===undefined) throw bad('No key or key range specified.','DataError'); q=inRange(q); return t._ask(this,function(){ var was=s.r; s.r=s.r.filter(function(p){ return !q.includes(p[0]); }); t._undo.push(function(){ s.r=was; }); }); }
  clear(){ this._w(); var s=this._s, t=this._t; return t._ask(this,function(){ var was=s.r; s.r=[]; t._undo.push(function(){ s.r=was; }); }); }
  createIndex(n,p,o){ if(this._t.mode!=='versionchange') throw bad('The database is not running a version change transaction.','InvalidStateError'); n=String(n); if(this._s.i.has(n)) throw bad('An index with the specified name already exists.','ConstraintError'); this._s.i.set(n,{n:n,p:Array.isArray(p)?p.map(String):String(p),u:!!(o&&o.unique),m:!!(o&&o.multiEntry)}); return this.index(n); }
  deleteIndex(n){ if(!this._s.i.delete(String(n))) throw bad('The specified index was not found.','NotFoundError'); } index(n){ var x=this._s.i.get(String(n)); if(!x) throw bad('The specified index was not found.','NotFoundError'); return new IDBIndex(this,x); }
}
class IDBIndex extends IDBSource{ constructor(o,x){ super(); hide(this,{_t:o._t,_s:o._s,_x:x}); this.objectStore=o; this.name=x.n; this.unique=x.u; this.multiEntry=x.m; } }
class IDBDatabase extends EventTarget{
  constructor(b){ super(); hide(this,{_b:b,_x:false,_vt:null}); b.open.push(this); } get name(){ return this._b.n; } get version(){ return this._b.v; } get objectStoreNames(){ return names2(this._b.s.keys()); }
  createObjectStore(n,o){ if(!this._vt||this._vt._st>1) throw bad('The database is not running a version change transaction.','InvalidStateError'); n=String(n); o=o||{}; if(this._b.s.has(n)) throw bad("An object store with the specified name already exists.",'ConstraintError'); var p=o.keyPath===undefined?null:o.keyPath; if(o.autoIncrement&&(p===''||Array.isArray(p))) throw bad('The autoIncrement option was set but the keyPath option was empty or an array.','InvalidAccessError'); this._b.s.set(n,{n:n,p:p===null?null:Array.isArray(p)?p.map(String):String(p),a:!!o.autoIncrement,k:0,i:new Map(),r:[]}); this._vt._names.push(n); return this._vt.objectStore(n); }
  deleteObjectStore(n){ if(!this._vt) throw bad('The database is not running a version change transaction.','InvalidStateError'); if(!this._b.s.delete(String(n))) throw bad('The specified object store was not found.','NotFoundError'); }
  transaction(l,m){ if(this._x) throw bad('The database connection is closing.','InvalidStateError'); if(this._vt&&this._vt._st<2) throw bad('A version change transaction is running.','InvalidStateError'); l=typeof l==='string'?[l]:Array.from(l,String); m=m||'readonly'; if(m!=='readonly'&&m!=='readwrite') throw new TypeError("The mode provided ('"+m+"') is not one of 'readonly' or 'readwrite'."); if(!l.length) throw bad('The storeNames parameter was empty.','InvalidAccessError'); var b=this._b; l.forEach(function(n){ if(!b.s.has(n)) throw bad('One of the specified object stores was not found.','NotFoundError'); }); var t=new IDBTransaction(this,l,m); b.q.push(t); baseRun(b); return t; }
  close(){ if(this._x) return; this._x=true; var b=this._b, s=this; b.open=b.open.filter(function(d){ return d!==s; }); var w=b.wait.splice(0); w.forEach(function(f){ st(f,0); }); }
}
handlers(IDBDatabase,'abort close error versionchange');
class IDBFactory{
  open(n,v){ n=String(n); if(v!==undefined&&!(v>=1)) throw new TypeError("Failed to execute 'open' on 'IDBFactory': The version provided must not be 0."); var r=new IDBOpenDBRequest(), told=false; v=v===undefined?undefined:Math.floor(v);
    var go=function(){ var b=baseLoad(n), old=b.v; if(b.up){ b.wait.push(go); return; } if(v!==undefined&&v<old){ r._d=true; r._e=bad('The requested version ('+v+') is less than the existing version ('+old+').','VersionError'); return dispatch(r,new Event('error',{bubbles:true,cancelable:true})); } var want=v===undefined?old||1:v;
      if(want===old){ r._d=true; r._r=new IDBDatabase(b); return dispatch(r,new Event('success')); }
      if(b.open.length){ if(!told){ told=true; b.open.slice().forEach(function(d){ dispatch(d,new IDBVersionChangeEvent('versionchange',{oldVersion:old,newVersion:want})); }); } if(b.open.length){ dispatch(r,new IDBVersionChangeEvent('blocked',{oldVersion:old,newVersion:want})); b.wait.push(go); return; } }
      var keep=new Map(Array.from(b.s,function(p){ var s=p[1]; return [p[0],Object.assign({},s,{r:s.r.slice(),i:new Map(s.i)})]; })), d=new IDBDatabase(b), t=new IDBTransaction(d,Array.from(b.s.keys()),'versionchange'); b.up=true; b.v=want; d._vt=t; r._d=true; r._r=d; r.transaction=t; t._go=true;
      t._after=function(ok){ b.up=false; d._vt=null; r.transaction=null; if(ok){ if(!d._x){ dispatch(r,new Event('success')); } else{ r._r=undefined; r._e=bad('The connection was closed.','AbortError'); dispatch(r,new Event('error',{bubbles:true,cancelable:true})); } } else{ b.v=old; b.s=keep; d.close(); r._r=undefined; r._e=t.error||bad('The transaction was aborted.','AbortError'); dispatch(r,new Event('error',{bubbles:true,cancelable:true})); } b.wait.splice(0).forEach(function(f){ st(f,0); }); };
      t._act=true; dispatch(r,new IDBVersionChangeEvent('upgradeneeded',{oldVersion:old,newVersion:want})); t._act=false; if(t._st<2) st(function(){ if(t._st<2) t._step(); },0); }; st(go,0); return r; }
  deleteDatabase(n){ n=String(n); var r=new IDBOpenDBRequest(), go=function(){ var b=baseLoad(n), old=b.v; if(b.open.length){ b.open.slice().forEach(function(d){ dispatch(d,new IDBVersionChangeEvent('versionchange',{oldVersion:old,newVersion:null})); }); if(b.open.length){ dispatch(r,new IDBVersionChangeEvent('blocked',{oldVersion:old,newVersion:null})); b.wait.push(go); return; } } if(b.t) g.clearTimeout(b.t); bases.delete(n); storeOp(2,2,n,null,0); r._d=true; dispatch(r,new IDBVersionChangeEvent('success',{oldVersion:old,newVersion:null})); }; st(go,0); return r; }
  databases(){ var l=storeOp(2,5,null,null,0)|0, a=[]; for(var i=0;i<l;i++){ var n=storeOp(2,4,null,null,i); a.push({name:n,version:baseLoad(n).v}); } bases.forEach(function(b){ if(b.v&&!a.some(function(x){ return x.name===b.n; })) a.push({name:b.n,version:b.v}); }); return Promise.resolve(a); } cmp(a,b){ return idbCmp(idbKey(a),idbKey(b)); }
}

/* ---- XPath 1.0 */
class XPathResult{ constructor(t,v){ hide(this,{_v:v,_i:0}); this.resultType=t; } get numberValue(){ return this._v; } get stringValue(){ return this._v; } get booleanValue(){ return this._v; } get snapshotLength(){ return this._v.length; } snapshotItem(i){ return this._v[i]||null; } get singleNodeValue(){ return this._v[0]||null; } iterateNext(){ return this._v[this._i++]||null; } get invalidIteratorState(){ return false; } }
['ANY_TYPE','NUMBER_TYPE','STRING_TYPE','BOOLEAN_TYPE','UNORDERED_NODE_ITERATOR_TYPE','ORDERED_NODE_ITERATOR_TYPE','UNORDERED_NODE_SNAPSHOT_TYPE','ORDERED_NODE_SNAPSHOT_TYPE','ANY_UNORDERED_NODE_TYPE','FIRST_ORDERED_NODE_TYPE'].forEach(function(n,i){ XPathResult[n]=XPathResult.prototype[n]=i; });
function xpath(src){
  var T=[], re=/\s*(?:(\d+(?:\.\d*)?|\.\d+)|("[^"]*"|'[^']*')|(::|\/\/|\.\.|<=|>=|!=|[\/@.,()\[\]|+=<>$*-])|([A-Za-z_\u00a1-\uffff][\w\u00a1-\uffff.-]*(?::(?!:)(?:[A-Za-z_][\w.-]*|\*))?))/y, m, at=0, i=0, err=function(){ return bad("The string '"+src+"' is not a valid XPath expression.",'SyntaxError'); };
  while(at<src.length){ if(/^\s*$/.test(src.slice(at))) break; re.lastIndex=at; m=re.exec(src); if(!m) throw err(); at=re.lastIndex; T.push(m[1]!==undefined?{n:Number(m[1])}:m[2]!==undefined?{s:m[2].slice(1,-1)}:m[3]!==undefined?{o:m[3]}:{w:m[4]}); }
  var is=function(o){ return T[i]&&T[i].o===o; }, eat=function(o){ if(!is(o)) throw err(); i++; }, word=function(w){ return T[i]&&T[i].w===w; }, isSet=Array.isArray, text=function(n){ return n.nodeType===2||n.nodeType===undefined?String(n.value):n.nodeType===9?n.documentElement.textContent:n.nodeType===3||n.nodeType===8?n.data:n.textContent; };
  var S=function(v){ return isSet(v)?v.length?text(v[0]):'':typeof v==='number'?(Object.is(v,-0)?'0':String(v)):String(v); }, N=function(v){ if(typeof v==='boolean') return v?1:0; if(typeof v==='number') return v; v=S(v).trim(); return /^-?(\d+(\.\d*)?|\.\d+)$/.test(v)?Number(v):NaN; }, B=function(v){ return isSet(v)?v.length>0:typeof v==='number'?!!v:typeof v==='string'?v.length>0:v; };
  var cmp=function(o,a,b){ var f=function(x,y){ if(o==='='||o==='!='){ var r=typeof x==='boolean'||typeof y==='boolean'?B(x)===B(y):typeof x==='number'||typeof y==='number'?N(x)===N(y):S(x)===S(y); return o==='='?r:typeof x==='number'||typeof y==='number'?N(x)!==N(y):!r; } x=N(x); y=N(y); return o==='<'?x<y:o==='>'?x>y:o==='<='?x<=y:x>=y; }; if(isSet(a)&&isSet(b)) return a.some(function(x){ return b.some(function(y){ return f(text(x),text(y)); }); }); if(isSet(a)) return typeof b==='boolean'?f(B(a),b):a.some(function(x){ return f(text(x),b); }); if(isSet(b)) return typeof a==='boolean'?f(a,B(b)):b.some(function(y){ return f(a,text(y)); }); return f(a,b); };
  var order=function(l){ var u=Array.from(new Set(l)); return u.sort(function(a,b){ if(a===b) return 0; var x=a.ownerElement&&a.nodeType===2?a.ownerElement:a, y=b.ownerElement&&b.nodeType===2?b.ownerElement:b; if(x===y) return a===x?-1:b===y?1:0; return x.compareDocumentPosition(y)&4?-1:1; }); };
  var bin=function(next,ops,f){ return function(){ var a=next(); for(;;){ var t=T[i], o=t&&(t.o||t.w); if(!t||ops.indexOf(o)<0) return a; i++; a=(function(a,b,o){ return function(c){ return f(o,a,b,c); }; })(a,next(),o); } }; };
  var axes={child:function(n){ return Array.from(n.childNodes||[]); },parent:function(n){ var p=n.nodeType===2?n.ownerElement:n.parentNode||(n===doc?null:n===doc.documentElement?doc:null); return p?[p]:[]; },self:function(n){ return [n]; },descendant:function(n){ var l=[]; (function f(x){ for(var c of Array.from(x.childNodes||[])){ l.push(c); f(c); } })(n); return l; },ancestor:function(n){ var l=[]; while((n=axes.parent(n)[0])) l.push(n); return l; },
    'descendant-or-self':function(n){ return [n].concat(axes.descendant(n)); },'ancestor-or-self':function(n){ return [n].concat(axes.ancestor(n)); },'following-sibling':function(n){ var l=[]; while((n=n.nextSibling)) l.push(n); return l; },'preceding-sibling':function(n){ var l=[]; while((n=n.previousSibling)) l.push(n); return l; },
    following:function(n){ var l=[]; for(;n&&n!==doc;n=n.parentNode) for(var s=n.nextSibling;s;s=s.nextSibling) l=l.concat(axes['descendant-or-self'](s)); return l; },preceding:function(n){ var l=[]; for(;n&&n!==doc;n=n.parentNode) for(var s=n.previousSibling;s;s=s.previousSibling) l=l.concat(axes['descendant-or-self'](s).reverse()); return l; },attribute:function(n){ return n.attributes?Array.from(n.attributes):[]; },namespace:function(){ return []; }};
  var step=function(){ var ax='child', test, pr=[]; if(is('.')){ i++; return {ax:'self',t:function(){ return true; },p:[]}; } if(is('..')){ i++; return {ax:'parent',t:function(){ return true; },p:[]}; } if(is('@')){ i++; ax='attribute'; } else if(T[i]&&T[i].w&&T[i+1]&&T[i+1].o==='::'){ ax=T[i].w; if(!axes[ax]) throw err(); i+=2; }
    var w=T[i]&&T[i].w; if(is('*')){ i++; test=function(n){ return ax==='attribute'||n.nodeType===1; }; } else if(w&&T[i+1]&&T[i+1].o==='('&&/^(node|text|comment|processing-instruction)$/.test(w)){ i+=2; if(T[i]&&T[i].s!==undefined) i++; eat(')'); test=w==='node'?function(){ return true; }:function(n){ return n.nodeType===(w==='text'?3:w==='comment'?8:7); }; } else if(w){ i++; var nm=w.replace(/^.*:/,''), lo=nm.toLowerCase(); test=ax==='attribute'?function(n){ return n.name===w||n.name===lo; }:function(n){ return n.nodeType===1&&(nm==='*'||n.localName===nm||n.localName===lo&&n.namespaceURI!=='http://www.w3.org/2000/svg'); }; } else throw err();
    while(is('[')){ i++; pr.push(expr()); eat(']'); } return {ax:ax,t:test,p:pr}; };
  var keep=function(l,p){ return l.filter(function(n,k){ var v=p({n:n,p:k+1,s:l.length}); return typeof v==='number'?v===k+1:B(v); }); }, walk=function(l,s){ var r=[]; l.forEach(function(n){ var a=axes[s.ax](n).filter(s.t); s.p.forEach(function(p){ a=keep(a,p); }); r=r.concat(a); }); return order(r); };
  var DS={ax:'descendant-or-self',t:function(){ return true; },p:[]}, steps=function(l){ for(;;){ if(is('/')) i++; else if(is('//')){ i++; l.push(DS); } else return l; l.push(step()); } };
  var path=function(){ var t=T[i], l=[], head=null, pr=[]; if(!t) throw err(); if(t.o==='('||t.s!==undefined||t.n!==undefined||t.o==='$'||(t.w&&T[i+1]&&T[i+1].o==='('&&!/^(node|text|comment|processing-instruction)$/.test(t.w))){ if(t.o==='('){ i++; head=expr(); eat(')'); } else if(t.s!==undefined){ i++; head=function(){ return t.s; }; } else if(t.n!==undefined){ i++; head=function(){ return t.n; }; } else if(t.o==='$') throw err(); else head=call2(); while(is('[')){ i++; pr.push(expr()); eat(']'); } steps(l); if(!pr.length&&!l.length) return head; return function(c){ var v=head(c); pr.forEach(function(p){ v=keep(v,p); }); l.forEach(function(s){ v=walk(v,s); }); return v; }; }
    var root=false; if(is('/')){ i++; root=true; if(!T[i]||!(T[i].w||is('.')||is('..')||is('@')||is('*'))) return function(c){ return [rootOf(c.n)]; }; } else if(is('//')){ i++; root=true; l.push(DS); } l.push(step()); steps(l); return function(c){ var v=[root?rootOf(c.n):c.n]; l.forEach(function(s){ v=walk(v,s); }); return v; }; };
  var rootOf=function(n){ if(n===doc||(n.isConnected&&n.ownerDocument===doc)) return doc; while(n.parentNode) n=n.parentNode; return n; };
  var call2=function(){ var f=T[i].w, a=[]; i+=2; if(!is(')')) for(;;){ a.push(expr()); if(is(',')) i++; else break; } eat(')'); var A=function(c,k){ return a[k]?a[k](c):[c.n]; }, F={ last:function(c){ return c.s; },position:function(c){ return c.p; },count:function(c){ return a[0](c).length; },id:function(c){ var v=a[0](c); return (isSet(v)?v.map(text).join(' '):S(v)).split(/\s+/).map(function(x){ return doc.getElementById(x); }).filter(Boolean); },'local-name':function(c){ var n=A(c,0)[0]; return n?n.localName||n.name||'':''; },name:function(c){ var n=A(c,0)[0]; return n?n.nodeType===1?n.localName:n.name||'':''; },'namespace-uri':function(c){ var n=A(c,0)[0]; return n&&n.namespaceURI||''; },string:function(c){ return S(A(c,0)); },concat:function(c){ return a.map(function(x){ return S(x(c)); }).join(''); },'starts-with':function(c){ return S(a[0](c)).startsWith(S(a[1](c))); },contains:function(c){ return S(a[0](c)).includes(S(a[1](c))); },'substring-before':function(c){ var s=S(a[0](c)), k=s.indexOf(S(a[1](c))); return k<0?'':s.slice(0,k); },'substring-after':function(c){ var s=S(a[0](c)), t=S(a[1](c)), k=s.indexOf(t); return k<0?'':s.slice(k+t.length); },substring:function(c){ var s=S(a[0](c)), b=Math.round(N(a[1](c))), e=a[2]?b+Math.round(N(a[2](c))):Infinity; return Array.from(s).filter(function(x,k){ return k+1>=b&&k+1<e; }).join(''); },'string-length':function(c){ return Array.from(S(A(c,0))).length; },'normalize-space':function(c){ return S(A(c,0)).trim().replace(/\s+/g,' '); },translate:function(c){ var s=S(a[0](c)), x=Array.from(S(a[1](c))), y=Array.from(S(a[2](c))); return Array.from(s).map(function(h){ var k=x.indexOf(h); return k<0?h:y[k]||''; }).join(''); },boolean:function(c){ return B(a[0](c)); },not:function(c){ return !B(a[0](c)); },true:function(){ return true; },false:function(){ return false; },lang:function(c){ var n=c.n.closest&&c.n.closest('[lang]'), l=S(a[0](c)).toLowerCase(), v=n?n.getAttribute('lang').toLowerCase():''; return v===l||v.startsWith(l+'-'); },number:function(c){ return N(A(c,0)); },sum:function(c){ return a[0](c).reduce(function(t,n){ return t+N(text(n)); },0); },floor:function(c){ return Math.floor(N(a[0](c))); },ceiling:function(c){ return Math.ceil(N(a[0](c))); },round:function(c){ return Math.round(N(a[0](c))); } }; if(!Object.prototype.hasOwnProperty.call(F,f)) throw err(); return F[f]; };
  var union=function(){ var a=path(); while(is('|')){ i++; a=(function(a,b){ return function(c){ return order(a(c).concat(b(c))); }; })(a,path()); } return a; }, unary=function(){ if(is('-')){ i++; var a=unary(); return function(c){ return -N(a(c)); }; } return union(); };
  var num=function(o,a,b,c){ a=N(a(c)); b=N(b(c)); return o==='+'?a+b:o==='-'?a-b:o==='*'?a*b:o==='div'?a/b:a%b; }, mul=bin(unary,['*','div','mod'],num), sum=bin(mul,['+','-'],num), rel=function(o,a,b,c){ return cmp(o,a(c),b(c)); }, lt=bin(sum,['<','>','<=','>='],rel), eq=bin(lt,['=','!='],rel), and=bin(eq,['and'],function(o,a,b,c){ return B(a(c))&&B(b(c)); }), expr=bin(and,['or'],function(o,a,b,c){ return B(a(c))||B(b(c)); });
  var e=expr(); if(i<T.length) throw err(); return function(n,type){ var v=e({n:n||doc,p:1,s:1}), t=type||0; if(!t) t=isSet(v)?4:typeof v==='number'?1:typeof v==='string'?2:3; if(t>3&&!isSet(v)) throw new TypeError('The result is not a node set, and therefore cannot be converted to the desired type.'); return new XPathResult(t,t===1?N(v):t===2?S(v):t===3?B(v):v); };
}
class XPathExpression{ constructor(s){ hide(this,{_f:xpath(String(s))}); } evaluate(n,t){ return this._f(n,t); } }
var xpathDoc={ evaluate:function(s,n,r,t){ return new XPathExpression(s).evaluate(n,t); },createExpression:function(s){ return new XPathExpression(s); },createNSResolver:function(n){ return n; } };
class XPathEvaluator{} hide(XPathEvaluator.prototype,xpathDoc); hide(Document.prototype,xpathDoc);

/* localStorage tells when there is no room */
if(g.localStorage){ var set0=storeOp; g.__qjs_storage_op=function(s,op,k,v,i){ var r=set0(s,op,k,v,i); if(op===1&&r===null) throw bad("Failed to execute 'setItem' on 'Storage': Setting the value of '"+k+"' exceeded the quota.",'QuotaExceededError'); return r; }; Object.defineProperty(g,'__qjs_storage_op',{enumerable:false}); }
pub({TextDecoder,TextEncoder,FormData,FormDataEvent,Headers,Response,Request,fetch,XMLHttpRequest,XMLHttpRequestUpload,XMLHttpRequestEventTarget,WebSocket,EventSource,CompressionStream,DecompressionStream,CryptoKey,SubtleCrypto,Crypto,
  indexedDB:new IDBFactory(),IDBFactory,IDBDatabase,IDBTransaction,IDBObjectStore,IDBIndex,IDBCursor,IDBCursorWithValue,IDBRequest,IDBOpenDBRequest,IDBKeyRange,IDBVersionChangeEvent,DOMStringList,XPathResult,XPathExpression,XPathEvaluator});
