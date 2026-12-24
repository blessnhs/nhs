/* js_dom2.js - second part of js_dom.js, put at its end by js_dom_make.py: canvas drawing, custom elements, shadow trees,
 * Intl, Blob and files, ranges, animations, workers and other parts of the web platform */
/* Only somebody who has just clicked or typed can have a page put something on the clipboard */
function toClip(t){ if(g.performance.now()-touched>5000) return false; D(52,ROOT,0,String(t)); return true; }
function pub(o){ for(var k in o) try{ Object.defineProperty(g,k,{value:o[k],writable:true,configurable:true,enumerable:false}); }catch(e){} }
function patch(C,o){ Object.defineProperties(C.prototype||C,Object.getOwnPropertyDescriptors(o)); }
function utf8(s){ return new TextEncoder().encode(s); }
function text8(b){ return new TextDecoder().decode(b); }
function bytesOf(x){
  if(x instanceof Blob) return x._b; if(x instanceof ArrayBuffer) return new Uint8Array(x);
  if(ArrayBuffer.isView(x)) return new Uint8Array(x.buffer,x.byteOffset,x.byteLength); return utf8(String(x));
}
var base64=g.__b64, unb64=g.__unb64, png0=g.__png; delete g.__b64; delete g.__unb64; delete g.__png;
function unbase64(s){ var b=unb64(String(s)); if(!b) throw new DOMException('The string to be decoded is not correctly encoded.','InvalidCharacterError'); return new Uint8Array(b); }
function latin(b){ var a=[]; for(var i=0;i<b.length;i+=4096) a.push(String.fromCharCode.apply(null,b.subarray(i,i+4096))); return a.join(''); }
function btoa(s){ s=String(s); var b=new Uint8Array(s.length); for(var i=0;i<s.length;i++){ var c=s.charCodeAt(i); if(c>255) throw new DOMException('The string to be encoded contains characters outside of the Latin1 range.','InvalidCharacterError'); b[i]=c; } return base64(b); }
function atob(s){ return latin(unbase64(s)); }

/* ---- Blob, File, FileReader, blob: addresses */
class Blob{
  constructor(parts,o){ var l=0,at=0,a=Array.from(parts||[],bytesOf); a.forEach(function(x){ l+=x.length; }); var b=new Uint8Array(l); a.forEach(function(x){ b.set(x,at); at+=x.length; });
    Object.defineProperty(this,'_b',{value:b}); this.size=l; this.type=o&&o.type?String(o.type).toLowerCase():''; }
  slice(a,b,t){ return new Blob([this._b.slice(a,b)],{type:t||''}); }
  text(){ return Promise.resolve(text8(this._b)); } arrayBuffer(){ return Promise.resolve(this._b.slice().buffer); } bytes(){ return Promise.resolve(this._b.slice()); }
  stream(){ var b=this._b; return new ReadableStream({start:function(c){ if(b.length) c.enqueue(b.slice()); c.close(); }}); }
  get [Symbol.toStringTag](){ return 'Blob'; }
}
class File extends Blob{ constructor(p,n,o){ super(p,o); this.name=String(n); this.lastModified=o&&o.lastModified||Date.now(); } get [Symbol.toStringTag](){ return 'File'; } }
function handlers(C,l){ l.split(' ').forEach(function(t){ var k='on'+t,v='_'+k; Object.defineProperty(C.prototype,k,{configurable:true,get:function(){ return this[v]||null; },set:function(f){ Object.defineProperty(this,v,{value:f,writable:true,configurable:true,enumerable:false}); }}); }); }
class FileReader extends EventTarget{
  constructor(){ super(); this.readyState=0; this.result=null; this.error=null; }
  _go(f){ var s=this; s.readyState=1; st(function(){ if(s.readyState!==1) return; s.result=f(); s.readyState=2; dispatch(s,new Event('load')); dispatch(s,new Event('loadend')); },0); }
  readAsText(b){ this._go(function(){ return text8(b._b); }); } readAsArrayBuffer(b){ this._go(function(){ return b._b.slice().buffer; }); } readAsBinaryString(b){ this._go(function(){ return latin(b._b); }); }
  readAsDataURL(b){ this._go(function(){ return dataURL(b); }); } abort(){ this.readyState=2; dispatch(this,new Event('abort')); }
}
handlers(FileReader,'load loadend loadstart progress error abort'); Object.assign(FileReader,{EMPTY:0,LOADING:1,DONE:2});
function dataURL(b){ return 'data:'+(b.type||'application/octet-stream')+';base64,'+base64(b._b); }
var blobs=new Map(), blobNo=0;
URLx.createObjectURL=function(b){ var u='blob:'+g.location.origin+'/'+(g.crypto.randomUUID?g.crypto.randomUUID():++blobNo); blobs.set(u,b); return u; };
URLx.revokeObjectURL=function(u){ st(function(){ blobs.delete(String(u)); },3000); };
/* Pictures and sheets of a blob: address become data: addresses, which the page engine reads by itself */
var setAttr=Element.prototype.setAttribute;
Element.prototype.setAttribute=function(n,v){ if(typeof v==='string'&&v.slice(0,5)==='blob:'&&blobs.has(v)&&!(this instanceof HTMLAnchorElement||this instanceof HTMLScriptElement)&&blobs.get(v) instanceof Blob) v=dataURL(blobs.get(v)); setAttr.call(this,n,v); };
var http0=http;
http=function(m,u,h,b){
  if(/^blob:/.test(u)){ var x=blobs.get(u); return x instanceof Blob?{ok:true,status:200,body:text8(x._b),bytes:x._b,headers:'content-type: '+x.type}:{ok:false,status:0,body:'',headers:''}; }
  if(/^data:/i.test(u)){ var c=u.indexOf(','), t=u.slice(5,c), y=/;base64/i.test(t)?unbase64(u.slice(c+1).replace(/\s/g,'')):utf8(decodeURIComponent(u.slice(c+1))); return {ok:true,status:200,body:text8(y),bytes:y,headers:'content-type: '+(t.replace(/;base64/i,'')||'text/plain')}; }
  return http0(m,u,h,b);
};
g.__qjs_http_sync=function(m,u,h,b){ return http(m,/^(blob|data):/i.test(u)?u:abs(u),h||'',b||''); };

/* ---- streams */
class ReadableStream{
  constructor(src){ src=src||{}; var s=this; s.locked=false; s._q=[]; s._w=[]; s._done=false; s._src=src;
    s._c={desiredSize:1,enqueue:function(v){ if(s._w.length) s._w.shift().ok({value:v,done:false}); else s._q.push(v); },close:function(){ s._done=true; s._w.splice(0).forEach(function(w){ w.ok({value:undefined,done:true}); }); },error:function(e){ s._err=e||new Error('stream'); s._w.splice(0).forEach(function(w){ w.no(s._err); }); }};
    try{ s._st=Promise.resolve(src.start&&src.start(s._c)); }catch(e){ s._c.error(e); } }
  _read(){ var s=this; if(s._q.length) return Promise.resolve({value:s._q.shift(),done:false}); if(s._err) return Promise.reject(s._err); if(s._done) return Promise.resolve({value:undefined,done:true});
    return new Promise(function(ok,no){ s._w.push({ok:ok,no:no}); if(s._src.pull) Promise.resolve(s._st).then(function(){ return s._src.pull(s._c); }).catch(function(e){ s._c.error(e); }); }); }
  getReader(){ var s=this; if(s.locked) throw new TypeError('ReadableStream is locked'); s.locked=true; return {read:function(){ return s._read(); },releaseLock:function(){ s.locked=false; },cancel:function(r){ return s.cancel(r); },closed:Promise.resolve()}; }
  cancel(r){ this._done=true; this._q=[]; if(this._src.cancel) this._src.cancel(r); return Promise.resolve(); }
  tee(){ var s=this, a=[], mk=function(){ var q=[],st2; a.push({push:function(x){ x.done?st2.close():st2.enqueue(x.value); }}); return new ReadableStream({start:function(c){ st2=c; }}); }, x=mk(), y=mk(); s.locked=true; (function f(){ s._read().then(function(r){ a.forEach(function(k){ k.push(r); }); if(!r.done) f(); }); })(); return [x,y]; }
  pipeThrough(t){ this.pipeTo(t.writable); return t.readable; }
  pipeTo(w){ var r=this.getReader(), k=w.getWriter(); return (function f(){ return r.read().then(function(x){ return x.done?k.close():Promise.resolve(k.write(x.value)).then(f); }); })(); }
  [Symbol.asyncIterator](){ var r=this.getReader(); return {next:function(){ return r.read(); },return:function(){ return Promise.resolve({done:true}); },[Symbol.asyncIterator]:function(){ return this; }}; }
}
class WritableStream{ constructor(s){ this._s=s||{}; this.locked=false; if(this._s.start) this._s.start({error:NO}); } getWriter(){ var s=this._s; return {ready:Promise.resolve(),closed:Promise.resolve(),desiredSize:1,write:function(v){ return Promise.resolve(s.write&&s.write(v,{error:NO})); },close:function(){ return Promise.resolve(s.close&&s.close()); },abort:function(r){ return Promise.resolve(s.abort&&s.abort(r)); },releaseLock:NO}; } }
class TransformStream{ constructor(t){ t=t||{}; var c, r=this.readable=new ReadableStream({start:function(x){ c=x; }}); c.terminate=c.close; if(t.start) t.start(c);
  this.writable=new WritableStream({write:function(v){ return t.transform?t.transform(v,c):c.enqueue(v); },close:function(){ return Promise.resolve(t.flush&&t.flush(c)).then(function(){ c.close(); }); }}); } }
class TextDecoderStream extends TransformStream{ constructor(){ super({transform:function(v,c){ c.enqueue(text8(v)); }}); } }
class TextEncoderStream extends TransformStream{ constructor(){ super({transform:function(v,c){ c.enqueue(utf8(String(v))); }}); } }
/* Bodies of requests that are not text */
patch(Response,{
  _raw(){ return this._y||(this._y=utf8(this._b)); },
  arrayBuffer(){ this.bodyUsed=true; return Promise.resolve(this._raw().slice().buffer); }, bytes(){ return Promise.resolve(this._raw().slice()); },
  blob(){ this.bodyUsed=true; return Promise.resolve(new Blob([this._raw()],{type:this.headers.get('content-type')||''})); },
  formData(){ var f=new FormData(); new g.URLSearchParams(this._b).forEach(function(v,k){ f.append(k,v); }); return Promise.resolve(f); },
  get body(){ var s=this; return s._s||(s._s=s._raw().length?new ReadableStream({start:function(c){ c.enqueue(s._raw()); c.close(); }}):null); }
});
Response.json=function(d,o){ o=Object.assign({},o); o.headers=new Headers(o.headers); o.headers.set('content-type','application/json'); return new Response(JSON.stringify(d),o); };
Response.error=function(){ return new Response('',{status:0}); };
Response.redirect=function(u,s){ return new Response('',{status:s||302,headers:{location:String(u)}}); };

/* ---- workers: they run in the page, after what is running now */
function Port(){ return new MessagePort(); }
class MessagePort extends EventTarget{ postMessage(d){ var o=this._o; if(!o) return; d=clone(d); st(function(){ if(!o._x) dispatch(o,new MessageEvent('message',{data:d})); },0); } start(){} close(){ this._x=true; } }
handlers(MessagePort,'message messageerror');
class MessageChannel{ constructor(){ this.port1=Port(); this.port2=Port(); this.port1._o=this.port2; this.port2._o=this.port1; } }
var channels=[];
class BroadcastChannel extends EventTarget{ constructor(n){ super(); this.name=String(n); channels.push(this); } postMessage(d){ var s=this; d=clone(d); channels.forEach(function(c){ if(c!==s&&c.name===s.name) st(function(){ dispatch(c,new MessageEvent('message',{data:d})); },0); }); } close(){ var s=this; channels=channels.filter(function(c){ return c!==s; }); } }
handlers(BroadcastChannel,'message');
class Worker extends EventTarget{
  constructor(u,o){ super(); var w=this, box=new EventTarget(), own=Object.create(null); w._box=box; handlersOn(box); u=abs(String(u));
    own.self=own.globalThis=null; own.postMessage=function(d){ d=clone(d); st(function(){ if(!w._x) dispatch(w,new MessageEvent('message',{data:d})); },0); }; own.close=function(){ w._x=true; };
    own.addEventListener=function(t,f,p){ add(box,t,f,p); }; own.removeEventListener=function(t,f,p){ del(box,t,f,p); }; own.document=own.window=undefined; own.name=o&&o.name||''; own.location=parts(u); own.location.href=u;
    own.importScripts=function(){ for(var x of arguments){ var r=http('GET',resolve(String(x),u),'',''); if(!r.ok) throw new DOMException('importScripts','NetworkError'); run(r.body); } };
    var scope=new Proxy(own,{ has:function(t,k){ return typeof k==='string'; }, get:function(t,k){ if(k===Symbol.unscopables) return undefined; if(k in own) return own[k]; var v=g[k]; if(v===undefined&&!(k in g)) throw new ReferenceError(String(k)+' is not defined'); return typeof v==='function'&&!v.prototype?v.bind(g):v; },
      set:function(t,k,v){ if(k==='onmessage'||k==='onerror') box[k]=v; own[k]=v; return true; } });
    own.self=own.globalThis=new Proxy(own,{get:function(t,k){ return k in own?own[k]:g[k]; },set:function(t,k,v){ if(k==='onmessage') box[k]=v; own[k]=v; return true; }});
    function run(s){ new Function('__s','with(__s){'+s+'\n}').call(own.self,scope); }
    w._go=new Promise(function(ok){ st(function(){ try{ var r=http('GET',u,'',''); if(!r.ok) throw new Error('Worker '+u); if(!w._x) run(r.body); }catch(e){ report(e); var x=new Event('error'); x.message=String(e); dispatch(w,x); } ok(); },0); }); }
  postMessage(d){ var w=this; d=clone(d); w._go.then(function(){ st(function(){ if(!w._x) dispatch(w._box,new MessageEvent('message',{data:d})); },0); }); }
  terminate(){ this._x=true; }
}
function handlersOn(o){ o.onmessage=null; }
handlers(Worker,'message error messageerror');
/* There is no lasting connection here: a page sees what it sees on a line that lets none through, and can use its other way */
class WebSocket extends EventTarget{ constructor(u){ super(); this.url=String(u); this.readyState=0; this.protocol=this.extensions=''; this.bufferedAmount=0; this.binaryType='blob'; var s=this; st(function(){ if(s.readyState===3) return; s.readyState=3; dispatch(s,new Event('error')); s._end(1006); },50); }
  _end(c){ var e=new Event('close'); e.code=c; e.reason=''; e.wasClean=false; dispatch(this,e); } send(){ if(!this.readyState) throw new DOMException('Still in CONNECTING state.','InvalidStateError'); } close(){ if(this.readyState===3) return; this.readyState=3; var s=this; st(function(){ s._end(1006); },0); } }
handlers(WebSocket,'open message error close');
class EventSource extends EventTarget{ constructor(u){ super(); this.url=abs(u); this.readyState=0; this.withCredentials=false; var s=this; st(function(){ if(s.readyState===2) return; s.readyState=2; dispatch(s,new Event('error')); },50); } close(){ this.readyState=2; } }
handlers(EventSource,'open message error');
[WebSocket,EventSource].forEach(function(C,i){ (i?['CONNECTING','OPEN','CLOSED']:['CONNECTING','OPEN','CLOSING','CLOSED']).forEach(function(n,k){ C[n]=C.prototype[n]=k; }); });

function clone(v,seen){
  if(typeof v==='function'||typeof v==='symbol') throw new DOMException('could not be cloned.','DataCloneError');
  if(v===null||typeof v!=='object') return v;
  seen=seen||new Map(); if(seen.has(v)) return seen.get(v);
  var r, put=function(x){ seen.set(v,x); return x; };
  if(v instanceof Date) return put(new Date(v.getTime())); if(v instanceof RegExp) return put(new RegExp(v.source,v.flags)); if(v instanceof Blob||v instanceof ImageData) return v;
  if(v instanceof ArrayBuffer) return put(v.slice(0)); if(ArrayBuffer.isView(v)) return put(v instanceof DataView?new DataView(v.buffer.slice(0),v.byteOffset,v.byteLength):new v.constructor(v));
  if(v instanceof Map){ r=put(new Map()); v.forEach(function(b,a){ r.set(clone(a,seen),clone(b,seen)); }); return r; }
  if(v instanceof Set){ r=put(new Set()); v.forEach(function(a){ r.add(clone(a,seen)); }); return r; }
  if(v instanceof Error){ r=put(new (g[v.name]&&g[v.name].prototype instanceof Error?g[v.name]:Error)(v.message)); r.stack=v.stack; return r; }
  if(v instanceof Node) throw new DOMException('could not be cloned.','DataCloneError'); if(v instanceof MessagePort) return v;
  if(v instanceof Number||v instanceof String||v instanceof Boolean) return Object(v.valueOf());
  r=put(Array.isArray(v)?new Array(v.length):{}); Object.keys(v).forEach(function(k){ r[k]=clone(v[k],seen); }); return r;
}

/* ---- crypto.subtle: check sums and HMAC */
function sha(name,m){
  name=String(name&&name.name||name).toUpperCase(); m=bytesOf(m); var big=name==='SHA-384'||name==='SHA-512', B=big?128:64, n=m.length, L=((n+(big?17:9)+B-1)/B|0)*B, p=new Uint8Array(L), v=new DataView(p.buffer), i, j, a;
  p.set(m); p[n]=128; v.setUint32(L-8,Math.floor(n/0x20000000)); v.setUint32(L-4,n*8>>>0);
  var out=function(h,b){ var r=new Uint8Array(h.length*4); h.forEach(function(x,k){ new DataView(r.buffer).setUint32(k*4,x>>>0); }); return r.slice(0,b); };
  if(name==='SHA-1'){
    var h=[0x67452301,0xEFCDAB89,0x98BADCFE,0x10325476,0xC3D2E1F0], w=new Int32Array(80);
    for(i=0;i<L;i+=64){ for(j=0;j<80;j++) w[j]=j<16?v.getInt32(i+j*4):(a=w[j-3]^w[j-8]^w[j-14]^w[j-16],a<<1|a>>>31); a=h.slice();
      for(j=0;j<80;j++){ var f=j<20?(a[1]&a[2]|~a[1]&a[3])+0x5A827999:j<40?(a[1]^a[2]^a[3])+0x6ED9EBA1:j<60?(a[1]&a[2]|a[1]&a[3]|a[2]&a[3])+0x8F1BBCDC:(a[1]^a[2]^a[3])+0xCA62C1D6, t=((a[0]<<5|a[0]>>>27)+f+a[4]+w[j])|0; a=[t,a[0],a[1]<<30|a[1]>>>2,a[2],a[3]]; }
      for(j=0;j<5;j++) h[j]=h[j]+a[j]|0; }
    return out(h,20);
  }
  if(!shaK.length){ for(var q=2,c=0;c<80;q++){ for(i=2;i*i<=q&&q%i;i++); if(i*i<=q) continue; var r3=function(s,k){ /* first 64 bits behind the point of a root */ var lo=0n, hi=1n<<72n, N=BigInt(q)<<BigInt(64*k); while(hi-lo>1n){ var md=lo+hi>>1n; if(md**BigInt(k)<=N) lo=md; else hi=md; } return lo&0xFFFFFFFFFFFFFFFFn; }; shaK.push(r3(q,3)); if(c<16) shaH.push(r3(q,2)); c++; } }
  if(!big){
    var K=shaK.slice(0,64).map(function(x){ return Number(x>>32n)|0; }), s=shaH.slice(0,8).map(function(x){ return Number(x>>32n)|0; }), W=new Int32Array(64), R=function(x,k){ return x>>>k|x<<32-k; };
    if(name!=='SHA-256') throw new DOMException('Unrecognized name.','NotSupportedError');
    for(i=0;i<L;i+=64){ for(j=0;j<64;j++) W[j]=j<16?v.getInt32(i+j*4):(R(W[j-2],17)^R(W[j-2],19)^W[j-2]>>>10)+W[j-7]+(R(W[j-15],7)^R(W[j-15],18)^W[j-15]>>>3)+W[j-16];
      var A=s[0],b=s[1],C=s[2],d=s[3],e=s[4],F=s[5],G=s[6],H2=s[7];
      for(j=0;j<64;j++){ var t1=H2+(R(e,6)^R(e,11)^R(e,25))+(e&F^~e&G)+K[j]+W[j]|0, t2=(R(A,2)^R(A,13)^R(A,22))+(A&b^A&C^b&C)|0; H2=G; G=F; F=e; e=d+t1|0; d=C; C=b; b=A; A=t1+t2|0; }
      [A,b,C,d,e,F,G,H2].forEach(function(x,k){ s[k]=s[k]+x|0; }); }
    return out(s,32);
  }
  var M=0xFFFFFFFFFFFFFFFFn, T=function(x,k){ return (x>>k|x<<64n-k)&M; }, z=name==='SHA-512'?shaH.slice(0,8):shaH.slice(8,16), X=[];
  for(i=0;i<L;i+=128){ for(j=0;j<80;j++) X[j]=j<16?v.getBigUint64(i+j*8):(T(X[j-2],19n)^T(X[j-2],61n)^X[j-2]>>6n)+X[j-7]+(T(X[j-15],1n)^T(X[j-15],8n)^X[j-15]>>7n)+X[j-16]&M;
    a=z.slice(); for(j=0;j<80;j++){ var u1=a[7]+(T(a[4],14n)^T(a[4],18n)^T(a[4],41n))+(a[4]&a[5]^(a[4]^M)&a[6])+shaK[j]+X[j]&M, u2=(T(a[0],28n)^T(a[0],34n)^T(a[0],39n))+(a[0]&a[1]^a[0]&a[2]^a[1]&a[2])&M; a=[u1+u2&M,a[0],a[1],a[2],a[3]+u1&M,a[4],a[5],a[6]]; }
    for(j=0;j<8;j++) z[j]=z[j]+a[j]&M; }
  var o=new Uint8Array(64); z.forEach(function(x,k){ new DataView(o.buffer).setBigUint64(k*8,x); }); return o.slice(0,name==='SHA-512'?64:48);
}
var shaK=[], shaH=[];
function hmac(h,k,m){ var B=/384|512/.test(h)?128:64, a=new Uint8Array(B), b=new Uint8Array(B), i; k=bytesOf(k); if(k.length>B) k=sha(h,k); a.set(k); b.set(k); for(i=0;i<B;i++){ a[i]^=0x36; b[i]^=0x5c; } var j=function(x,y){ var r=new Uint8Array(x.length+y.length); r.set(x); r.set(y,x.length); return r; }; return sha(h,j(b,sha(h,j(a,bytesOf(m))))); }
function soon(f){ return new Promise(function(ok){ ok(f()); }); }
function hashOf(a,k){ var h=a&&a.hash||k&&k.algorithm&&k.algorithm.hash||'SHA-256'; return h.name||h; }
if(g.crypto) g.crypto.subtle={
  digest:function(a,d){ return soon(function(){ return sha(a,d).buffer; }); },
  importKey:function(f,d,a,x,u){ return soon(function(){ if(f!=='raw'||(a.name||a)!=='HMAC') throw new DOMException('not supported','NotSupportedError'); return {type:'secret',algorithm:{name:'HMAC',hash:{name:hashOf(a)}},extractable:!!x,usages:u,_k:bytesOf(d).slice()}; }); },
  sign:function(a,k,d){ return soon(function(){ if((a.name||a)!=='HMAC') throw new DOMException('not supported','NotSupportedError'); return hmac(hashOf(0,k),k._k,d).buffer; }); },
  verify:function(a,k,s,d){ return soon(function(){ var r=hmac(hashOf(0,k),k._k,d); s=bytesOf(s); return r.length===s.length&&r.every(function(x,i){ return x===s[i]; }); }); }
};

/* ---- Intl and dates in the way of a country */
var DAYS={ko:['일요일','월요일','화요일','수요일','목요일','금요일','토요일'],en:['Sunday','Monday','Tuesday','Wednesday','Thursday','Friday','Saturday'],ja:['日曜日','月曜日','火曜日','水曜日','木曜日','金曜日','土曜日']};
var MONTHS='January February March April May June July August September October November December'.split(' ');
var ZONES={'UTC':0,'GMT':0,'Etc/UTC':0,'Asia/Seoul':540,'Asia/Tokyo':540,'Asia/Shanghai':480,'Asia/Hong_Kong':480,'Asia/Taipei':480,'Asia/Singapore':480,'Asia/Bangkok':420,'Asia/Ho_Chi_Minh':420,'Asia/Kolkata':330,'Asia/Dubai':240};
function langOf(l){ l=Array.isArray(l)?l[0]:l; return String(l||g.navigator.language||'ko-KR'); }
function localZone(){ var m=-new Date().getTimezoneOffset(); return m===540?'Asia/Seoul':m===480?'Asia/Shanghai':'UTC'; }
class Formatter{ constructor(l,o){ Object.defineProperty(this,'l',{value:langOf(l)}); Object.defineProperty(this,'o',{value:Object.assign({},o)}); } static supportedLocalesOf(l){ return [].concat(l||[]); } }
var MONEY={KRW:['₩',0],USD:['$',2],EUR:['€',2],JPY:['¥',0],GBP:['£',2],CNY:['CN¥',2],VND:['₫',0],INR:['₹',2]};
class NumberFormat extends Formatter{
  constructor(l,o){ super(l,o); var s=this; o=s.o; Object.defineProperty(s,'format',{value:function(v){ return s.formatToParts(v).map(function(p){ return p.value; }).join(''); }}); if(o.style==='currency'&&!o.currency) throw new TypeError('Currency code is required with currency style.'); }
  formatToParts(v){
    var o=this.o, big=typeof v==='bigint', n=big?v:Number(v), neg=big?n<0n:n<0||Object.is(n,-0)&&false, out=[], ko=/^(ko|ja|zh)/.test(this.l), cur=o.style==='currency'?(MONEY[o.currency.toUpperCase()]||[o.currency.toUpperCase()+'\u00a0',2]):null, min=o.minimumFractionDigits, max=o.maximumFractionDigits, unit='', s;
    if(!big&&n!==n) return [{type:'nan',value:'NaN'}];
    if(neg) n=-n; if(o.style==='percent') n=big?n*100n:n*100;
    if(o.notation==='compact'){ var st1=ko?[[1e12,'조'],[1e8,'억'],[1e4,'만'],[1e3,'천']]:[[1e12,'T'],[1e9,'B'],[1e6,'M'],[1e3,'K']]; n=Number(n); for(var u of st1) if(n>=u[0]){ n/=u[0]; unit=u[1]; break; } if(max===undefined) max=n<100&&unit?(n<10||ko?1:0):0; if(min===undefined) min=0; }
    if(min===undefined) min=cur?Math.min(cur[1],max===undefined?cur[1]:max):0; if(max===undefined) max=Math.max(min,cur?cur[1]:o.style==='percent'?0:3);
    if(neg||o.signDisplay==='always'||(o.signDisplay==='exceptZero'&&n)) out.push({type:neg?'minusSign':'plusSign',value:neg?'-':'+'});
    if(cur) out.push({type:'currency',value:o.currencyDisplay==='code'?o.currency+'\u00a0':o.currencyDisplay==='name'?'':cur[0]});
    if(n===Infinity) out.push({type:'infinity',value:'∞'});
    else{
      if(o.maximumSignificantDigits&&!big){ s=n?Number(n.toPrecision(o.maximumSignificantDigits)).toString():'0'; if(/e/.test(s)) s=Number(s).toLocaleString===undefined?s:BigInt(Math.round(Number(s))).toString(); }
      else{ s=big?String(n):n>=1e21?BigInt(n).toString():roundTo(n,Math.min(max,20)); }
      var d=s.split('.'), i=d[0], f=d[1]||''; while(f.length>min&&f[f.length-1]==='0'&&!o.maximumSignificantDigits) f=f.slice(0,-1); while(f.length<min) f+='0'; while(i.length<(o.minimumIntegerDigits||1)) i='0'+i;
      var de=/^(de|es|it|nl|pt|id|tr|vi)/.test(this.l), sp=/^(fr|ru|pl|cs|sv|nb|fi|uk)/.test(this.l);
      if(o.useGrouping!==false&&o.useGrouping!=='false'){ var q=i.split(/(?=(?:\d{3})+$)/); q.forEach(function(x,k){ if(k) out.push({type:'group',value:de?'.':sp?'\u00a0':','}); out.push({type:'integer',value:x}); }); } else out.push({type:'integer',value:i});
      if(f) out.push({type:'decimal',value:de||sp?',':'.'},{type:'fraction',value:f});
    }
    if(unit) out.push({type:'compact',value:unit}); if(o.style==='percent') out.push({type:'percentSign',value:'%'});
    if(o.style==='unit') out.push({type:'unit',value:({celsius:'°C',percent:'%',kilometer:' km',meter:' m',kilogram:' kg',gram:' g',byte:' byte',kilobyte:' kB',megabyte:' MB',gigabyte:' GB',second:' sec',minute:' min',hour:' hr',day:' day',liter:' L'})[o.unit]||' '+o.unit});
    if(cur&&o.currencyDisplay==='name') out.push({type:'currency',value:ko&&o.currency==='KRW'?' 대한민국 원':' '+o.currency});
    return out;
  }
  resolvedOptions(){ return Object.assign({locale:this.l,numberingSystem:'latn',style:'decimal',minimumFractionDigits:0,maximumFractionDigits:3},this.o); }
}
/* Halves go away from zero, also where the number itself lies a little under */
function roundTo(n,k){ var s=n.toString(), m=/^(\d+)\.(\d+)$/.exec(s); if(!m) return n.toFixed(k); if(m[2].length<=k) return s; var b=BigInt(m[1]+m[2].slice(0,k))+(m[2].charCodeAt(k)>=53?1n:0n), t=b.toString().padStart(k+1,'0'); return k?t.slice(0,-k)+'.'+t.slice(-k):t; }
class DateTimeFormat extends Formatter{
  constructor(l,o){ super(l,o); var s=this; Object.defineProperty(s,'format',{value:function(d){ return s.formatToParts(d).map(function(p){ return p.value; }).join(''); }}); if(s.o.timeZone&&!(s.o.timeZone in ZONES)&&!/^[A-Za-z_]+\/[A-Za-z_\/+-]+$|^UTC$|^[+-]\d\d:?\d\d$/.test(s.o.timeZone)) throw new RangeError('Invalid time zone specified: '+s.o.timeZone); }
  formatToParts(d){
    var o=Object.assign({},this.o), l=this.l.slice(0,2), out=[], put=function(t,v){ out.push({type:t,value:String(v)}); }, lit=function(v){ if(out.length&&out[out.length-1].type==='literal') out[out.length-1].value+=v; else put('literal',v); }, p2=function(n){ return n<10?'0'+n:''+n; };
    d=d===undefined?new Date():new Date(d); if(isNaN(d)) throw new RangeError('Invalid time value');
    var z=o.timeZone, off=z===undefined?-d.getTimezoneOffset():z in ZONES?ZONES[z]:/^[+-]\d/.test(z)?(z[0]==='-'?-1:1)*(+z.slice(1,3)*60+ +z.slice(-2)):-d.getTimezoneOffset(), t=new Date(d.getTime()+off*60000);
    var Y=t.getUTCFullYear(), M=t.getUTCMonth(), D1=t.getUTCDate(), w=t.getUTCDay(), h=t.getUTCHours(), m=t.getUTCMinutes(), s=t.getUTCSeconds();
    if(o.dateStyle){ o.year=o.dateStyle==='short'&&l!=='ko'?'2-digit':o.dateStyle==='short'?'2-digit':'numeric'; o.month=o.dateStyle==='short'||(o.dateStyle==='medium'&&l!=='en')?'numeric':o.dateStyle==='medium'?'short':'long'; o.day='numeric'; if(o.dateStyle==='full') o.weekday='long'; }
    if(o.timeStyle){ o.hour='numeric'; o.minute='2-digit'; if(o.timeStyle!=='short') o.second='2-digit'; }
    if(!o.year&&!o.month&&!o.day&&!o.weekday&&!o.hour&&!o.minute&&!o.second&&!o.fractionalSecondDigits) o.year=o.month=o.day='numeric';
    var date=o.year||o.month||o.day, time=o.hour||o.minute||o.second, y=o.year==='2-digit'?p2(Y%100):Y, mo=o.month==='2-digit'?p2(M+1):M+1, da=o.day==='2-digit'?p2(D1):D1, words=/^(long|short|narrow)$/.test(o.month||''), wd=(DAYS[l]||DAYS.en)[w]; if(o.weekday&&o.weekday!=='long') wd=l==='ko'||l==='ja'?wd[0]:wd.slice(0,o.weekday==='narrow'?1:3);
    if(l==='ko'||l==='ja'||l==='zh'){
      var c=l==='ko'?['년 ','월 ','일']:['年','月','日'];
      if(words){ if(o.year){ put('year',y); lit(c[0]); } put('month',mo); lit(o.day?c[1]:c[1].trim()); if(o.day){ put('day',da); lit(c[2]); } }
      else if(l==='ko'){ if(o.year){ put('year',y); lit(o.month||o.day?'. ':'년'); } if(o.month){ put('month',mo); lit(o.day||o.year?'. ':'월'); } if(o.day){ put('day',da); lit(o.month?'.':'일'); } if(!o.day&&o.year&&o.month) out[out.length-1].value='.'; }
      else [['year',o.year,y],['month',o.month,mo],['day',o.day,da]].filter(function(x){ return x[1]; }).forEach(function(x,i){ if(i) lit('/'); put(x[0],x[2]); });
      if(o.weekday){ if(date) lit(o.weekday==='long'?' ':l==='ko'?' (':'('); put('weekday',wd); if(date&&o.weekday!=='long') lit(')'); }
    }else{
      if(o.weekday){ put('weekday',wd); if(date) lit(', '); }
      if(words){ var mn=o.month==='long'?MONTHS[M]:MONTHS[M].slice(0,o.month==='narrow'?1:3); if(/^en-(GB|AU)/.test(this.l)||l!=='en'){ if(o.day){ put('day',da); lit(' '); } put('month',mn); if(o.year){ lit(' '); put('year',y); } } else{ put('month',mn); if(o.day){ lit(' '); put('day',da); } if(o.year){ lit(o.day?', ':' '); put('year',y); } } }
      else{ var us=l==='en'&&!/GB|AU|CA/.test(this.l), sep=/^(de|ru|pl|tr|fi|nb|cs)/.test(l)?'.':'/', a=us?[['month',o.month,mo],['day',o.day,da],['year',o.year,y]]:l==='sv'||/CA/.test(this.l)?[['year',o.year,y],['month',o.month,p2(M+1)],['day',o.day,p2(D1)]]:[['day',o.day,us?da:l==='en'||l==='fr'?p2(D1):da],['month',o.month,l==='en'||l==='fr'?p2(M+1):mo],['year',o.year,y]]; if(l==='sv'||/CA/.test(this.l)) sep='-'; a.filter(function(x){ return x[1]; }).forEach(function(x,i){ if(i) lit(sep); put(x[0],x[2]); }); }
    }
    if(time){
      if(out.length) lit(l==='ko'||l==='ja'||l==='zh'?' ':', ');
      var h12=o.hour12!==undefined?o.hour12:o.hourCycle?/h1[12]/.test(o.hourCycle):l==='ko'||(l==='en'&&!/GB/.test(this.l)), H=h12?h%12||12:h;
      if(o.hour){ if(h12&&l==='ko'){ put('dayPeriod',h<12?'오전':'오후'); lit(' '); } put('hour',o.hour==='2-digit'||(!h12&&l!=='ko')?p2(H):H); if(!o.minute&&!o.second&&l==='ko') lit('시'); }
      if(o.minute){ if(o.hour) lit(':'); put('minute',o.hour||o.minute==='2-digit'&&o.second?p2(m):m); } if(o.second){ if(o.minute||o.hour) lit(':'); put('second',o.minute?p2(s):s); }
      if(o.fractionalSecondDigits){ lit('.'); put('fractionalSecond',String(t.getUTCMilliseconds()).padStart(3,'0').slice(0,o.fractionalSecondDigits)); }
      if(o.hour&&h12&&l!=='ko'){ lit(' '); put('dayPeriod',h<12?'AM':'PM'); }
    }
    if(o.timeZoneName){ lit(' '); put('timeZoneName',off?'GMT'+(off<0?'-':'+')+Math.floor(Math.abs(off)/60)+(off%60?':'+p2(Math.abs(off)%60):''):'UTC'); }
    return out;
  }
  formatRange(a,b){ var x=this.format(a), y=this.format(b); return x===y?x:x+' ~ '+y; }
  resolvedOptions(){ return Object.assign({locale:this.l,calendar:'gregory',numberingSystem:'latn',timeZone:localZone()},this.o); }
}
class PluralRules extends Formatter{ select(n){ if(/^(ko|ja|zh|vi|th)/.test(this.l)) return 'other'; if(this.o.type==='ordinal'){ var a=n%10,b=n%100; return a===1&&b!==11?'one':a===2&&b!==12?'two':a===3&&b!==13?'few':'other'; } return n===1?'one':'other'; } resolvedOptions(){ return {locale:this.l,type:this.o.type||'cardinal',pluralCategories:['one','other']}; } }
class RelativeTimeFormat extends Formatter{ format(v,u){ u=String(u).replace(/s$/,''); var ko=/^ko/.test(this.l), n=Math.abs(v), past=v<0||Object.is(v,-0), k={second:'초',minute:'분',hour:'시간',day:'일',week:'주',month:'개월',quarter:'분기',year:'년'}[u];
    if(this.o.numeric==='auto'&&n<=2){ var w=ko?{day:['그저께','어제','오늘','내일','모레'],year:[,'작년','올해','내년'],month:[,'지난달','이번 달','다음 달'],week:[,'지난주','이번 주','다음 주'],second:[,,'지금'],hour:[,,'현재 시간'],minute:[,,'현재 분']}:{day:[,'yesterday','today','tomorrow'],year:[,'last year','this year','next year'],month:[,'last month','this month','next month'],week:[,'last week','this week','next week'],second:[,,'now'],hour:[,,'this hour'],minute:[,,'this minute']}; if(w[u]&&w[u][v+2]) return w[u][v+2]; }
    var t=new NumberFormat(this.l).format(n); return ko?t+k+(past?' 전':' 후'):past?t+' '+u+(n===1?'':'s')+' ago':'in '+t+' '+u+(n===1?'':'s'); } formatToParts(v,u){ return [{type:'literal',value:this.format(v,u)}]; } resolvedOptions(){ return {locale:this.l,style:'long',numeric:this.o.numeric||'always'}; } }
class ListFormat extends Formatter{ format(a){ a=Array.from(a); var ko=/^ko/.test(this.l), or=this.o.type==='disjunction', w=ko?(or?' 또는 ':' 및 '):(or?' or ':' and '); return a.length<2?a.join(''):a.length===2?a.join(w):a.slice(0,-1).join(', ')+(ko?w:','+w)+a[a.length-1]; } }
class Collator extends Formatter{ constructor(l,o){ super(l,o); var s=this; Object.defineProperty(s,'compare',{value:function(a,b){ a=String(a); b=String(b); if(s.o.numeric){ var x=a.split(/(\d+)/), y=b.split(/(\d+)/); for(var i=0;i<Math.min(x.length,y.length);i++){ if(i&1){ if(+x[i]!==+y[i]) return +x[i]<+y[i]?-1:1; } else if(x[i]!==y[i]) return order(x[i],y[i],s.o); } return x.length-y.length; } return order(a,b,s.o); }}); } resolvedOptions(){ return {locale:this.l,usage:'sort',sensitivity:'variant'}; } }
function order(a,b,o){ var x=a.toLowerCase(), y=b.toLowerCase(), soft=o&&/^(base|accent)$/.test(o.sensitivity||''); return x<y?-1:x>y?1:soft||a===b?0:a>b?-1:1; }
class Segmenter extends Formatter{ segment(s){ s=String(s); var w=this.o.granularity==='word', a=w?s.match(/[\p{L}\p{N}_]+|\s+|[^\p{L}\p{N}_\s]/gu)||[]:Array.from(s), at=0, r=a.map(function(x){ var q={segment:x,index:at,input:s}; if(w) q.isWordLike=/[\p{L}\p{N}]/u.test(x); at+=x.length; return q; }); r.containing=function(i){ return r.find(function(q){ return i>=q.index&&i<q.index+q.segment.length; }); }; return r; } }
class DisplayNames extends Formatter{ of(c){ var ko=/^ko/.test(this.l); return ({KR:ko?'대한민국':'South Korea',US:ko?'미국':'United States',JP:ko?'일본':'Japan',CN:ko?'중국':'China',ko:ko?'한국어':'Korean',en:ko?'영어':'English',ja:ko?'일본어':'Japanese',zh:ko?'중국어':'Chinese',KRW:ko?'대한민국 원':'South Korean Won',USD:ko?'미국 달러':'US Dollar'})[c]||c; } }
class Locale{ constructor(t){ this.baseName=String(t); var p=this.baseName.split('-'); this.language=p[0]; this.region=p.find(function(x){ return /^[A-Z]{2}$/.test(x); }); } toString(){ return this.baseName; } maximize(){ return this; } minimize(){ return this; } }
function free(C){ return new Proxy(C,{apply:function(t,s,a){ return new t(a[0],a[1]); }}); }
if(typeof g.Intl==='undefined') pub({Intl:{NumberFormat:free(NumberFormat),DateTimeFormat:free(DateTimeFormat),PluralRules,RelativeTimeFormat,ListFormat,Collator:free(Collator),Segmenter,DisplayNames,Locale,getCanonicalLocales:function(l){ return [].concat(l||[]); },supportedValuesOf:function(){ return []; }}});
var dt=function(d,l,o,date,time){ if(isNaN(d)) return 'Invalid Date'; o=Object.assign({},o); var has=function(a){ return a.some(function(k){ return o[k]!==undefined; }); }; if(!o.dateStyle&&!o.timeStyle&&!has(date&&time?['weekday','year','month','day','hour','minute','second']:date?['weekday','year','month','day']:['hour','minute','second'])){ if(date) o.year=o.month=o.day='numeric'; if(time){ o.hour='numeric'; o.minute=o.second='2-digit'; } } return new DateTimeFormat(l,o).format(d); };
Object.defineProperties(Date.prototype,{toLocaleDateString:{value:function(l,o){ return dt(this,l,o,true,false); },writable:true,configurable:true},toLocaleTimeString:{value:function(l,o){ return dt(this,l,o,false,true); },writable:true,configurable:true},toLocaleString:{value:function(l,o){ return dt(this,l,o,true,true); },writable:true,configurable:true}});
Object.defineProperty(Number.prototype,'toLocaleString',{value:function(l,o){ return new NumberFormat(l,o).format(this.valueOf()); },writable:true,configurable:true});
Object.defineProperty(BigInt.prototype,'toLocaleString',{value:function(l,o){ return new NumberFormat(l,o).format(this.valueOf()); },writable:true,configurable:true});
Object.defineProperty(String.prototype,'localeCompare',{value:function(b,l,o){ return new Collator(l,o).compare(this,b); },writable:true,configurable:true});

/* ---- custom elements */
var reg=new Map(), regOf=new Map(), waits=new Map(), live=new Set(), raising=null;
/* Called by Node's constructor when a page class is made with new */
madeBy=function(C){ if(raising){ var e=raising; raising=null; Object.setPrototypeOf(e,C.prototype); return e; } var n=regOf.get(C); if(!n) throw new TypeError('Illegal constructor'); var h=D(4,0,0,n.ext||n.name), o=new (TAGS[n.ext||n.name]||HTMLElement)(KEY,h); cache.set(h,o); Object.setPrototypeOf(o,C.prototype); mark(o,n); return o; };
function mark(o,d){ Object.defineProperty(o,'__ce',{value:d,writable:true,configurable:true,enumerable:false}); }
function raise(o){
  var d=reg.get(o.localName)||(reg.size&&o.hasAttribute('is')?reg.get(o.getAttribute('is')):0);
  if(!d||o.__ce) return; mark(o,d); raising=o;
  try{ new d.C(); }catch(e){ report(e); } raising=null;
  d.watch.forEach(function(a){ var v=o.getAttribute(a); if(v!==null) react(o,'attributeChangedCallback',[a,null,v,null]); });
}
function react(o,f,a){ if(typeof o[f]==='function') try{ o[f].apply(o,a||[]); }catch(e){ report(e); } }
function customs(root){ var s=[]; reg.forEach(function(d,n){ s.push(d.ext?d.ext+'[is="'+n+'"]':n); }); s=s.join(','); var a=root.querySelectorAll?Array.from(root.querySelectorAll(s)):[]; if(root instanceof Element&&root.matches(s)) a.unshift(root); return a; }
kidsChanged=function(t){
  if(t&&t.__sr) spread(t); else if(shadows){ var r=t; while(r&&!(r instanceof ShadowRoot)) r=r.parentNode; if(r){ scoped(r); spread(r.host); } }
  if(!reg.size) return;
  live.forEach(function(o){ if(!o.isConnected){ live.delete(o); react(o,'disconnectedCallback'); } });
  if(t) customs(t).forEach(function(o){ raise(o); if(o.isConnected&&!live.has(o)){ live.add(o); react(o,'connectedCallback'); } });
};
attrChanged=function(o,n,was,now){ if(o.__ce&&o.__ce.watch.indexOf(n)>=0) react(o,'attributeChangedCallback',[n,was,now,null]); };
class CustomElementRegistry{
  define(n,C,o){ n=String(n); if(!/^[a-z][^A-Z\s]*-/.test(n)) throw new DOMException('"'+n+'" is not a valid custom element name','SyntaxError'); if(reg.has(n)) throw new DOMException('the name "'+n+'" has already been used','NotSupportedError');
    var d={name:n,C:C,ext:o&&o.extends||'',watch:Array.from(C.observedAttributes||[],String)}; reg.set(n,d); regOf.set(C,d); kidsChanged(doc.documentElement); var w=waits.get(n); if(w) w.ok(C); }
  get(n){ var d=reg.get(n); return d&&d.C; } getName(C){ var d=regOf.get(C); return d?d.name:null; }
  whenDefined(n){ if(reg.has(n)) return Promise.resolve(reg.get(n).C); var w=waits.get(n); if(!w){ w={}; w.p=new Promise(function(k){ w.ok=k; }); waits.set(n,w); } return w.p; }
  upgrade(r){ customs(r).forEach(raise); }
}
var make0=Document.prototype.createElement;
Document.prototype.createElement=function(t,o){ var e=make0.call(this,t); if(o&&o.is) e.setAttribute('is',o.is); if(reg.size&&(o&&o.is||String(t).indexOf('-')>0)) raise(e); return e; };
Document.prototype.createElementNS=function(ns,t){ var e=make0.call(this,t); if(/svg$/.test(ns)&&!(e instanceof SVGElement)) Object.setPrototypeOf(e,SVGElement.prototype); return e; };
var imp0=Node.prototype.cloneNode; Node.prototype.cloneNode=function(d){ var n=imp0.call(this,d); if(reg.size) customs(n).forEach(raise); return n; };

/* ---- shadow trees: the tree lies in the host in a box of its own; children of the host are shown in its slots */
var shadows=0;
class ShadowRoot extends DocumentFragment{
  get nodeType(){ return 11; } get nodeName(){ return '#document-fragment'; } get parentNode(){ return null; } get host(){ return this.__host; } get mode(){ return this.__mode; }
  get innerHTML(){ return D(19,this.__h,0); } set innerHTML(v){ home(this.__host); D(20,this.__h,0,v==null?'':String(v)); changed(this,'childList'); }
  setHTMLUnsafe(v){ this.innerHTML=v; } get activeElement(){ var a=doc.activeElement; return a&&D(37,a.__h)&&this.contains(a)?a:null; } get styleSheets(){ return []; } getSelection(){ return g.getSelection(); } elementFromPoint(x,y){ return doc.elementFromPoint(x,y); }
  get adoptedStyleSheets(){ return this.__ad||[]; } set adoptedStyleSheets(a){ adopt(this,this,a); }
}
TAGS['jg-shadow']=ShadowRoot;
function adopt(o,into,a){ (o.__adn||[]).forEach(function(n){ n.remove(); }); a=Array.from(a); Object.defineProperty(o,'__ad',{value:a,writable:true,configurable:true}); Object.defineProperty(o,'__adn',{writable:true,configurable:true,value:a.map(function(s){ var n=doc.createElement('style'); n.textContent=s._t; (s._n=s._n||[]).push(n); into.appendChild(n); return n; })}); }
class CSSStyleSheet{ constructor(){ this._t=''; this.disabled=false; } replaceSync(t){ this._t=String(t); var s=this; (this._n||[]).forEach(function(n){ n.textContent=s._t; }); } replace(t){ this.replaceSync(t); return Promise.resolve(this); } get cssRules(){ return rules(this._t); } insertRule(r,i){ var l=split(this._t); i=i||0; l.splice(i,0,r); this.replaceSync(l.join('\n')); return i; } deleteRule(i){ var l=split(this._t); l.splice(i,1); this.replaceSync(l.join('\n')); } }
function split(t){ var a=[], d=0, from=0, q=''; t=t.replace(/\/\*[\s\S]*?\*\//g,''); for(var i=0;i<t.length;i++){ var c=t[i]; if(q){ if(c===q) q=''; else if(c==='\\') i++; } else if(c==='"'||c==="'") q=c; else if(c==='{') d++; else if((c==='}'&&--d<=0)||(c===';'&&!d)){ var r=t.slice(from,i+1).trim(); if(r&&r!==';') a.push(r); from=i+1; d=0; } } return a; }
class CSSRule{ constructor(t){ this.cssText=t; var i=t.indexOf('{'), h=t.slice(0,i).trim(), s=this; this.type=h[0]!=='@'?1:/^@media/.test(h)?4:/keyframes/.test(h)?7:/^@import/.test(t)?3:/^@font/.test(h)?5:0; if(this.type===1){ this.selectorText=h; var e=make0.call(doc,'i'); e.setAttribute('style',t.slice(i+1,-1)); this.style=styleOf(e); } else if(this.type===4){ this.conditionText=h.slice(6).trim(); this.media={mediaText:this.conditionText}; this.cssRules=rules(t.slice(i+1,-1)); } else if(this.type===7) this.name=h.replace(/^@\S+\s*/,''); } }
function rules(t){ return list(split(t).map(function(r){ return new CSSRule(r); })); }
/* Rules of a <style> in a shadow tree hold only there */
function scoped(r){
  r.querySelectorAll('style').forEach(function(s){ var t=s.textContent; if(s.__sc===t) return; t=scopeCss(t,'[jgs="'+r.__no+'"]','[jgh="'+r.__no+'"]'); D(22,s.__h,0,t); Object.defineProperty(s,'__sc',{value:s.textContent,writable:true,configurable:true}); });
}
function scopeCss(t,inside,host){
  return split(t).map(function(r){
    var i=r.indexOf('{'), h=r.slice(0,i).trim(), b=r.slice(i); if(i<0) return r;
    if(h[0]==='@') return /^@(media|supports|layer|container)/.test(h)?h+'{'+scopeCss(b.slice(1,-1),inside,host)+'}':r;
    return h.split(/,(?![^(]*\))/).map(function(s){ s=s.trim().replace(/::slotted\(([^)]*)\)/g,'slot > $1'); if(/:host/.test(s)) return s.replace(/:host-context\(([^)]*)\)/g,'$1 '+host).replace(/:host\(([^)]*)\)/g,host+'$1').replace(/:host/g,host); return inside+' '+s; }).join(', ')+b;
  }).join('\n');
}
var kidsOf=Object.getOwnPropertyDescriptor(Node.prototype,'childNodes').get;
function home(h){ if(h&&h.__sr) h.__light.forEach(function(n){ if(D(8,n.__h)!==h.__hold.__h) D(6,h.__hold.__h,n.__h,'',null); }); }
function spread(h){
  if(!h||h.__busy) return; h.__busy=true;
  try{
    var slots=Array.from(h.__sr.querySelectorAll('slot'));
    h.__light.forEach(function(n){ var name=n.nodeType===1&&n.getAttribute('slot')||'', s=slots.find(function(x){ return (x.getAttribute('name')||'')===name; })||h.__hold; if(D(8,n.__h)===s.__h) return; if(s!==h.__hold&&!s.__filled){ Object.defineProperty(s,'__filled',{value:true,writable:true,configurable:true}); s.__own=kidsOf.call(s).map(function(k){ D(7,k.__h); return k; }); } D(6,s.__h,n.__h,'',null); });
    slots.forEach(function(s){ if(s.__filled&&!h.__light.some(function(n){ return D(8,n.__h)===s.__h; })){ s.__filled=false; s.__own.forEach(function(k){ D(6,s.__h,k.__h,'',null); }); } if(!s.__evt&&s.__filled){ s.__evt=true; st(function(){ dispatch(s,new Event('slotchange',{bubbles:true})); },0); } });
  }finally{ h.__busy=false; }
}
Element.prototype.attachShadow=function(o){
  if(this.__sr) throw new DOMException('Shadow root cannot be created on a host which already hosts a shadow tree.','NotSupportedError');
  var h=this, light=Array.from(kidsOf.call(h)), hold=make0.call(doc,'jg-hold'), sr=make0.call(doc,'jg-shadow'), no=String(++shadows); light.forEach(function(n){ D(6,hold.__h,n.__h,'',null); });
  D(16,hold.__h,0,'style','display:none'); D(16,sr.__h,0,'style','display:contents'); D(16,sr.__h,0,'jgs',no); D(16,h.__h,0,'jgh',no); D(6,h.__h,sr.__h,'',null); D(6,h.__h,hold.__h,'',null);
  Object.defineProperties(sr,{__host:{value:h},__mode:{value:o&&o.mode||'open'},__no:{value:no}}); Object.defineProperties(h,{__sr:{value:sr},__light:{value:light,writable:true},__hold:{value:hold},__busy:{value:false,writable:true}});
  light.forEach(function(n){ under(n,h); }); return sr;
};
function under(n,h){ Object.defineProperty(n,'__lp',{value:h,writable:true,configurable:true}); }
Object.defineProperty(Element.prototype,'shadowRoot',{configurable:true,get:function(){ return this.__sr&&this.__sr.mode==='open'?this.__sr:null; }});
Object.defineProperty(Element.prototype,'assignedSlot',{configurable:true,get:function(){ var p=this.__lp&&W(D(8,this.__h)); return p&&p.localName==='slot'?p:null; }});
class HTMLSlotElement extends HTMLElement{ get name(){ return this.getAttribute('name')||''; } set name(v){ this.setAttribute('name',v); } assignedNodes(o){ return this.__filled?Array.from(kidsOf.call(this)):o&&o.flatten?Array.from(kidsOf.call(this)):[]; } assignedElements(o){ return this.assignedNodes(o).filter(function(n){ return n.nodeType===1; }); } }
TAGS.slot=HTMLSlotElement;
(function(){
  var P=Node.prototype, d=function(k){ return Object.getOwnPropertyDescriptor(P,k).get; }, par=d('parentNode'), next=d('nextSibling'), prev=d('previousSibling'), first=d('firstChild'), last=d('lastChild'), ins=P.insertBefore, rem=P.removeChild, txt=Object.getOwnPropertyDescriptor(P,'textContent');
  Object.defineProperties(P,{
    parentNode:{configurable:true,get:function(){ return this.__lp?this.__lp:par.call(this); }},
    childNodes:{configurable:true,get:function(){ return this.__sr?list(this.__light.slice()):kidsOf.call(this); }},
    firstChild:{configurable:true,get:function(){ return this.__sr?this.__light[0]||null:first.call(this); }}, lastChild:{configurable:true,get:function(){ return this.__sr?this.__light[this.__light.length-1]||null:last.call(this); }},
    nextSibling:{configurable:true,get:function(){ var p=this.__lp; return p?p.__light[p.__light.indexOf(this)+1]||null:next.call(this); }}, previousSibling:{configurable:true,get:function(){ var p=this.__lp; return p?p.__light[p.__light.indexOf(this)-1]||null:prev.call(this); }},
    textContent:{configurable:true,get:function(){ return this.__sr?this.__light.map(function(n){ return n.textContent; }).join(''):txt.get.call(this); },set:function(v){ if(this.__sr){ var h=this; h.__light.slice().forEach(function(n){ h.removeChild(n); }); if(v!=null&&v!=='') h.appendChild(doc.createTextNode(v)); } else txt.set.call(this,v); }}
  });
  function leave(n){ var p=n.__lp; if(p){ p.__light=p.__light.filter(function(x){ return x!==n; }); n.__lp=null; } }
  P.insertBefore=function(n,ref){
    if(n instanceof ShadowRoot) throw new DOMException('not allowed','HierarchyRequestError');
    var kids=n instanceof DocumentFragment?Array.from(n.childNodes):[n]; kids.forEach(leave);
    if(!this.__sr) return ins.call(this,n,ref);
    var h=this, at=ref?h.__light.indexOf(ref):-1; if(at<0) at=h.__light.length; D(6,h.__hold.__h,n.__h,'',null);
    h.__light.splice.apply(h.__light,[at,0].concat(kids)); kids.forEach(function(k){ under(k,h); }); home(h);
    changed(h,'childList',{addedNodes:kids}); kids.forEach(inserted); return n;
  };
  P.removeChild=function(n){ if(this.__sr&&n&&n.__lp===this){ leave(n); D(7,n.__h); changed(this,'childList',{removedNodes:[n]}); return n; } return rem.call(this,n); };
  var ih=Object.getOwnPropertyDescriptor(Element.prototype,'innerHTML');
  Object.defineProperty(Element.prototype,'innerHTML',{configurable:true,get:function(){ return this.__sr?this.__light.map(function(n){ return n.nodeType===1?n.outerHTML:n.nodeType===8?'<!--'+n.data+'-->':String(n.data).replace(/&/g,'&amp;').replace(/</g,'&lt;'); }).join(''):ih.get.call(this); },
    set:function(v){ if(this.__sr){ this.textContent=''; var t=make0.call(doc,'div'); ih.set.call(t,v==null?'':String(v)); var f=doc.createDocumentFragment(); Array.from(kidsOf.call(t)).forEach(function(n){ f.appendChild(n); }); this.appendChild(f); } else{ if(shadows) this.querySelectorAll('[jgh]').forEach(home); ih.set.call(this,v); } }});
})();
function declared(){ if(doc.querySelector('template[shadowrootmode]')) doc.querySelectorAll('template[shadowrootmode]').forEach(function(t){ var h=t.parentNode, m=t.getAttribute('shadowrootmode'), s=t.innerHTML; t.remove(); if(h instanceof Element&&!h.__sr) h.attachShadow({mode:m}).innerHTML=s; }); }
Object.defineProperty(Document.prototype,'adoptedStyleSheets',{configurable:true,get:function(){ return this.__ad||[]; },set:function(a){ adopt(this,doc.head,a); }});
Object.defineProperty(Document.prototype,'styleSheets',{configurable:true,get:function(){ return list(Array.from(doc.querySelectorAll('style,link[rel="stylesheet"]')).map(function(n){ return n.sheet; }).filter(Boolean)); }});
function sheetOf(e){ return e.__sh||(Object.defineProperty(e,'__sh',{value:{ownerNode:e,type:'text/css',href:e.localName==='link'?e.href:null,disabled:false,media:{mediaText:e.getAttribute('media')||''},
  get cssRules(){ return rules(e.localName==='style'?e.textContent:''); }, get rules(){ return this.cssRules; },
  insertRule:function(r,i){ if(!i||e.localName!=='style'){ e.textContent=e.localName==='style'?(i===undefined||i===0?r+'\n'+e.textContent:e.textContent+'\n'+r):e.textContent; return 0; } var l=split(e.textContent); l.splice(i,0,r); e.textContent=l.join('\n'); return i; },
  deleteRule:function(i){ var l=split(e.textContent); l.splice(i,1); e.textContent=l.join('\n'); }, addRule:function(s,b){ e.textContent+='\n'+s+'{'+b+'}'; return -1; }}}),e.__sh); }
[HTMLStyleElement,HTMLLinkElement].forEach(function(C){ Object.defineProperty(C.prototype,'sheet',{configurable:true,get:function(){ return this.localName==='link'&&!/stylesheet/.test(this.rel)?null:this.isConnected?sheetOf(this):null; }}); });

/* ---- canvas */
var ST=45, OPS={'source-over':0,'source-in':1,'source-out':2,'source-atop':3,'destination-over':4,'destination-in':5,'destination-out':6,'destination-atop':7,'lighter':8,'copy':9,'xor':10,'multiply':11,'screen':12,'darken':13,'lighten':14,'difference':15,'exclusion':15,'overlay':16,'hard-light':16,'soft-light':16,'color-dodge':12,'color-burn':11};
var cv=g.__cv, native=g.__canvas, argb=new Map(), none=new Float64Array(0), clipNo=0;
delete g.__cv; delete g.__canvas;
function toArgb(c){ var v=argb.get(c); if(v===undefined){ v=cv(0,7,null,c,null,0); v=typeof v==='number'?v:-1; if(argb.size>5000) argb.clear(); argb.set(c,v); } return v; }
function showArgb(v){ var a=Math.floor(v/16777216), n=v%16777216; return a===255?'#'+n.toString(16).padStart(6,'0'):'rgba('+(n>>16)+', '+(n>>8&255)+', '+(n&255)+', '+Math.round(a/255*1000)/1000+')'; }
class CanvasGradient{ constructor(k){ Object.defineProperty(this,'k',{value:k}); Object.defineProperty(this,'s',{value:[]}); }
  addColorStop(o,c){ o=Number(o); if(!(o>=0&&o<=1)) throw new DOMException('The provided value is outside the range (0.0, 1.0).','IndexSizeError'); var v=toArgb(String(c)); if(v<0) throw new DOMException("The value provided ('"+c+"') could not be parsed as a color.",'SyntaxError'); this.s.push([o,v]); this.p=null; }
  _paint(){ if(this.p) return this.p; var k=this.k, s=this.s.slice().sort(function(a,b){ return a[0]-b[0]; }), h;
    if(k.length===4) h=[1,k[0],k[1],k[2],k[3]];
    else{ var r0=k[2], r1=k[5]; if(r1>=r0) h=[2,k[3],k[4],r1]; else{ h=[2,k[0],k[1],r0]; s=s.map(function(x){ return [1-x[0],x[1]]; }).reverse(); var q=r0; r0=r1; r1=q; } if(r1>0) s=s.map(function(x){ return [(r0+x[0]*(r1-r0))/r1,x[1]]; }); }
    if(!s.length) return this.p=new Float64Array([0,0]); while(s.length>16) s.splice(1+(s.length*7%(s.length-2)),1); h.push(s.length); s.forEach(function(x){ h.push(x[0],x[1]); }); return this.p=new Float64Array(h); } }
class CanvasPattern{ constructor(i,r){ Object.defineProperty(this,'i',{value:i}); this.p=new Float64Array([3,{'repeat-x':2,'repeat-y':1,'no-repeat':3}[r]||0,0]); } setTransform(){} _paint(){ return this.p; } }
class ImageData{ constructor(a,b,c){ if(typeof a==='number'){ this.width=a|0; this.height=b|0; this.data=new Uint8ClampedArray(this.width*this.height*4); } else{ this.data=a; this.width=b|0; this.height=c===undefined?a.length/4/b|0:c|0; } this.colorSpace='srgb'; } }
/* A path: 0 x y move, 1 x y line, 2 six numbers curve, 3 close; the numbers have the matrix in them already */
class PathOf{
  _init(){ this._p=[]; this._x=this._y=this._sx=this._sy=0; this._any=false; }
  _pt(x,y){ var m=this._m; if(m) this._p.push(m[0]*x+m[2]*y+m[4],m[1]*x+m[3]*y+m[5]); else this._p.push(x,y); }
  moveTo(x,y){ x=+x; y=+y; if(x!==x||y!==y) return; this._p.push(0); this._pt(x,y); this._x=this._sx=x; this._y=this._sy=y; this._any=true; }
  lineTo(x,y){ x=+x; y=+y; if(x!==x||y!==y) return; if(!this._any) return this.moveTo(x,y); this._p.push(1); this._pt(x,y); this._x=x; this._y=y; }
  bezierCurveTo(a,b,c,d,x,y){ if(!this._any) this.moveTo(a,b); this._p.push(2); this._pt(+a,+b); this._pt(+c,+d); this._pt(+x,+y); this._x=+x; this._y=+y; }
  quadraticCurveTo(a,b,x,y){ if(!this._any) this.moveTo(a,b); var u=this._x, v=this._y; this.bezierCurveTo(u+(a-u)*2/3,v+(b-v)*2/3,x+(a-x)*2/3,y+(b-y)*2/3,x,y); }
  closePath(){ if(this._any){ this._p.push(3); this._x=this._sx; this._y=this._sy; } }
  rect(x,y,w,h){ this.moveTo(x,y); this.lineTo(x+w,y); this.lineTo(x+w,y+h); this.lineTo(x,y+h); this.closePath(); }
  roundRect(x,y,w,h,r){ r=[].concat(r===undefined?0:r).map(function(v){ return typeof v==='object'?v.x:+v; }); var a=r[0], b=r.length>1?r[1]:a, c=r.length>2?r[2]:a, d=r.length>3?r[3]:b; if(w<0){ x+=w; w=-w; } if(h<0){ y+=h; h=-h; } var k=Math.min(1,w/(a+b||1),h/(b+c||1),w/(c+d||1),h/(d+a||1)); a*=k; b*=k; c*=k; d*=k; var P=Math.PI;
    this.moveTo(x+a,y); this.lineTo(x+w-b,y); if(b) this.arc(x+w-b,y+b,b,-P/2,0); this.lineTo(x+w,y+h-c); if(c) this.arc(x+w-c,y+h-c,c,0,P/2); this.lineTo(x+d,y+h); if(d) this.arc(x+d,y+h-d,d,P/2,P); this.lineTo(x,y+a); if(a) this.arc(x+a,y+a,a,P,P*1.5); this.closePath(); }
  arc(x,y,r,a,b,ccw){ this.ellipse(x,y,r,r,0,a,b,ccw); }
  ellipse(x,y,rx,ry,rot,a,b,ccw){
    x=+x; y=+y; a=+a; b=+b; if(rx<0||ry<0) throw new DOMException('The radius provided is negative.','IndexSizeError'); if(!isFinite(x+y+a+b+rx+ry)) return; var T=Math.PI*2, d=b-a, c=Math.cos(rot), s=Math.sin(rot);
    if(ccw){ if(d<=-T) d=-T; else{ d%=T; if(d>0) d-=T; } } else if(d>=T) d=T; else{ d%=T; if(d<0) d+=T; }
    var n=Math.max(1,Math.ceil(Math.abs(d)/(Math.PI/2)-1e-9)), e=d/n, k=4/3*Math.tan(e/4), P=function(u,v){ return [x+u*rx*c-v*ry*s,y+u*rx*s+v*ry*c]; }, p=P(Math.cos(a),Math.sin(a));
    if(this._any) this.lineTo(p[0],p[1]); else this.moveTo(p[0],p[1]);
    for(var i=0;i<n&&d;i++){ var c0=Math.cos(a), s0=Math.sin(a), c1=Math.cos(a+e), s1=Math.sin(a+e), q=P(c0-k*s0,s0+k*c0), w=P(c1+k*s1,s1-k*c1), z=P(c1,s1); this.bezierCurveTo(q[0],q[1],w[0],w[1],z[0],z[1]); a+=e; }
  }
  arcTo(x1,y1,x2,y2,r){ if(!this._any) this.moveTo(x1,y1); var ax=this._x-x1, ay=this._y-y1, bx=x2-x1, by=y2-y1, la=Math.hypot(ax,ay), lb=Math.hypot(bx,by), cr=ax*by-ay*bx; if(!la||!lb||!r||Math.abs(cr)<1e-9) return this.lineTo(x1,y1); ax/=la; ay/=la; bx/=lb; by/=lb; var t=Math.acos(Math.max(-1,Math.min(1,ax*bx+ay*by))), d=r/Math.tan(t/2), h=r/Math.sin(t/2), mx=ax+bx, my=ay+by, l=Math.hypot(mx,my), cx=x1+mx/l*h, cy=y1+my/l*h, sx=x1+ax*d, sy=y1+ay*d, ex=x1+bx*d, ey=y1+by*d;
    this.lineTo(sx,sy); this.arc(cx,cy,r,Math.atan2(sy-cy,sx-cx),Math.atan2(ey-cy,ex-cx),cr>0); }
}
function svgPath(p,d){
  var t=String(d).match(/[a-zA-Z]|[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?/g)||[], i=0, c='', x=0, y=0, sx=0, sy=0, qx=0, qy=0, last='', N=function(){ return +t[i++]; };
  /* flags of arcs may be written without a gap */
  while(i<t.length){ if(/[a-zA-Z]/.test(t[i])) c=t[i++]; else if(!c) break; var u=c.toUpperCase(), r=c!==u, ox=r?x:0, oy=r?y:0, a,b,e,f;
    if(u==='Z'){ p.closePath(); x=sx; y=sy; last=u; if(i<t.length&&!/[a-zA-Z]/.test(t[i])) break; continue; }
    if(u==='M'){ x=N()+ox; y=N()+oy; p.moveTo(x,y); sx=x; sy=y; c=r?'l':'L'; } else if(u==='L'){ x=N()+ox; y=N()+oy; p.lineTo(x,y); } else if(u==='H'){ x=N()+ox; p.lineTo(x,y); } else if(u==='V'){ y=N()+oy; p.lineTo(x,y); }
    else if(u==='C'||u==='S'){ if(u==='C'){ a=N()+ox; b=N()+oy; } else{ a=/[CS]/.test(last)?2*x-qx:x; b=/[CS]/.test(last)?2*y-qy:y; } qx=N()+ox; qy=N()+oy; x=N()+ox; y=N()+oy; p.bezierCurveTo(a,b,qx,qy,x,y); }
    else if(u==='Q'||u==='T'){ if(u==='Q'){ qx=N()+ox; qy=N()+oy; } else{ qx=/[QT]/.test(last)?2*x-qx:x; qy=/[QT]/.test(last)?2*y-qy:y; } x=N()+ox; y=N()+oy; p.quadraticCurveTo(qx,qy,x,y); }
    else if(u==='A'){ var rx=Math.abs(N()), ry=Math.abs(N()), ro=N()*Math.PI/180, fl=[]; while(fl.length<2){ var z=t[i]; if(z.length>1&&(z[0]==='0'||z[0]==='1')){ fl.push(+z[0]); t[i]=z.slice(1); } else{ fl.push(+z); i++; } } e=N()+ox; f=N()+oy;
      var C=Math.cos(ro), S=Math.sin(ro), dx=(x-e)/2, dy=(y-f)/2, X=C*dx+S*dy, Y=C*dy-S*dx, L=X*X/(rx*rx)+Y*Y/(ry*ry); if(!rx||!ry||(x===e&&y===f)) p.lineTo(e,f); else{ if(L>1){ rx*=Math.sqrt(L); ry*=Math.sqrt(L); } var q=rx*rx*Y*Y+ry*ry*X*X, k=Math.sqrt(Math.max(0,(rx*rx*ry*ry-q)/q))*(fl[0]===fl[1]?-1:1), U=k*rx*Y/ry, V=-k*ry*X/rx, a0=Math.atan2((Y-V)/ry,(X-U)/rx), a1=Math.atan2((-Y-V)/ry,(-X-U)/rx); p.ellipse(C*U-S*V+(x+e)/2,S*U+C*V+(y+f)/2,rx,ry,ro,a0,a1,!fl[1]); } x=e; y=f; }
    else break; last=u; }
}
class Path2D extends PathOf{ constructor(d){ super(); this._init(); if(d instanceof Path2D){ this._p=d._p.slice(); this._any=d._any; this._x=d._x; this._y=d._y; } else if(d!==undefined) svgPath(this,d); } addPath(p,m){ if(!m){ this._p=this._p.concat(p._p); } else this._p=this._p.concat(turned(p._p,[m.a,m.b,m.c,m.d,m.e,m.f])); this._any=this._any||p._any; } }
function turned(p,m){ var r=[], i=0; while(i<p.length){ var o=p[i++], n=o===3?0:o===2?3:1; r.push(o); for(;n--;i+=2) r.push(m[0]*p[i]+m[2]*p[i+1]+m[4],m[1]*p[i]+m[3]*p[i+1]+m[5]); } return r; }
function srcOf(i){ if(i instanceof HTMLImageElement||i instanceof HTMLCanvasElement||i instanceof SVGElement||i instanceof HTMLVideoElement) return i; if(i&&i.__cvs) return i.__cvs; throw new TypeError("The provided value is not of type '(CSSImageValue or HTMLCanvasElement or HTMLImageElement or ImageBitmap)'"); }
var FONT='10px sans-serif';
class CanvasRenderingContext2D extends PathOf{
  constructor(c,a){ super(); Object.defineProperty(this,'canvas',{value:c}); this._h=c.__h; this._a=a||{}; this._n=native(c.__h,c); this.reset(); }
  reset(){ this._init(); this._s=new Float64Array(ST); this._m=[1,0,0,1,0,0]; this._f='#000000'; this._k='#000000'; this._fp=new Float64Array([0,4278190080]); this._kp=this._fp; this._clips=[]; this._cid=0; this._up=[]; this._v={font:FONT,textAlign:'start',textBaseline:'alphabetic',globalCompositeOperation:'source-over',lineCap:'butt',lineJoin:'miter',shadowColor:'rgba(0, 0, 0, 0)',filter:'none',direction:'ltr',imageSmoothingQuality:'low',letterSpacing:'0px'}; var s=this._s; s[0]=s[3]=s[6]=1; s[9]=1; s[12]=10; s[23]=10; s[27]=s[28]=0; s[29]=s[30]=1e6; s[44]=1; this._smooth=true; var c=this.canvas; if(c.__cvn) cv(this._h,9,box4(s,0,0,c.width,c.height),none,none,0); c.__cvn=true; }
  save(){ this._up.push({s:this._s.slice(),m:this._m.slice(),f:this._f,k:this._k,fp:this._fp,kp:this._kp,c:this._clips,i:this._cid,v:Object.assign({},this._v),o:this._smooth}); }
  restore(){ var u=this._up.pop(); if(!u) return; this._s=u.s; this._m=u.m; this._f=u.f; this._k=u.k; this._fp=u.fp; this._kp=u.kp; this._clips=u.c; this._cid=u.i; this._v=u.v; this._smooth=u.o; }
  _mat(){ var m=this._m, s=this._s; s[0]=m[0]; s[1]=m[1]; s[2]=m[2]; s[3]=m[3]; s[4]=m[4]; s[5]=m[5]; }
  transform(a,b,c,d,e,f){ if(!isFinite(a+b+c+d+e+f)) return; var m=this._m; this._m=[m[0]*a+m[2]*b,m[1]*a+m[3]*b,m[0]*c+m[2]*d,m[1]*c+m[3]*d,m[0]*e+m[2]*f+m[4],m[1]*e+m[3]*f+m[5]]; this._moved(); }
  _moved(){ this._mat(); if(this._any){ var m=this._m, q=m[0]*m[3]-m[1]*m[2]; this._any=this._any; } }
  translate(x,y){ this.transform(1,0,0,1,+x,+y); } scale(x,y){ this.transform(+x,0,0,+y,0,0); } rotate(r){ var c=Math.cos(r), s=Math.sin(r); this.transform(c,s,-s,c,0,0); }
  setTransform(a,b,c,d,e,f){ if(a===undefined){ a=d=1; b=c=e=f=0; } else if(typeof a==='object'){ b=a.b; c=a.c; d=a.d; e=a.e; f=a.f; a=a.a; } this._m=[+a,+b,+c,+d,+e,+f]; this._mat(); } resetTransform(){ this.setTransform(1,0,0,1,0,0); } getTransform(){ return new DOMMatrix(this._m); }
  beginPath(){ this._init(); }
  _clipOn(){ var id=this._cid; this._s[31]=id; var c=this.canvas; if(id&&c.__clip!==id){ var s=this._s.slice(); this._clips.forEach(function(q,i){ s[8]=q.e; s[44]=i?0:1; cv(c.__h,5,s,q.p,none,0); }); c.__clip=id; } }
  _do(k,p,q,n){ if(this._cid||this._s[31]) this._clipOn(); return cv(this._h,k,this._s,p,q,n||0); }
  _pic(p,q){ return p instanceof CanvasPattern?srcOf(p.i).__h:0; }
  _path(p){ return new Float64Array(p instanceof Path2D?turned(p._p,this._m):this._p); }
  fill(p,r){ if(!(p instanceof Path2D)){ r=p; p=null; } this._s[8]=r==='evenodd'?1:0; this._do(0,this._path(p),this._fp,this._pic(this._f)); }
  stroke(p){ this._do(1,this._path(p),this._kp,this._pic(this._k)); }
  clip(p,r){ if(!(p instanceof Path2D)){ r=p; p=null; } var q=this._path(p), s=this._s, e=r==='evenodd'?1:0;
    /* An upright box is only a smaller area */
    if(q.length>=13&&q.length<=16&&q[0]===0&&q[3]===1&&q[6]===1&&q[9]===1&&(q.length===13?q[12]===3:q[12]===1&&q[13]===q[1]&&q[14]===q[2])&&((q[1]===q[10]&&q[2]===q[5]&&q[4]===q[7]&&q[8]===q[11])||(q[2]===q[11]&&q[1]===q[4]&&q[5]===q[8]&&q[7]===q[10]))){ var a=Math.min(q[1],q[7]), b=Math.min(q[2],q[8]), c=Math.max(q[1],q[7]), d=Math.max(q[2],q[8]), R=Math.round; if([a,b,c,d].every(function(v){ return Math.abs(v-R(v))<0.02||s[31]===0; })){ s[27]=Math.max(s[27],R(a)); s[28]=Math.max(s[28],R(b)); s[29]=Math.max(s[27],Math.min(s[29],R(c))); s[30]=Math.max(s[28],Math.min(s[30],R(d))); return; } }
    this._clips=this._clips.concat([{p:q,e:e}]); this._cid=++clipNo; }
  _rect(k,x,y,w,h,q,n){ x=+x; y=+y; w=+w; h=+h; if(!isFinite(x+y+w+h)) return; box4(this._s,x,y,w,h); this._do(k,none,q,n); }
  fillRect(x,y,w,h){ this._rect(8,x,y,w,h,this._fp,this._pic(this._f)); } clearRect(x,y,w,h){ this._rect(9,x,y,w,h,none,0); }
  strokeRect(x,y,w,h){ var p=new Path2D(); p.rect(+x,+y,+w,+h); this.stroke(p); }
  _text(k,t,x,y,w,q,n){ t=String(t).replace(/[\t\n\f\r]/g,' '); x=+x; y=+y; if(!isFinite(x+y)||!t) return; var s=this._s, a=this._v.textAlign, b=this._v.textBaseline; s[25]=a==='center'?1:a==='right'||a==='end'?2:0; s[26]=b==='top'||b==='hanging'?1:b==='middle'?2:b==='bottom'||b==='ideographic'?3:0;
    if(w!==undefined&&w>0){ var m=this.measureText(t).width; if(m>w){ this.save(); this.translate(x,y); this.scale(w/m,1); s=this._s; s[36]=s[37]=0; this._do(k,t,q,n); this.restore(); return; } }
    s[36]=x; s[37]=y; this._do(k,t,q,n); }
  fillText(t,x,y,w){ this._text(2,t,x,y,w,this._fp,this._pic(this._f)); } strokeText(t,x,y,w){ this._text(3,t,x,y,w,this._kp,this._pic(this._k)); }
  measureText(t){ var s=this._s, w=cv(this._h,6,s,String(t),none,0)||0, f=s[23], a=this._v.textAlign, l=a==='center'?w/2:a==='right'||a==='end'?w:0; return {width:w,actualBoundingBoxLeft:l,actualBoundingBoxRight:w-l,actualBoundingBoxAscent:f*0.76,actualBoundingBoxDescent:f*0.2,fontBoundingBoxAscent:f*0.92,fontBoundingBoxDescent:f*0.24,emHeightAscent:f*0.8,emHeightDescent:f*0.2,alphabeticBaseline:0,hangingBaseline:f*0.8,ideographicBaseline:-f*0.2}; }
  drawImage(i,a,b,c,d,e,f,w,h){
    var n=srcOf(i), W=n instanceof HTMLCanvasElement?n.width:n.naturalWidth||n.clientWidth, H=n instanceof HTMLCanvasElement?n.height:n.naturalHeight||n.clientHeight, s=this._s; if(!W||!H) return;
    if(n===this.canvas){ n=copyOf(n); } var v=arguments.length>=9?[a,b,c,d,e,f,w,h]:arguments.length>=5?[0,0,W,H,a,b,c,d]:[0,0,W,H,a,b,W,H]; for(var k=0;k<8;k++){ v[k]=+v[k]; if(!isFinite(v[k])) return; } s.set(v,36); s[44]=this._smooth?1:0; this._do(4,none,none,n.__h); }
  createLinearGradient(a,b,c,d){ return new CanvasGradient([+a,+b,+c,+d]); } createRadialGradient(a,b,c,d,e,f){ return new CanvasGradient([+a,+b,+c,+d,+e,+f]); } createConicGradient(a,x,y){ return new CanvasGradient([+x-100,+y,+x+100,+y]); }
  createPattern(i,r){ return srcOf(i)?new CanvasPattern(i,String(r)):null; }
  createImageData(a,b){ return typeof a==='object'?new ImageData(a.width,a.height):new ImageData(Math.abs(a),Math.abs(b)); }
  getImageData(x,y,w,h){ if(w<0){ x+=w; w=-w; } if(h<0){ y+=h; h=-h; } var i=this._n.getImageData(x|0,y|0,w|0,h|0); return new ImageData(i.data,i.width,i.height); }
  putImageData(i,x,y,a,b,w,h){ if(a===undefined){ this._n.putImageData(i,x|0,y|0); return; } a=Math.max(0,a|0); b=Math.max(0,b|0); w=Math.min(i.width-a,w|0); h=Math.min(i.height-b,h|0); if(w<1||h<1) return; var o=new ImageData(w,h); for(var j=0;j<h;j++) o.data.set(i.data.subarray(((b+j)*i.width+a)*4,((b+j)*i.width+a+w)*4),j*w*4); this._n.putImageData(o,(x|0)+a,(y|0)+b); }
  setLineDash(l){ l=Array.from(l,Number); if(l.some(function(v){ return !(v>=0); })) return; if(l.length&1) l=l.concat(l); this._d=l; var s=this._s; s[14]=Math.min(8,l.length); for(var i=0;i<s[14];i++) s[15+i]=l[i]; } getLineDash(){ var s=this._s; return Array.from(s.slice(15,15+s[14])); }
  isPointInPath(p,x,y,r){ if(!(p instanceof Path2D)){ r=y; y=x; x=p; p=null; } var q=this._path(p), i=0, w=0, cx=0, cy=0, sx=0, sy=0, L=function(a,b){ if((cy<=y)!==(b<=y)){ var t=cx+(y-cy)/(b-cy)*(a-cx); if(t>x) w+=b>cy?1:-1; } cx=a; cy=b; };
    while(i<q.length){ var o=q[i++]; if(o===0){ L(sx,sy); cx=sx=q[i++]; cy=sy=q[i++]; } else if(o===1){ L(q[i],q[i+1]); i+=2; } else if(o===2){ var a=cx,b=cy; for(var k=1;k<=12;k++){ var t=k/12,z=1-t; L(z*z*z*a+3*z*z*t*q[i]+3*z*t*t*q[i+2]+t*t*t*q[i+4],z*z*z*b+3*z*z*t*q[i+1]+3*z*t*t*q[i+3]+t*t*t*q[i+5]); } i+=6; } else L(sx,sy); } L(sx,sy); return r==='evenodd'?!!(w&1):w!==0; }
  isPointInStroke(){ return false; } getContextAttributes(){ return Object.assign({alpha:true,desynchronized:false,colorSpace:'srgb',willReadFrequently:false},this._a); } isContextLost(){ return false; } drawFocusIfNeeded(){}
}
function box4(s,x,y,w,h){ s[36]=x; s[37]=y; s[38]=w; s[39]=h; return s; }
function copyOf(c){ var n=make0.call(doc,'canvas'); n.width=c.width; n.height=c.height; n.getContext('2d').drawImage(c,0,0); return n; }
(function(){
  var C=CanvasRenderingContext2D.prototype, num=function(k,i,ok){ Object.defineProperty(C,k,{configurable:true,enumerable:true,get:function(){ return this._s[i]; },set:function(v){ v=Number(v); if(isFinite(v)&&ok(v)) this._s[i]=v; }}); }, any=function(){ return true; }, pos=function(v){ return v>0; };
  num('globalAlpha',6,function(v){ return v>=0&&v<=1; }); num('lineWidth',9,pos); num('miterLimit',12,pos); num('lineDashOffset',13,any); num('shadowBlur',33,function(v){ return v>=0; }); num('shadowOffsetX',34,any); num('shadowOffsetY',35,any);
  ['font','textAlign','textBaseline','globalCompositeOperation','lineCap','lineJoin','shadowColor','filter','direction','imageSmoothingQuality','letterSpacing'].forEach(function(k){ Object.defineProperty(C,k,{configurable:true,enumerable:true,get:function(){ return this._v[k]; },set:function(v){ v=String(v); var s=this._s, c, m;
    if(k==='font'){ m=/(-?[\d.]+)(px|pt|em|rem|%)/.exec(v); if(!m) return; s[23]=Math.max(1,parseFloat(m[1])*({px:1,pt:4/3,em:16,rem:16,'%':0.16})[m[2]]); s[24]=/\b(bold|bolder|[6-9]00)\b/.test(v.slice(0,m.index))?1:0; }
    else if(k==='globalCompositeOperation'){ if(!(v in OPS)) return; s[7]=OPS[v]; } else if(k==='lineCap'){ c=['butt','round','square'].indexOf(v); if(c<0) return; s[10]=c; } else if(k==='lineJoin'){ c=['miter','round','bevel'].indexOf(v); if(c<0) return; s[11]=c; }
    else if(k==='shadowColor'){ c=toArgb(v); if(c<0) return; s[32]=c; } this._v[k]=v; }}); });
  [['fillStyle','_f','_fp'],['strokeStyle','_k','_kp']].forEach(function(p){ Object.defineProperty(C,p[0],{configurable:true,enumerable:true,get:function(){ return this[p[1]]; },set:function(v){ if(v instanceof CanvasGradient||v instanceof CanvasPattern){ this[p[1]]=v; Object.defineProperty(this,p[2],{configurable:true,get:function(){ return v._paint(); },set:function(q){ Object.defineProperty(this,p[2],{value:q,writable:true,configurable:true}); }}); return; } var c=toArgb(String(v)); if(c<0) return; this[p[1]]=showArgb(c); this[p[2]]=new Float64Array([0,c]); }}); });
  Object.defineProperty(C,'imageSmoothingEnabled',{configurable:true,enumerable:true,get:function(){ return this._smooth; },set:function(v){ this._smooth=!!v; }});
})();
function png(w,h,d){ return new Blob([png0(w,h,d)],{type:'image/png'}); }
function ctxOf(c,a){ if(!c.__cx) Object.defineProperty(c,'__cx',{value:new CanvasRenderingContext2D(c,a),configurable:true,writable:true}); return c.__cx; }
patch(HTMLCanvasElement,{
  getContext(t,a){ return t==='2d'?ctxOf(this,a):t==='bitmaprenderer'?{canvas:this,transferFromImageBitmap:function(i){ var c=ctxOf(this.canvas); c.clearRect(0,0,this.canvas.width,this.canvas.height); if(i) c.drawImage(i,0,0); }}:null; },
  _png(){ var w=this.width, h=this.height; return png(w,h,ctxOf(this).getImageData(0,0,w,h).data); },
  toDataURL(){ return this.width&&this.height?dataURL(this._png()):'data:,'; }, toBlob(f){ var c=this; st(function(){ f(c._png()); },0); },
  convertToBlob(){ return Promise.resolve(this._png()); }, transferToImageBitmap(){ return bitmap(copyOf(this)); }, captureStream(){ throw new DOMException('not supported','NotSupportedError'); }
});
['width','height'].forEach(function(k){ var o=Object.getOwnPropertyDescriptor(HTMLCanvasElement.prototype,k); Object.defineProperty(HTMLCanvasElement.prototype,k,{configurable:true,enumerable:true,get:o.get,set:function(v){ this.setAttribute(k,Math.max(0,v|0)); this.__clip=0; if(this.__cx){ this.__cvn=false; this.__cx.reset(); } }}); });
class ImageBitmap{ get width(){ return this.__cvs.width; } get height(){ return this.__cvs.height; } close(){} }
function bitmap(c){ var b=new ImageBitmap(); Object.defineProperty(b,'__cvs',{value:c}); return b; }
function createImageBitmap(s,x,y,w,h){ return new Promise(function(ok,no){ var go=function(i,W,H){ var c=make0.call(doc,'canvas'); if(typeof x!=='number'){ x=y=0; w=W; h=H; } c.width=w; c.height=h; ctxOf(c).drawImage(i,x,y,w,h,0,0,w,h); ok(bitmap(c)); };
  if(s instanceof Blob){ var i=make0.call(doc,'img'); i.onload=function(){ go(i,i.naturalWidth,i.naturalHeight); }; i.onerror=function(){ no(new DOMException('The source image could not be decoded.','InvalidStateError')); }; i.src=URLx.createObjectURL(s); }
  else if(s instanceof ImageData){ var c=make0.call(doc,'canvas'); c.width=s.width; c.height=s.height; ctxOf(c).putImageData(s,0,0); go(c,s.width,s.height); } else{ var e=srcOf(s); go(e,e.naturalWidth||e.width,e.naturalHeight||e.height); } }); }
function OffscreenCanvas(w,h){ var c=make0.call(doc,'canvas'); c.width=w; c.height=h; return c; }
class DOMPoint{ constructor(x,y,z,w){ this.x=x||0; this.y=y||0; this.z=z||0; this.w=w===undefined?1:w; } matrixTransform(m){ return new DOMMatrix(m).transformPoint(this); } static fromPoint(p){ return new DOMPoint(p.x,p.y,p.z,p.w); } }
class DOMMatrix{
  constructor(v){ var m=[1,0,0,1,0,0]; if(typeof v==='string'){ v.replace(/([a-zA-Z]+)\(([^)]*)\)/g,function(a,f,q){ q=q.split(',').map(function(s){ return parseFloat(s)*(/rad/.test(s)?180/Math.PI:/turn/.test(s)?360:1); }); f=f.toLowerCase(); var t=/^matrix$/.test(f)?q:f==='matrix3d'?[q[0],q[1],q[4],q[5],q[12],q[13]]:/^translate/.test(f)?[1,0,0,1,f==='translatey'?0:q[0],f==='translatey'?q[0]:f==='translatex'?0:q[1]||0]:/^scale/.test(f)?[f==='scaley'?1:q[0],0,0,f==='scalex'?1:f==='scaley'||q.length<2?q[0]:q[1],0,0]:/^rotatez?$/.test(f)?[Math.cos(q[0]*Math.PI/180),Math.sin(q[0]*Math.PI/180),-Math.sin(q[0]*Math.PI/180),Math.cos(q[0]*Math.PI/180),0,0]:[1,0,0,1,0,0]; m=mul(m,t); }); }
    else if(v&&v.length>=16) m=[v[0],v[1],v[4],v[5],v[12],v[13]]; else if(v&&v.length>=6) m=Array.from(v).slice(0,6); else if(v&&typeof v==='object'&&'a' in v) m=[v.a,v.b,v.c,v.d,v.e,v.f]; this._set(m); }
  _set(m){ this.a=this.m11=m[0]; this.b=this.m12=m[1]; this.c=this.m21=m[2]; this.d=this.m22=m[3]; this.e=this.m41=m[4]; this.f=this.m42=m[5]; this.is2D=true; this.isIdentity=m.join()==='1,0,0,1,0,0'; return this; }
  _g(){ return [this.a,this.b,this.c,this.d,this.e,this.f]; }
  multiply(o){ return new DOMMatrix(mul(this._g(),new DOMMatrix(o)._g())); } translate(x,y){ return new DOMMatrix(mul(this._g(),[1,0,0,1,x||0,y||0])); } scale(x,y){ return new DOMMatrix(mul(this._g(),[x,0,0,y===undefined?x:y,0,0])); } rotate(d){ var c=Math.cos(d*Math.PI/180), s=Math.sin(d*Math.PI/180); return new DOMMatrix(mul(this._g(),[c,s,-s,c,0,0])); }
  inverse(){ var d=this.a*this.d-this.b*this.c; return new DOMMatrix(d?[this.d/d,-this.b/d,-this.c/d,this.a/d,(this.c*this.f-this.d*this.e)/d,(this.b*this.e-this.a*this.f)/d]:[NaN,NaN,NaN,NaN,NaN,NaN]); }
  multiplySelf(o){ return this._set(this.multiply(o)._g()); } translateSelf(x,y){ return this._set(this.translate(x,y)._g()); } scaleSelf(x,y){ return this._set(this.scale(x,y)._g()); } rotateSelf(d){ return this._set(this.rotate(d)._g()); } invertSelf(){ return this._set(this.inverse()._g()); }
  transformPoint(p){ p=p||{}; var x=p.x||0, y=p.y||0; return new DOMPoint(this.a*x+this.c*y+this.e,this.b*x+this.d*y+this.f,p.z,p.w); } toString(){ return 'matrix('+this._g().join(', ')+')'; } toFloat32Array(){ return new Float32Array([this.a,this.b,0,0,this.c,this.d,0,0,0,0,1,0,this.e,this.f,0,1]); }
}
function mul(m,n){ return [m[0]*n[0]+m[2]*n[1],m[1]*n[0]+m[3]*n[1],m[0]*n[2]+m[2]*n[3],m[1]*n[2]+m[3]*n[3],m[0]*n[4]+m[2]*n[5]+m[4],m[1]*n[4]+m[3]*n[5]+m[5]]; }

/* ---- pictures: "load" comes when the picture is really here */
var pics=new Set(), picTimer=0;
function picInfo(i){ var s=D(45,i.__h); return typeof s==='string'?s.split(' ').map(Number):[3,0,0]; }
function watchPic(i){ pics.add(i); if(!picTimer) picTimer=si(lookPics,60); }
function lookPics(){ pics.forEach(function(i){ var s=picInfo(i); if(s[0]<2) return; pics.delete(i); dispatch(i,new Event(s[0]===2?'load':'error')); }); if(!pics.size&&picTimer){ g.clearInterval(picTimer); picTimer=0; } }
Object.defineProperties(HTMLImageElement.prototype,{
  src:{configurable:true,enumerable:true,get:function(){ var v=this.getAttribute('src'); return v===null?'':abs(v); },set:function(v){ this.setAttribute('src',v); }},
  complete:{configurable:true,get:function(){ return !this.getAttribute('src')&&!this.getAttribute('srcset')||picInfo(this)[0]>=2; }},
  naturalWidth:{configurable:true,get:function(){ return picInfo(this)[1]; }}, naturalHeight:{configurable:true,get:function(){ return picInfo(this)[2]; }},
  decode:{configurable:true,writable:true,value:function(){ var i=this; return new Promise(function(ok,no){ var s=picInfo(i)[0]; if(s===2) return ok(); if(s===3) return no(new DOMException('The source image cannot be decoded.','EncodingError')); add(i,'load',ok,{once:true}); add(i,'error',function(){ no(new DOMException('The source image cannot be decoded.','EncodingError')); },{once:true}); watchPic(i); }); }}
});
(function(){ var o=Element.prototype.setAttribute; HTMLImageElement.prototype.setAttribute=function(n,v){ o.call(this,n,v); if((n==='src'||n==='srcset')&&v) watchPic(this); }; })();

/* ---- text controls */
patch(Control,{
  _sel(){ var s=D(44,this.__h,0); return typeof s==='string'?s.split(' ').map(Number):[this.value.length,this.value.length]; },
  get selectionStart(){ return this._sel()[0]; }, set selectionStart(v){ this.setSelectionRange(v,Math.max(v,this._sel()[1])); }, get selectionEnd(){ return this._sel()[1]; }, set selectionEnd(v){ this.setSelectionRange(Math.min(v,this._sel()[0]),v); }, get selectionDirection(){ return 'none'; },
  setSelectionRange(a,b){ var n=this.value.length; D(44,this.__h,Math.max(0,Math.min(n,a|0)),'',String(Math.max(0,Math.min(n,b|0)))); }, select(){ this.setSelectionRange(0,this.value.length); },
  setRangeText(t,a,b){ var v=this.value, s=this._sel(); if(a===undefined){ a=s[0]; b=s[1]; } this.value=v.slice(0,a)+t+v.slice(b); this.setSelectionRange(a+t.length,a+t.length); },
  get validity(){ var v=this.value, t=this.type, r={valueMissing:false,typeMismatch:false,patternMismatch:false,tooLong:false,tooShort:false,rangeUnderflow:false,rangeOverflow:false,stepMismatch:false,badInput:false,customError:!!this.__cm}, A=this, a=function(k){ return A.getAttribute(k); };
    if(this.required) r.valueMissing=t==='checkbox'?!this.checked:t==='radio'?!Array.from((this.form||doc).querySelectorAll('input[type="radio"]')).some(function(x){ return x.name===A.name&&x.checked; }):!v;
    if(v){ r.typeMismatch=t==='email'?!/^[\w.!#$%&'*+\/=?^`{|}~-]+@[a-z0-9-]+(\.[a-z0-9-]+)*$/i.test(v):t==='url'?!/^[a-z][a-z0-9+.-]*:\S+$/i.test(v):false; if(a('pattern')) try{ r.patternMismatch=!new RegExp('^(?:'+a('pattern')+')$','u').test(v); }catch(e){} if(a('minlength')) r.tooShort=v.length<+a('minlength'); if(t==='number'||t==='range'){ r.badInput=isNaN(+v); if(a('min')) r.rangeUnderflow=+v<+a('min'); if(a('max')) r.rangeOverflow=+v>+a('max'); } else if(t==='date'||t==='month'||t==='time'){ if(a('min')) r.rangeUnderflow=v<a('min'); if(a('max')) r.rangeOverflow=v>a('max'); } }
    r.valid=!Object.keys(r).some(function(k){ return r[k]; }); return r; },
  get willValidate(){ return !this.disabled&&!/^(hidden|button|reset)$/.test(this.type); },
  get validationMessage(){ var v=this.validity; return !this.willValidate||v.valid?'':this.__cm||(v.valueMissing?'이 입력란을 작성하세요.':v.typeMismatch?'올바른 형식으로 입력하세요.':v.patternMismatch?'요청한 형식과 일치시키세요.':v.tooShort?'더 길게 입력하세요.':'올바른 값을 입력하세요.'); },
  checkValidity(){ if(!this.willValidate||this.validity.valid) return true; dispatch(this,new Event('invalid',{cancelable:true})); return false; }, reportValidity(){ var ok=this.checkValidity(); if(!ok) this.focus(); return ok; },
  setCustomValidity(m){ Object.defineProperty(this,'__cm',{value:String(m||''),writable:true,configurable:true}); }
});
patch(HTMLInputElement,{ get valueAsNumber(){ var t=this.type; return t==='date'?Date.parse(this.value):parseFloat(this.value); }, set valueAsNumber(v){ this.value=this.type==='date'?new Date(v).toISOString().slice(0,10):String(v); }, get valueAsDate(){ var d=new Date(this.value); return isNaN(d)?null:d; }, set valueAsDate(d){ this.value=d?d.toISOString().slice(0,10):''; },
  stepUp(n){ this.value=String((parseFloat(this.value)||0)+(n===undefined?1:n)*(parseFloat(this.step)||1)); }, stepDown(n){ this.stepUp(-(n===undefined?1:n)); }, showPicker(){ this.focus(); }, get files(){ return this.type==='file'?list([]):null; }, get list(){ var i=this.getAttribute('list'); return i?doc.getElementById(i):null; } });
Object.defineProperty(HTMLElement.prototype,'contentEditable',{configurable:true,get:function(){ return this.getAttribute('contenteditable')||'inherit'; },set:function(v){ this.setAttribute('contenteditable',v); }});
Object.defineProperty(HTMLElement.prototype,'isContentEditable',{configurable:true,get:function(){ var e=this.closest('[contenteditable]'); return !!e&&e.getAttribute('contenteditable')!=='false'; }});

/* ---- ranges and the selection of scripts */
function lenOf(n){ return n.nodeType===3||n.nodeType===8?n.data.length:n.childNodes.length; }
function indexOf(n){ return n.parentNode?Array.prototype.indexOf.call(n.parentNode.childNodes,n):0; }
class Range{
  constructor(){ this.startContainer=this.endContainer=doc; this.startOffset=this.endOffset=0; }
  get collapsed(){ return this.startContainer===this.endContainer&&this.startOffset===this.endOffset; }
  get commonAncestorContainer(){ var a=this.startContainer; while(a&&!(a===doc||a.contains(this.endContainer))) a=a.parentNode; return a||doc; }
  setStart(n,o){ this.startContainer=n; this.startOffset=o; if(!this._ok()) this.collapse(true); } setEnd(n,o){ this.endContainer=n; this.endOffset=o; if(!this._ok()) this.collapse(false); }
  _ok(){ var a=this.startContainer, b=this.endContainer; if(a===b) return this.startOffset<=this.endOffset; if(a===doc||b===doc) return a===doc; var p=a.compareDocumentPosition(b); if(p&16){ while(b.parentNode!==a) b=b.parentNode; return indexOf(b)>=this.startOffset; } if(p&8){ while(a.parentNode!==b) a=a.parentNode; return indexOf(a)<this.endOffset; } return !!(p&4); }
  setStartBefore(n){ this.setStart(n.parentNode,indexOf(n)); } setStartAfter(n){ this.setStart(n.parentNode,indexOf(n)+1); } setEndBefore(n){ this.setEnd(n.parentNode,indexOf(n)); } setEndAfter(n){ this.setEnd(n.parentNode,indexOf(n)+1); }
  selectNode(n){ var i=indexOf(n); this.startContainer=this.endContainer=n.parentNode; this.startOffset=i; this.endOffset=i+1; } selectNodeContents(n){ this.startContainer=this.endContainer=n; this.startOffset=0; this.endOffset=lenOf(n); }
  collapse(s){ if(s){ this.endContainer=this.startContainer; this.endOffset=this.startOffset; } else{ this.startContainer=this.endContainer; this.startOffset=this.endOffset; } }
  cloneRange(){ var r=new Range(); r.startContainer=this.startContainer; r.startOffset=this.startOffset; r.endContainer=this.endContainer; r.endOffset=this.endOffset; return r; }
  _walk(f){ var r=this, a=r.startContainer, b=r.endContainer, on=false, end=false; (function go(n){
      if(end) return; if(n.nodeType===3){ var s=n===a?r.startOffset:0, e=n===b?r.endOffset:n.data.length; if(n===a) on=true; if(on&&e>=s) f(n,s,e); if(n===b) end=true; return; }
      var k=Array.from(n.childNodes); for(var i=0;i<=k.length&&!end;i++){ if(n===a&&i===r.startOffset) on=true; if(n===b&&i===r.endOffset){ end=true; return; } if(i<k.length) go(k[i]); } })(this.commonAncestorContainer===doc?doc.documentElement:this.commonAncestorContainer); }
  toString(){ var s=''; this._walk(function(n,a,b){ s+=n.data.slice(a,b); }); return s; }
  deleteContents(){ var l=[]; this._walk(function(n,a,b){ l.push([n,a,b]); }); var c=this.startContainer; if(c===this.endContainer&&c.nodeType!==3){ Array.from(c.childNodes).slice(this.startOffset,this.endOffset).forEach(function(n){ n.remove(); }); } else l.forEach(function(x){ x[0].data=x[0].data.slice(0,x[1])+x[0].data.slice(x[2]); }); this.collapse(true); }
  cloneContents(){ var f=doc.createDocumentFragment(), c=this.startContainer; if(c===this.endContainer&&c.nodeType!==3) Array.from(c.childNodes).slice(this.startOffset,this.endOffset).forEach(function(n){ f.appendChild(n.cloneNode(true)); }); else f.appendChild(doc.createTextNode(this.toString())); return f; }
  extractContents(){ var f=this.cloneContents(); this.deleteContents(); return f; }
  insertNode(n){ var c=this.startContainer; if(c.nodeType===3){ var t=this.startOffset<c.data.length?c.splitText(this.startOffset):c.nextSibling; c.parentNode.insertBefore(n,t); } else c.insertBefore(n,c.childNodes[this.startOffset]||null); }
  surroundContents(n){ var f=this.extractContents(); this.insertNode(n); n.appendChild(f); this.selectNode(n); }
  createContextualFragment(s){ var t=make0.call(doc,'div'), f=doc.createDocumentFragment(), n; t.innerHTML=s; while((n=t.firstChild)) f.appendChild(n); return f; }
  getClientRects(){ var l=[]; this._walk(function(n,a,b){ if(b>a){ var q=D(32,n.__h).split(' ').map(Number); if(q[2]) l.push(new DOMRect(q[0],q[1]-(q[5]?0:g.scrollY),q[2],q[3])); } }); return l; }
  getBoundingClientRect(){ var c=this.startContainer; if(c===this.endContainer&&c.nodeType===1&&!this.startOffset&&this.endOffset===lenOf(c)) return c.getBoundingClientRect(); var l=this.getClientRects(); if(!l.length) return new DOMRect(0,0,0,0); var x=Math.min.apply(0,l.map(function(r){ return r.left; })), y=Math.min.apply(0,l.map(function(r){ return r.top; })), X=Math.max.apply(0,l.map(function(r){ return r.right; })), Y=Math.max.apply(0,l.map(function(r){ return r.bottom; })); return new DOMRect(x,y,X-x,Y-y); }
  compareBoundaryPoints(h,r){ var a=h===0||h===3?[this.startContainer,this.startOffset]:[this.endContainer,this.endOffset], b=h===0||h===1?[r.startContainer,r.startOffset]:[r.endContainer,r.endOffset]; if(a[0]===b[0]) return a[1]<b[1]?-1:a[1]>b[1]?1:0; var t=new Range(); t.startContainer=a[0]; t.startOffset=a[1]; t.endContainer=b[0]; t.endOffset=b[1]; return t._ok()?-1:1; }
  intersectsNode(n){ var hit=false; this._walk(function(t){ if(n===t||n.contains(t)) hit=true; }); return hit; } detach(){}
}
Object.assign(Range,{START_TO_START:0,START_TO_END:1,END_TO_END:2,END_TO_START:3});
class Selection{ constructor(){ this._r=null; } get rangeCount(){ return this._r?1:0; } getRangeAt(){ if(!this._r) throw new DOMException('0 is not a valid index.','IndexSizeError'); return this._r; } addRange(r){ this._r=r; dispatch(doc,new Event('selectionchange')); } removeRange(){ this._r=null; } removeAllRanges(){ this._r=null; } empty(){ this._r=null; }
  get isCollapsed(){ return !this._r||this._r.collapsed; } get type(){ return !this._r?'None':this._r.collapsed?'Caret':'Range'; } get anchorNode(){ return this._r?this._r.startContainer:null; } get anchorOffset(){ return this._r?this._r.startOffset:0; } get focusNode(){ return this._r?this._r.endContainer:null; } get focusOffset(){ return this._r?this._r.endOffset:0; }
  collapse(n,o){ if(!n) return this.removeAllRanges(); var r=new Range(); r.setStart(n,o||0); r.collapse(true); this._r=r; } setBaseAndExtent(a,b,c,d){ var r=new Range(); r.setStart(a,b); r.setEnd(c,d); this._r=r; } extend(n,o){ if(this._r) this._r.setEnd(n,o); } selectAllChildren(n){ var r=new Range(); r.selectNodeContents(n); this._r=r; } collapseToEnd(){ if(this._r) this._r.collapse(false); } collapseToStart(){ if(this._r) this._r.collapse(true); } containsNode(n){ return !!this._r&&this._r.intersectsNode(n); } deleteFromDocument(){ if(this._r) this._r.deleteContents(); } toString(){ return this._r?this._r.toString():''; } }
var sel=new Selection();
Document.prototype.createRange=function(){ return new Range(); };
Document.prototype.elementFromPoint=function(x,y){ var h=D(43,ROOT,x|0,String((y|0)+g.scrollY),String(g.scrollY)); return h?W(h):null; };
Document.prototype.elementsFromPoint=function(x,y){ var a=[], e=this.elementFromPoint(x,y); for(;e;e=e.parentElement) a.push(e); return a; };
Document.prototype.createAttribute=function(n){ return {name:String(n),value:''}; };
Document.prototype.createProcessingInstruction=function(){ return doc.createComment(''); };
Document.prototype.createNodeIterator=function(r,w,f){ return doc.createTreeWalker(r,w,f); };
Document.prototype.startViewTransition=function(f){ var p=Promise.resolve().then(f); return {finished:p,ready:p,updateCallbackDone:p,skipTransition:NO}; };
/* Copying works through a control that is marked, as many "copy" buttons do it */
Document.prototype.execCommand=function(c,u,v){ c=String(c).toLowerCase(); if(c==='copy'||c==='cut'){ var a=doc.activeElement, t=a instanceof Control?a.value.slice(a.selectionStart,a.selectionEnd):sel.toString(); return !!t&&toClip(t); } if(c==='inserttext'&&doc.activeElement instanceof Control){ doc.activeElement.setRangeText(String(v)); fire(doc.activeElement,'input',true); return true; } return false; };
Document.prototype.queryCommandSupported=function(c){ return /^(copy|cut|inserttext)$/i.test(c); };
g.navigator.clipboard={ writeText:function(t){ return toClip(t)?Promise.resolve():Promise.reject(new DOMException('Write permission denied.','NotAllowedError')); }, readText:function(){ return Promise.reject(new DOMException('Read permission denied.','NotAllowedError')); }, write:function(l){ var i=l&&l[0]&&l[0]._d&&l[0]._d['text/plain']; return i?Promise.resolve(i).then(function(b){ return b instanceof Blob?b.text():b; }).then(function(t){ return g.navigator.clipboard.writeText(t); }):Promise.reject(new DOMException('not supported','NotAllowedError')); } };
class ClipboardItem{ constructor(d){ this._d=d; this.types=Object.keys(d); } getType(t){ return Promise.resolve(this._d[t]); } }

/* ---- animations and transitions */
var aniNo=0;
class Animation extends EventTarget{ constructor(){ super(); var a=this; a.playState='running'; a.currentTime=0; a.playbackRate=1; a.finished=new Promise(function(ok,no){ a._ok=ok; a._no=no; }); a.finished.catch(NO); a.ready=Promise.resolve(a); }
  _stop(s){ if(this.playState==='finished'||this.playState==='idle') return false; this.playState=s; g.clearTimeout(this._t); if(s==='idle'||!this._keep) this._off(); return true; } _off(){ if(this._n){ if(this._e.style.animationName===this._name) this._e.style.animation=this._was; this._n.remove(); this._n=null; } }
  finish(){ if(this._stop('finished')){ this._ok(this); dispatch(this,new Event('finish')); } } cancel(){ if(this._stop('idle')){ this._no(new DOMException('The user aborted a request.','AbortError')); dispatch(this,new Event('cancel')); } else this._off(); } play(){} pause(){} reverse(){ this.finish(); } commitStyles(){} persist(){} updatePlaybackRate(){} }
handlers(Animation,'finish cancel remove');
Element.prototype.animate=function(k,o){
  o=typeof o==='number'?{duration:o}:Object.assign({},o); var a=new Animation(), e=this, d=+o.duration||0, l=+o.delay||0, n=o.iterations===undefined?1:o.iterations, f, name='jga'+(++aniNo), css='', prop=function(q){ return Object.keys(q).filter(function(x){ return !/^(offset|easing|composite)$/.test(x); }).map(function(x){ return kebab(x)+':'+q[x]; }).join(';'); };
  if(k&&!Array.isArray(k)){ var m=0; for(var x in k) if(Array.isArray(k[x])) m=Math.max(m,k[x].length); f=[]; for(var i=0;i<Math.max(1,m);i++){ var q={}; for(x in k) if(!/^(offset|easing|composite)$/.test(x)){ var v=[].concat(k[x]); if(v[i]!==undefined) q[x]=v[i]; } f.push(q); } k=f; }
  k=Array.from(k||[]); a.effect={target:e,getTiming:function(){ return o; },getKeyframes:function(){ return k; },getComputedTiming:function(){ return Object.assign({progress:null},o); }}; a._e=e; a._keep=/forwards|both/.test(o.fill||''); a.id=o.id||'';
  if(k.length){ k.forEach(function(q,i){ var p=q.offset!=null?q.offset*100:k.length<2?100:i*100/(k.length-1); css+=p+'%{'+prop(q)+(q.easing?';animation-timing-function:'+q.easing:'')+'}'; });
    a._name=name; a._was=e.style.animation||''; a._n=make0.call(doc,'style'); a._n.textContent='@keyframes '+name+'{'+css+'}'; doc.head.appendChild(a._n); e.style.animation=name+' '+Math.max(1,d)+'ms '+(o.easing||'linear')+' '+l+'ms '+(n===Infinity?'infinite':n)+' '+(o.direction||'normal')+' '+(o.fill||'none'); }
  if(n!==Infinity) a._t=st(function(){ a.finish(); },l+d*n); Object.defineProperty(e,'__an',{value:(e.__an||[]).filter(function(z){ return z.playState==='running'; }).concat([a]),writable:true,configurable:true}); return a;
};
Element.prototype.getAnimations=function(){ return (this.__an||[]).filter(function(a){ return a.playState==='running'; }); };
Document.prototype.getAnimations=function(){ return []; };
/* Changes of style take effect at once here; whoever waits for the end of a transition is told so after its time */
var enders=new Map();
heard=function(o,t){ if((t==='transitionend'||t==='webkitTransitionEnd')&&o instanceof Element&&!enders.has(o)){ enders.set(o,0); if(D(46,o.__h)) styled(o); } };
styled=function(o){ enders.forEach(function(t,e){ if(t||!e.isConnected||!(e===o||o.contains(e))) return; enders.set(e,1); st(function(){ var d=getComputedStyle(e), ms=function(s){ return Math.max.apply(0,String(s||'0').split(',').map(function(x){ return (parseFloat(x)||0)*(/ms/.test(x)?1:1000); })); }, w=ms(d.transitionDuration)+ms(d.transitionDelay); if(!(w>0)){ enders.set(e,0); return; } st(function(){ enders.set(e,0); ['transitionend','webkitTransitionEnd'].forEach(function(n){ var v=new Event(n,{bubbles:true}); v.propertyName=(d.transitionProperty||'all').split(',')[0].trim(); v.elapsedTime=w/1000; dispatch(e,v); }); },w); },0); }); };
class TransitionEvent extends Event{ constructor(t,o){ super(t,o); o=o||{}; this.propertyName=o.propertyName||''; this.elapsedTime=o.elapsedTime||0; } } class AnimationEvent extends Event{ constructor(t,o){ super(t,o); o=o||{}; this.animationName=o.animationName||''; this.elapsedTime=o.elapsedTime||0; } }

/* ---- the rest */
class DragEvent extends MouseEvent{ constructor(t,o){ super(t,o); this.dataTransfer=o&&o.dataTransfer||null; } } class WheelEvent extends MouseEvent{ constructor(t,o){ super(t,o); o=o||{}; this.deltaX=o.deltaX||0; this.deltaY=o.deltaY||0; this.deltaMode=0; } } class TouchEvent extends UIEvent{ constructor(t,o){ super(t,o); o=o||{}; this.touches=o.touches||[]; this.changedTouches=o.changedTouches||[]; } }
class ProgressEvent extends Event{ constructor(t,o){ super(t,o); o=o||{}; this.lengthComputable=!!o.lengthComputable; this.loaded=o.loaded||0; this.total=o.total||0; } } class ErrorEvent extends Event{ constructor(t,o){ super(t,o); o=o||{}; this.message=o.message||''; this.error=o.error; this.filename=o.filename||''; this.lineno=o.lineno||0; } } class PromiseRejectionEvent extends Event{ constructor(t,o){ super(t,o); this.promise=o&&o.promise; this.reason=o&&o.reason; } }
class CloseEvent extends Event{ constructor(t,o){ super(t,o); o=o||{}; this.code=o.code||0; this.reason=o.reason||''; this.wasClean=!!o.wasClean; } } class StorageEvent extends Event{ constructor(t,o){ super(t,o); Object.assign(this,{key:null,oldValue:null,newValue:null,url:''},o); } } class HashChangeEvent extends Event{ constructor(t,o){ super(t,o); this.oldURL=o&&o.oldURL||''; this.newURL=o&&o.newURL||''; } } class PopStateEvent extends Event{ constructor(t,o){ super(t,o); this.state=o&&o.state||null; } } class SubmitEvent extends Event{ constructor(t,o){ super(t,o); this.submitter=o&&o.submitter||null; } } class CompositionEvent extends UIEvent{ constructor(t,o){ super(t,o); this.data=o&&o.data||''; } } class ToggleEvent extends Event{ constructor(t,o){ super(t,o); this.newState=o&&o.newState||''; this.oldState=o&&o.oldState||''; } }
class XMLSerializer{ serializeToString(n){ return n===doc||n.documentElement===n?doc.documentElement.outerHTML:n.nodeType===3?n.data:n.nodeType===11?n.childNodes.map(function(c){ return new XMLSerializer().serializeToString(c); }).join(''):n.outerHTML; } }
AbortSignal.abort=function(r){ var c=new AbortController(); c.abort(r); return c.signal; }; AbortSignal.timeout=function(ms){ var c=new AbortController(); st(function(){ c.abort(new DOMException('signal timed out','TimeoutError')); },ms); return c.signal; }; AbortSignal.any=function(l){ var c=new AbortController(); Array.from(l).forEach(function(s){ if(s.aborted) c.abort(s.reason); else add(s,'abort',function(){ c.abort(s.reason); }); }); return c.signal; };
class PerformanceObserver{ constructor(f){} observe(){} disconnect(){} takeRecords(){ return []; } static get supportedEntryTypes(){ return ['mark','measure']; } }
class Notification extends EventTarget{ static requestPermission(f){ if(f) f('denied'); return Promise.resolve('denied'); } close(){} } Notification.permission='denied';
(function(){
  var P=g.performance, l=[], find=function(n){ for(var i=l.length;i--;) if(l[i].name===n&&l[i].entryType==='mark') return l[i].startTime; return 0; };
  P.timeOrigin=Date.now()-P.now(); P.mark=function(n,o){ var e={name:String(n),entryType:'mark',startTime:o&&o.startTime!==undefined?o.startTime:P.now(),duration:0,detail:o&&o.detail||null}; l.push(e); if(l.length>2000) l.splice(0,1000); return e; };
  P.measure=function(n,a,b){ var o=a&&typeof a==='object'?a:{start:a,end:b}, t=function(v,d){ return v===undefined?d:typeof v==='number'?v:find(v); }, s=t(o.start,0), e={name:String(n),entryType:'measure',startTime:s,duration:(o.duration!==undefined?o.duration:t(o.end,P.now())-s),detail:o.detail||null}; l.push(e); return e; };
  P.getEntries=function(){ return l.slice(); }; P.getEntriesByType=function(t){ return l.filter(function(e){ return e.entryType===t; }); }; P.getEntriesByName=function(n,t){ return l.filter(function(e){ return e.name===n&&(!t||e.entryType===t); }); };
  P.clearMarks=function(n){ l=l.filter(function(e){ return e.entryType!=='mark'||(n!==undefined&&e.name!==n); }); }; P.clearMeasures=function(n){ l=l.filter(function(e){ return e.entryType!=='measure'||(n!==undefined&&e.name!==n); }); }; P.clearResourceTimings=P.setResourceTimingBufferSize=NO; P.toJSON=function(){ return {timeOrigin:P.timeOrigin}; };
  var t=Math.round(P.timeOrigin); P.timing={navigationStart:t,fetchStart:t,domainLookupStart:t,domainLookupEnd:t,connectStart:t,connectEnd:t,requestStart:t,responseStart:t,responseEnd:t,domLoading:t,domInteractive:t,domContentLoadedEventStart:t,domContentLoadedEventEnd:t,domComplete:t,loadEventStart:t,loadEventEnd:t}; P.navigation={type:0,redirectCount:0};
  var S=g.screen; if(S){ if(!S.orientation) S.orientation=Object.assign(new EventTarget(),{type:'landscape-primary',angle:0,lock:function(){ return Promise.reject(new DOMException('not supported','NotSupportedError')); },unlock:NO}); S.availLeft=S.availTop=0; }
  var N=g.navigator, put=function(k,v){ if(!(k in N)) N[k]=v; }; put('languages',['ko-KR','ko','en-US','en']); put('vendor',''); put('appName','Netscape'); put('appCodeName','Mozilla'); put('product','Gecko'); put('appVersion',String(N.userAgent).replace(/^Mozilla\//,'')); put('maxTouchPoints',0); put('doNotTrack',null); put('webdriver',false); put('pdfViewerEnabled',false); put('plugins',list([])); put('mimeTypes',list([])); put('javaEnabled',function(){ return false; }); put('vibrate',function(){ return false; });
  put('sendBeacon',function(u,d){ st(function(){ try{ request('POST',u,d instanceof Blob?text8(d._b):d,d instanceof Blob&&d.type?{'Content-Type':d.type}:{},'include'); }catch(e){} },0); return true; });
  put('permissions',{query:function(q){ return Promise.resolve(Object.assign(new EventTarget(),{name:q&&q.name,state:'denied',onchange:null})); }}); put('userActivation',{hasBeenActive:true,isActive:true});
  if(!g.CSS) pub({CSS:{}}); if(!g.CSS.escape) g.CSS.escape=function(s){ return esc(s); }; if(!g.CSS.supports) g.CSS.supports=function(){ return true; };
})();
/* localStorage.name and "name" in localStorage */
['localStorage','sessionStorage'].forEach(function(n){ var s=g[n]; if(!s||s.__px) return; var keys=function(){ var a=[], l=s.length|0; for(var i=0;i<l;i++) a.push(s.key(i)); return a; };
  pub({[n]:new Proxy(s,{ get:function(t,k){ if(k==='__px') return true; if(typeof k!=='string'||k in s){ var v=s[k]; return typeof v==='function'?v.bind(s):v; } var r=s.getItem(k); return r===null?undefined:r; }, set:function(t,k,v){ s.setItem(k,String(v)); return true; }, has:function(t,k){ return k in s||s.getItem(String(k))!==null; }, deleteProperty:function(t,k){ s.removeItem(k); return true; }, ownKeys:function(){ return Array.from(new Set(keys().concat(Reflect.ownKeys(s).filter(function(k){ var d=Reflect.getOwnPropertyDescriptor(s,k); return d&&!d.configurable; })))); }, getOwnPropertyDescriptor:function(t,k){ var d=Reflect.getOwnPropertyDescriptor(s,k); if(d&&!d.configurable) return d; var v=s.getItem(String(k)); return v===null?undefined:{value:v,enumerable:true,configurable:true,writable:true}; } })}); });
/* matchMedia tells its listeners when the window gets another size */
var media=[], mm0=matchMedia;
class MediaQueryList extends EventTarget{ constructor(q){ super(); this.media=String(q); this._w=mm0(q).matches; media.push(this); if(media.length>400) media.shift(); } get matches(){ return mm0(this.media).matches; } addListener(f){ add(this,'change',f); } removeListener(f){ del(this,'change',f); } }
handlers(MediaQueryList,'change');
resized=function(){ media.slice().forEach(function(m){ var v=m.matches; if(v!==m._w){ m._w=v; var e=new Event('change'); e.matches=v; e.media=m.media; dispatch(m,e); } }); };
class VisualViewport extends EventTarget{ get width(){ return g.innerWidth; } get height(){ return g.innerHeight; } get scale(){ return 1; } get offsetLeft(){ return 0; } get offsetTop(){ return 0; } get pageLeft(){ return 0; } get pageTop(){ return g.scrollY; } }
/* Dialogs, popovers and details */
patch(HTMLDialogElement,{ show(){ this.open=true; }, showModal(){ this.setAttribute('jgmodal',''); this.open=true; }, close(v){ if(!this.open) return; if(v!==undefined) this.returnValue=String(v); this.removeAttribute('jgmodal'); this.open=false; fire(this,'close'); } });
patch(HTMLElement,{ get popover(){ return this.getAttribute('popover'); }, set popover(v){ if(v==null) this.removeAttribute('popover'); else this.setAttribute('popover',v); }, _pop(on){ if(on===this.hasAttribute('jgopen')) return; var e=new ToggleEvent('beforetoggle',{cancelable:true,newState:on?'open':'closed',oldState:on?'closed':'open'}); if(!dispatch(this,e)) return; this.toggleAttribute('jgopen',on); dispatch(this,new ToggleEvent('toggle',{newState:e.newState,oldState:e.oldState})); }, showPopover(){ this._pop(true); }, hidePopover(){ this._pop(false); }, togglePopover(f){ this._pop(f===undefined?!this.hasAttribute('jgopen'):!!f); return this.hasAttribute('jgopen'); } });
doc.addEventListener('click',function(e){ var b=e.target&&e.target.closest&&e.target.closest('[popovertarget]'), t=b&&doc.getElementById(b.getAttribute('popovertarget')), a=b&&b.getAttribute('popovertargetaction'); if(t&&!e.defaultPrevented) t.togglePopover(a==='show'?true:a==='hide'?false:undefined); if(!t) doc.querySelectorAll('[popover][jgopen]').forEach(function(p){ if(p.getAttribute('popover')!=='manual'&&!p.contains(e.target)) p.hidePopover(); });
  var f=e.target&&e.target.closest&&e.target.closest('form[method="dialog"] button'), d=f&&f.closest('dialog'); if(d&&!e.defaultPrevented){ e.preventDefault(); d.close(f.value); } });

pub({btoa,atob,Blob,File,FileReader,ReadableStream,WritableStream,TransformStream,TextDecoderStream,TextEncoderStream,MessagePort,MessageChannel,BroadcastChannel,Worker,WebSocket,EventSource,customElements:new CustomElementRegistry(),CustomElementRegistry,ShadowRoot,CSSStyleSheet,CSSRule,HTMLSlotElement,
  CanvasRenderingContext2D,CanvasGradient,CanvasPattern,ImageData,Path2D,ImageBitmap,createImageBitmap,OffscreenCanvas,DOMPoint,DOMMatrix,WebKitCSSMatrix:DOMMatrix,DOMRectReadOnly:DOMRect,DOMMatrixReadOnly:DOMMatrix,DOMPointReadOnly:DOMPoint,Range,Selection,ClipboardItem,Animation,TransitionEvent,AnimationEvent,DragEvent,WheelEvent,TouchEvent,ProgressEvent,ErrorEvent,PromiseRejectionEvent,CloseEvent,StorageEvent,HashChangeEvent,PopStateEvent,SubmitEvent,CompositionEvent,ToggleEvent,
  XMLSerializer,PerformanceObserver,Notification,MediaQueryList,matchMedia:function(q){ return new MediaQueryList(q); },visualViewport:new VisualViewport(),structuredClone:function(v){ return clone(v); },getSelection:function(){ return sel; },Audio:function(u){ var a=doc.createElement('audio'); if(u) a.src=u; return a; },CSSStyleDeclaration:function(){},NodeList:Array,HTMLCollection:Array,Attr:function(){},Selection,XMLDocument:Document,reportError:report,
  postMessage:function(d){ d=clone(d); st(function(){ dispatch(g,new MessageEvent('message',{data:d,origin:g.location.origin,source:g})); },0); }});
started=function(){ declared(); doc.querySelectorAll('img[onload],img[onerror]').forEach(watchPic); };
