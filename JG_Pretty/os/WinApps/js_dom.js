/* js_dom.js - the document that page scripts see when the page engine shows the page.
 * Everything goes through __dom(op, node, number, text, text): see wl_dom() in web_layout_dom.h.
 * A node is a number; each number has exactly one object, so that "a === b" works.
 * After a change run: python js_dom_make.py   (writes js_dom.h, which js_quickjs.c includes) */
(function(g){
'use strict';
var D=g.__dom, old=g.document, cache=new Map();
var NO=function(){}, st=g.setTimeout, si=g.setInterval, http=g.__qjs_http_sync;

/* ---- events */
function Store(){ this.l={}; }
function add(o,t,f,opt){
  if(!f) return; t=String(t);
  var cap=opt===true||!!(opt&&opt.capture), s=o.__ev||(Object.defineProperty(o,'__ev',{value:new Store(),enumerable:false}),o.__ev);
  var a=s.l[t]||(s.l[t]=[]);
  for(var i=0;i<a.length;i++) if(a[i].f===f&&a[i].c===cap) return;
  a.push({f:f,c:cap,once:!!(opt&&opt.once)}); if(heard) heard(o,t); if(opt&&opt.signal) add(opt.signal,'abort',function(){ del(o,t,f,cap); });
}
function del(o,t,f,opt){
  var cap=opt===true||!!(opt&&opt.capture), a=o.__ev&&o.__ev.l[t];
  if(a) o.__ev.l[t]=a.filter(function(x){return !(x.f===f&&x.c===cap);});
}
function report(e){ console.error(String(e)+(e&&e.stack?'\n'+e.stack:'')); }
function call(o,ev,phase){
  ev.currentTarget=o; ev.eventPhase=phase;
  var a=o.__ev&&o.__ev.l[ev.type];
  if(a) a.slice().forEach(function(x){
    if(ev.__now||(phase===1&&!x.c)||(phase===3&&x.c)) return;
    if(x.once) del(o,ev.type,x.f,x.c);
    try{ if(typeof x.f==='function') x.f.call(o,ev); else if(x.f.handleEvent) x.f.handleEvent(ev); }catch(e){ report(e); }
  });
  if(phase!==1&&!ev.__now){
    var h=o['on'+ev.type];
    if(typeof h==='function') try{ if(h.call(o,ev)===false) ev.preventDefault(); }catch(e){ report(e); }
  }
}
function dispatch(o,ev){
  var path=[], p=o;
  while(p){ path.push(p); p=p===doc?g:p===g?null:(p.parentNode||(p.host||null)); }
  if(ev.type==='load'&&o!==g) path=path.filter(function(x){return x!==g;});
  ev.target=ev.srcElement=o; ev.__path=path;
  for(var i=path.length-1;i>0&&!ev.__stop;i--) call(path[i],ev,1);
  if(!ev.__stop) call(o,ev,2);
  if(ev.bubbles) for(i=1;i<path.length&&!ev.__stop;i++) call(path[i],ev,3);
  ev.currentTarget=null; ev.eventPhase=0;
  return !ev.defaultPrevented;
}
class Event{
  constructor(t,o){ o=o||{}; this.type=String(t); this.bubbles=!!o.bubbles; this.cancelable=!!o.cancelable; this.composed=!!o.composed;
    this.defaultPrevented=false; this.target=null; this.currentTarget=null; this.eventPhase=0; this.isTrusted=false; this.timeStamp=performance.now(); }
  preventDefault(){ if(this.cancelable) this.defaultPrevented=true; }
  stopPropagation(){ this.__stop=true; }
  stopImmediatePropagation(){ this.__stop=this.__now=true; }
  composedPath(){ return (this.__path||[]).slice(); }
  initEvent(t,b,c){ this.type=t; this.bubbles=!!b; this.cancelable=!!c; }
  get returnValue(){ return !this.defaultPrevented; } set returnValue(v){ if(!v) this.preventDefault(); }
  get cancelBubble(){ return !!this.__stop; } set cancelBubble(v){ if(v) this.__stop=true; }
}
function evClass(base,names,def){ return class extends base{ constructor(t,o){ super(t,o); o=o||{}; for(var k of names) this[k]=o[k]!==undefined?o[k]:(def&&k in def?def[k]:0); } }; }
var UIEvent=evClass(Event,['detail','view'],{view:null});
var MouseEvent=evClass(UIEvent,['clientX','clientY','pageX','pageY','screenX','screenY','offsetX','offsetY','button','buttons','ctrlKey','shiftKey','altKey','metaKey','relatedTarget'],{ctrlKey:false,shiftKey:false,altKey:false,metaKey:false,relatedTarget:null});
var PointerEvent=evClass(MouseEvent,['pointerId','pointerType','isPrimary'],{pointerId:1,pointerType:'mouse',isPrimary:true});
var KeyboardEvent=evClass(UIEvent,['key','code','keyCode','which','charCode','ctrlKey','shiftKey','altKey','metaKey','repeat','isComposing'],{key:'',code:'',ctrlKey:false,shiftKey:false,altKey:false,metaKey:false,repeat:false,isComposing:false});
var InputEvent=evClass(UIEvent,['data','inputType'],{data:null,inputType:'insertText'});
var FocusEvent=evClass(UIEvent,['relatedTarget'],{relatedTarget:null});
var CustomEvent=evClass(Event,['detail'],{detail:null});
var MessageEvent=evClass(Event,['data','origin','source'],{data:null,origin:'',source:null});

class EventTarget{
  addEventListener(t,f,o){ add(this,t,f,o); }
  removeEventListener(t,f,o){ del(this,t,f,o); }
  dispatchEvent(e){ return dispatch(this,e); }
}

/* ---- nodes */
function W(h){
  if(!h) return null;
  var o=cache.get(h);
  if(o) return o;
  var t=D(13,h);
  if(t===3) o=new Text(KEY,h); else if(t===8) o=new Comment(KEY,h); else if(t===11) o=new DocumentFragment(KEY,h);
  else { var tag=D(14,h), C=TAGS[tag]||(tag==='svg'?SVGElement:HTMLElement); o=new C(KEY,h); if(tag==='form') o=formOf(o); }
  cache.set(h,o);
  return o;
}
var KEY={};
/* form.user is the control called "user", even if the form has a property of that name */
function formOf(f){
  return new Proxy(f,{get:function(t,k){
    if(typeof k==='string'&&k.slice(0,2)!=='__'&&k!=='constructor'){
      var a=t.__all().filter(function(e){ return e.getAttribute('name')===k||e.id===k; });
      if(a.length) return a.length===1?a[0]:list(a);
      if(/^\d+$/.test(k)) return t.__all()[k];
    }
    return Reflect.get(t,k,t);
  }, has:function(t,k){ return k in t||(typeof k==='string'&&t.__all().some(function(e){ return e.name===k; })); }});
}
function H(n){ return n?n.__h:0; }
function asNode(x){ return x instanceof Node?x:doc.createTextNode(String(x)); }
/* Hooks that js_dom2.js fills in */
var madeBy=null, kidsChanged=null, attrChanged=null, styled=null, heard=null, resized=null, started=null;
function changed(target,type,extra){
  if(type==='childList'&&kidsChanged) kidsChanged(target);
  if(type==='attributes'&&styled&&(extra.attributeName==='class'||extra.attributeName==='style')) styled(target);
  if(!observers.length) return;
  observers.forEach(function(ob){ ob.targets.forEach(function(t){
    if((t.o[type])&&(t.n===target||(t.o.subtree&&t.n.contains(target)))){ ob.queue.push(Object.assign({type:type,target:target,addedNodes:[],removedNodes:[],attributeName:null,oldValue:null,previousSibling:null,nextSibling:null},extra)); wake(); }
  }); });
}
var observers=[], woken=false;
function wake(){ if(woken) return; woken=true; queueMicrotask(function(){ woken=false; observers.slice().forEach(function(o){ if(o.queue.length){ var q=o.takeRecords(); try{ o.cb.call(o,q,o); }catch(e){ report(e); } } }); }); }

class Node extends EventTarget{
  constructor(k,h){ super(); if(k!==KEY){ if(madeBy) return madeBy(new.target); throw new TypeError('Illegal constructor'); } Object.defineProperty(this,'__h',{value:h,enumerable:false}); }
  get nodeType(){ return D(13,this.__h); }
  get nodeName(){ return this.tagName||'#text'; }
  get parentNode(){ var h=D(8,this.__h); return h?W(h):(this.__h===ROOT?doc:null); }
  get parentElement(){ var p=this.parentNode; return p instanceof Element?p:null; }
  get firstChild(){ return W(D(9,this.__h)); }
  get lastChild(){ return W(D(10,this.__h)); }
  get nextSibling(){ return W(D(11,this.__h)); }
  get previousSibling(){ return W(D(12,this.__h)); }
  get childNodes(){ var a=[]; for(var h=D(9,this.__h);h;h=D(11,h)) a.push(W(h)); return list(a); }
  get ownerDocument(){ return doc; }
  get isConnected(){ return !!D(37,this.__h); }
  get baseURI(){ return location.href; }
  get nodeValue(){ return null; } set nodeValue(v){}
  get textContent(){ return D(21,this.__h); } set textContent(v){ D(22,this.__h,0,v==null?'':String(v)); changed(this,'childList'); }
  hasChildNodes(){ return !!D(9,this.__h); }
  insertBefore(n,ref){
    if(!(n instanceof Node)) throw new TypeError('parameter 1 is not a Node');
    var kids=n instanceof DocumentFragment?Array.from(n.childNodes):[n];
    D(6,this.__h,n.__h,'',ref?String(ref.__h):null);
    changed(this,'childList',{addedNodes:kids});
    kids.forEach(inserted);
    return n;
  }
  appendChild(n){ return this.insertBefore(n,null); }
  removeChild(n){ if(!n||n.parentNode!==this) throw new DOMException('The node to be removed is not a child of this node.','NotFoundError'); D(7,n.__h); changed(this,'childList',{removedNodes:[n]}); return n; }
  replaceChild(n,o){ this.insertBefore(n,o); this.removeChild(o); return o; }
  cloneNode(deep){ return W(D(36,this.__h,deep?1:0)); }
  contains(n){ for(;n;n=n.parentNode) if(n===this) return true; return false; }
  isSameNode(n){ return n===this; }
  isEqualNode(n){ return !!n&&(n===this||(n.nodeType===this.nodeType&&n.outerHTML===this.outerHTML&&n.textContent===this.textContent)); }
  getRootNode(){ var n=this; while(n.parentNode) n=n.parentNode; return n; }
  normalize(){}
  compareDocumentPosition(o){
    if(o===this) return 0; if(this.contains(o)) return 20; if(o.contains(this)) return 10;
    var a=[],b=[],n; for(n=this;n;n=n.parentNode) a.unshift(n); for(n=o;n;n=n.parentNode) b.unshift(n);
    if(a[0]!==b[0]) return 1; var i=0; while(a[i]===b[i]) i++;
    for(n=a[i];n;n=n.nextSibling) if(n===b[i]) return 4; return 2;
  }
}
Object.assign(Node,{ELEMENT_NODE:1,TEXT_NODE:3,COMMENT_NODE:8,DOCUMENT_NODE:9,DOCUMENT_FRAGMENT_NODE:11});
Object.assign(Node.prototype,{ELEMENT_NODE:1,TEXT_NODE:3,COMMENT_NODE:8,DOCUMENT_NODE:9,DOCUMENT_FRAGMENT_NODE:11});

/* Scripts that a script adds are loaded and run */
function inserted(n){
  if(!(n instanceof Element)||!n.isConnected) return;
  if(n.tagName==='SCRIPT') runScript(n);
  else if(n.tagName==='LINK') setTimeout(function(){ dispatch(n,new Event('load')); },0);
}
function runScript(s){
  if(s.__ran) return; s.__ran=true;
  var type=(s.getAttribute('type')||'').toLowerCase();
  var src=s.getAttribute('src');
  if(type==='module'){ setTimeout(function(){ if(src) dispatch(s,new Event(g.__module(abs(src),null)?'load':'error')); else g.__module(doc.baseURI,s.textContent); },0); return; }
  if(type&&type.indexOf('javascript')<0&&type.indexOf('ecmascript')<0) return;
  if(!src){ try{ (0,eval)(s.textContent); }catch(e){ report(e); } return; }
  setTimeout(function(){
    var r=null; try{ r=__qjs_http_sync('GET',src,'',''); }catch(e){}
    if(r&&r.ok){ doc.currentScript=s; try{ (0,eval)(r.body); }catch(e){ report(e); } doc.currentScript=null; dispatch(s,new Event('load')); }
    else dispatch(s,new Event('error'));
  },0);
}

function list(a){ a.item=function(i){ return this[i]||null; }; a.namedItem=function(n){ return this.find(function(e){ return e.id===n||e.name===n; })||null; }; Object.defineProperty(a,'item',{enumerable:false}); Object.defineProperty(a,'namedItem',{enumerable:false}); return a; }
/* list.user is the element whose name or id is "user"; several with one name are a list again */
function withNames(a){
  a.forEach(function(e){ [e.getAttribute('name'),e.id].forEach(function(k){
    if(k&&!(k in a)) Object.defineProperty(a,k,{configurable:true,get:function(){ var m=a.filter(function(x){ return x.getAttribute('name')===k||x.id===k; }); return m.length>1?list(m):m[0]; }});
  }); });
  return a;
}
function many(s){ return list(s?s.split(',').map(function(h){ return W(+h); }):[]); }
function esc(s){ return String(s).replace(/([^\w\u0080-\uffff-])/g,'\\$1'); }

var Parent={
  get children(){ return list(Array.from(this.childNodes).filter(function(n){ return n.nodeType===1; })); },
  get childElementCount(){ return this.children.length; },
  get firstElementChild(){ return this.children[0]||null; },
  get lastElementChild(){ var c=this.children; return c[c.length-1]||null; },
  querySelector(s){ return W(D(23,this.__h,0,String(s))); },
  querySelectorAll(s){ return many(D(24,this.__h,0,String(s))); },
  getElementsByTagName(t){ return many(D(24,this.__h,0,String(t).toLowerCase())); },
  getElementsByClassName(c){ return many(D(24,this.__h,0,String(c).trim().split(/\s+/).map(function(x){ return '.'+esc(x); }).join(''))); },
  append(){ for(var x of arguments) this.appendChild(asNode(x)); },
  prepend(){ var f=this.firstChild; for(var x of arguments) this.insertBefore(asNode(x),f); },
  replaceChildren(){ this.textContent=''; this.append.apply(this,arguments); }
};
var Child={
  remove(){ var p=this.parentNode; if(p) p.removeChild(this); },
  before(){ var p=this.parentNode; for(var x of arguments) p.insertBefore(asNode(x),this); },
  after(){ var p=this.parentNode, n=this.nextSibling; for(var x of arguments) p.insertBefore(asNode(x),n); },
  replaceWith(){ this.before.apply(this,arguments); this.remove(); },
  get nextElementSibling(){ var n=this.nextSibling; while(n&&n.nodeType!==1) n=n.nextSibling; return n; },
  get previousElementSibling(){ var n=this.previousSibling; while(n&&n.nodeType!==1) n=n.previousSibling; return n; }
};
function mix(C,o){ Object.defineProperties(C.prototype,Object.getOwnPropertyDescriptors(o)); }

class CharacterData extends Node{
  get data(){ return D(21,this.__h); } set data(v){ D(22,this.__h,0,String(v)); changed(this,'characterData'); }
  get nodeValue(){ return this.data; } set nodeValue(v){ this.data=v==null?'':v; }
  get textContent(){ return this.data; } set textContent(v){ this.data=v==null?'':v; }
  get length(){ return this.data.length; }
  appendData(s){ this.data+=s; }
}
class Text extends CharacterData{ get nodeName(){ return '#text'; } get wholeText(){ return this.data; }
  splitText(i){ var d=this.data, t=doc.createTextNode(d.slice(i)); this.data=d.slice(0,i); if(this.parentNode) this.parentNode.insertBefore(t,this.nextSibling); return t; } }
class Comment extends CharacterData{ get nodeName(){ return '#comment'; } }
class DocumentFragment extends Node{ get nodeName(){ return '#document-fragment'; } getElementById(id){ return this.querySelector('#'+esc(id)); } }
mix(DocumentFragment,Parent); mix(CharacterData,Child);

/* ---- style, classList, dataset */
function kebab(s){ return s.indexOf('--')===0?s:s.replace(/^(webkit|moz|ms)(?=[A-Z])/,'-$1').replace(/[A-Z]/g,function(c){ return '-'+c.toLowerCase(); }); }
function readStyle(el){
  var t=el.getAttribute('style')||'', o=new Map(), depth=0, from=0, q='';
  for(var i=0;i<=t.length;i++){
    var c=t[i];
    if(q){ if(c===q) q=''; continue; }
    if(c==='"'||c==="'") q=c; else if(c==='(') depth++; else if(c===')') depth--;
    if((c===';'&&depth<=0)||i===t.length){ var d=t.slice(from,i), k=d.indexOf(':'); if(k>0) o.set(d.slice(0,k).trim().toLowerCase(),d.slice(k+1).trim()); from=i+1; }
  }
  return o;
}
function writeStyle(el,o){ var s=''; o.forEach(function(v,k){ s+=k+': '+v+'; '; }); s=s.trim(); if(s) el.setAttribute('style',s); else el.removeAttribute('style'); }
function styleOf(el){
  var api={
    setProperty:function(k,v,p){ var o=readStyle(el); if(v===''||v==null) o.delete(k); else o.set(k,String(v)+(p?' !'+p:'')); writeStyle(el,o); },
    removeProperty:function(k){ var o=readStyle(el), v=o.get(k)||''; o.delete(k); writeStyle(el,o); return v; },
    getPropertyValue:function(k){ return (readStyle(el).get(k)||'').replace(/\s*!important$/,''); },
    getPropertyPriority:function(k){ return /!important$/.test(readStyle(el).get(k)||'')?'important':''; },
    item:function(i){ return Array.from(readStyle(el).keys())[i]||''; }
  };
  return new Proxy(api,{
    get:function(t,k){ if(typeof k!=='string') return undefined; if(k in api) return api[k]; if(k==='cssText') return el.getAttribute('style')||''; if(k==='length') return readStyle(el).size; if(k==='cssFloat') k='float'; return api.getPropertyValue(kebab(k)); },
    set:function(t,k,v){ if(k==='cssText') el.setAttribute('style',String(v)); else api.setProperty(kebab(k==='cssFloat'?'float':String(k)),v); return true; },
    has:function(){ return true; }
  });
}
class DOMTokenList{
  constructor(el,a){ Object.defineProperty(this,'e',{value:el}); Object.defineProperty(this,'a',{value:a}); }
  get l(){ return (this.e.getAttribute(this.a)||'').split(/\s+/).filter(Boolean); }
  set l(x){ this.e.setAttribute(this.a,x.join(' ')); }
  get length(){ return this.l.length; } get value(){ return this.e.getAttribute(this.a)||''; } set value(v){ this.e.setAttribute(this.a,v); }
  item(i){ return this.l[i]||null; } contains(c){ return this.l.indexOf(c)>=0; }
  add(){ var l=this.l, n=l.length; for(var c of arguments) if(l.indexOf(c)<0) l.push(String(c)); if(l.length!==n) this.l=l; }
  remove(){ var a=Array.from(arguments), l=this.l, r=l.filter(function(c){ return a.indexOf(c)<0; }); if(r.length!==l.length) this.l=r; }
  toggle(c,f){ var h=this.contains(c); if(f===undefined) f=!h; if(f&&!h) this.add(c); if(!f&&h) this.remove(c); return !!f; }
  replace(a,b){ if(!this.contains(a)) return false; this.l=this.l.map(function(c){ return c===a?b:c; }); return true; }
  forEach(f,t){ this.l.forEach(f,t); } toString(){ return this.value; } supports(){ return true; }
  [Symbol.iterator](){ return this.l[Symbol.iterator](); }
}
function dataset(el){
  function n(k){ return 'data-'+k.replace(/[A-Z]/g,function(c){ return '-'+c.toLowerCase(); }); }
  return new Proxy({},{
    get:function(t,k){ if(typeof k!=='string') return undefined; var v=el.getAttribute(n(k)); return v===null?undefined:v; },
    set:function(t,k,v){ el.setAttribute(n(k),String(v)); return true; },
    has:function(t,k){ return typeof k==='string'&&el.hasAttribute(n(k)); },
    deleteProperty:function(t,k){ el.removeAttribute(n(k)); return true; },
    ownKeys:function(){ return el.getAttributeNames().filter(function(a){ return a.indexOf('data-')===0; }).map(function(a){ return a.slice(5).replace(/-([a-z])/g,function(m,c){ return c.toUpperCase(); }); }); },
    getOwnPropertyDescriptor:function(t,k){ var v=el.getAttribute(n(k)); return v===null?undefined:{value:v,enumerable:true,configurable:true,writable:true}; }
  });
}

/* ---- elements */
class DOMRect{ constructor(x,y,w,h){ this.x=this.left=x; this.y=this.top=y; this.width=w; this.height=h; this.right=x+w; this.bottom=y+h; } toJSON(){ return Object.assign({},this); } }
function box(el){ return D(32,el.__h).split(' ').map(Number); }
var EVENTS='click dblclick mousedown mouseup mouseover mouseout mouseenter mouseleave mousemove keydown keyup keypress input change submit reset focus blur scroll load error touchstart touchend pointerdown pointerup'.split(' ');

class Element extends Node{
  get tagName(){ var t=D(14,this.__h); return this instanceof SVGElement?t:t.toUpperCase(); }
  get localName(){ return D(14,this.__h); }
  get namespaceURI(){ return this instanceof SVGElement?'http://www.w3.org/2000/svg':'http://www.w3.org/1999/xhtml'; }
  getAttribute(n){ var v=D(15,this.__h,0,String(n).toLowerCase()); return typeof v==='string'?v:null; }
  setAttribute(n,v){ n=String(n).toLowerCase(); var was=this.__ce||observers.length?this.getAttribute(n):null; D(16,this.__h,0,n,String(v)); if(n.indexOf('on')===0) this.__inl=null; changed(this,'attributes',{attributeName:n,oldValue:was}); if(this.__ce) attrChanged(this,n,was,String(v)); }
  removeAttribute(n){ n=String(n).toLowerCase(); var was=this.__ce||observers.length?this.getAttribute(n):null; D(17,this.__h,0,n); if(n.indexOf('on')===0) this.__inl=null; changed(this,'attributes',{attributeName:n,oldValue:was}); if(this.__ce&&was!==null) attrChanged(this,n,was,null); }
  hasAttribute(n){ return this.getAttribute(n)!==null; }
  toggleAttribute(n,f){ if(f===undefined) f=!this.hasAttribute(n); if(f) this.setAttribute(n,''); else this.removeAttribute(n); return f; }
  getAttributeNS(s,n){ return this.getAttribute(n); } setAttributeNS(s,n,v){ this.setAttribute(n,v); } removeAttributeNS(s,n){ this.removeAttribute(n); }
  getAttributeNames(){ var s=D(18,this.__h); return s?s.split('\n'):[]; }
  hasAttributes(){ return this.getAttributeNames().length>0; }
  getAttributeNode(n){ var v=this.getAttribute(n); return v===null?null:{name:n,value:v,specified:true}; }
  get attributes(){ var e=this, a=e.getAttributeNames().map(function(n){ return {name:n,localName:n,value:e.getAttribute(n),specified:true}; }); a.getNamedItem=function(n){ return e.getAttributeNode(n); }; return a; }
  get id(){ return this.getAttribute('id')||''; } set id(v){ this.setAttribute('id',v); }
  get className(){ return this.getAttribute('class')||''; } set className(v){ this.setAttribute('class',v); }
  get classList(){ return this.__cl||(Object.defineProperty(this,'__cl',{value:new DOMTokenList(this,'class')}),this.__cl); } set classList(v){ this.className=v; }
  get innerHTML(){ return D(19,this.__h,0); } set innerHTML(v){ D(20,this.__h,0,v==null?'':String(v)); changed(this,'childList'); }
  get outerHTML(){ return D(19,this.__h,1); } set outerHTML(v){ this.insertAdjacentHTML('beforebegin',v); this.remove(); }
  insertAdjacentHTML(w,s){
    var t=doc.createElement(w==='beforebegin'||w==='afterend'?'div':this.localName), f=doc.createDocumentFragment(), n; t.innerHTML=s;
    while((n=t.firstChild)) f.appendChild(n);
    this.insertAdjacentElement(w,f);
  }
  insertAdjacentElement(w,e){ w=w.toLowerCase(); if(w==='beforebegin') this.parentNode.insertBefore(e,this); else if(w==='afterbegin') this.insertBefore(e,this.firstChild); else if(w==='beforeend') this.appendChild(e); else this.parentNode.insertBefore(e,this.nextSibling); return e; }
  insertAdjacentText(w,s){ this.insertAdjacentElement(w,doc.createTextNode(s)); }
  matches(s){ return !!D(25,this.__h,0,String(s)); }
  closest(s){ for(var e=this;e instanceof Element;e=e.parentNode) if(e.matches(s)) return e; return null; }
  getBoundingClientRect(){ var b=box(this); return new DOMRect(b[0],b[1]-(b[5]?0:g.scrollY),b[2],b[3]); }
  getClientRects(){ var r=this.getBoundingClientRect(); return r.width||r.height?[r]:[]; }
  get clientWidth(){ return this.__h===ROOT?g.innerWidth:box(this)[2]; } get clientHeight(){ return this.__h===ROOT?g.innerHeight:box(this)[3]; }
  get scrollWidth(){ return box(this)[2]; } get scrollHeight(){ return box(this)[4]; }
  get clientLeft(){ return 0; } get clientTop(){ return 0; } get scrollLeft(){ return 0; } set scrollLeft(v){}
  get scrollTop(){ return this.__h===ROOT||this.__h===BODY?g.scrollY:D(38,this.__h,-1); }
  set scrollTop(v){ if(this.__h===ROOT||this.__h===BODY) g.scrollTo(0,v); else D(38,this.__h,Math.max(0,v|0)); }
  scrollTo(a,b){ this.scrollTop=typeof a==='object'?(a.top||0):b; } scroll(a,b){ this.scrollTo(a,b); } scrollBy(a,b){ this.scrollTop+=typeof a==='object'?(a.top||0):b; }
  scrollIntoView(o){ var b=box(this); g.scrollTo(0,Math.max(0,o&&o.block==='center'?b[1]-(g.innerHeight-b[3])/2:b[1])); }
  attachShadow(){ return this; } animate(){ return {finished:Promise.resolve(),cancel:NO,play:NO,pause:NO,addEventListener:NO,onfinish:null}; } getAnimations(){ return []; }
  setPointerCapture(){} releasePointerCapture(){} hasPointerCapture(){ return false; } requestFullscreen(){ return Promise.reject(new Error('not supported')); }
}
mix(Element,Parent); mix(Element,Child);

/* onclick="..." in the page and element.onclick = f */
EVENTS.forEach(function(t){
  var k='on'+t;
  Object.defineProperty(Element.prototype,k,{configurable:true,
    get:function(){
      if(this.__on&&k in this.__on) return this.__on[k];
      var s=this.getAttribute(k); if(!s) return null;
      if(!this.__inl) this.__inl={};
      if(!this.__inl[k]) try{ this.__inl[k]=new Function('event',s); }catch(e){ report(e); this.__inl[k]=NO; }
      return this.__inl[k];
    },
    set:function(f){ if(!this.__on) Object.defineProperty(this,'__on',{value:{},enumerable:false}); this.__on[k]=f; }});
});

class HTMLElement extends Element{
  get style(){ return this.__st||(Object.defineProperty(this,'__st',{value:styleOf(this)}),this.__st); } set style(v){ this.setAttribute('style',v); }
  get dataset(){ return this.__ds||(Object.defineProperty(this,'__ds',{value:dataset(this)}),this.__ds); }
  get innerText(){ return this.textContent; } set innerText(v){ this.textContent=v; } get outerText(){ return this.textContent; }
  get offsetWidth(){ return box(this)[2]; } get offsetHeight(){ return box(this)[3]; }
  get offsetParent(){ if(!box(this)[2]&&!box(this)[3]) return null; for(var p=this.parentElement;p;p=p.parentElement) if(p.__h===BODY||getComputedStyle(p).position!=='static') return p; return null; }
  get offsetTop(){ var p=this.offsetParent; return box(this)[1]-(p?box(p)[1]:0); } get offsetLeft(){ var p=this.offsetParent; return box(this)[0]-(p?box(p)[0]:0); }
  get isContentEditable(){ return false; }
  focus(){ if(doc.activeElement===this) return; var p=doc.activeElement; D(35,this.__h,1); if(p&&p!==doc.body) fire(p,'blur'); if(doc.activeElement===this) fire(this,'focus'); }
  blur(){ if(doc.activeElement===this){ D(35,this.__h,0); fire(this,'blur'); } }
  click(){
    if(!dispatch(this,new MouseEvent('click',{bubbles:true,cancelable:true}))) return;
    var a=this.closest('a[href]');
    if(this.type==='checkbox'||this.type==='radio'){ this.checked=this.type==='radio'||!this.checked; fire(this,'input',true); fire(this,'change',true); }
    else if(a) location.href=a.href;
    else if(this.form&&(this.type==='submit')) this.form.requestSubmit();
  }
}
function fire(n,t,b){ var C=t==='focus'||t==='blur'?FocusEvent:Event; dispatch(n,new C(t,{bubbles:!!b})); if(t==='focus') dispatch(n,new FocusEvent('focusin',{bubbles:true})); if(t==='blur') dispatch(n,new FocusEvent('focusout',{bubbles:true})); }

/* attributes that are properties too: s text, b yes or no, n number, u address */
function reflect(C,spec){
  spec.split(' ').forEach(function(x){
    var k=x.slice(2), a=({htmlFor:'for',tabIndex:'tabindex',readOnly:'readonly',maxLength:'maxlength',colSpan:'colspan',rowSpan:'rowspan',ariaLabel:'aria-label',crossOrigin:'crossorigin',srcset:'srcset',noValidate:'novalidate'})[k]||k.toLowerCase(), t=x[0];
    Object.defineProperty(C.prototype,k,{configurable:true,enumerable:true,
      get:function(){ var v=this.getAttribute(a); return t==='b'?v!==null:t==='n'?(v===null?(k==='tabIndex'?-1:0):parseInt(v)||0):t==='u'?(v===null?'':abs(v)):(v||''); },
      set:function(v){ if(t==='b'){ if(v) this.setAttribute(a,''); else this.removeAttribute(a); } else this.setAttribute(a,v); }});
  });
}
function abs(u){ try{ return resolve(u,doc.baseURI); }catch(e){ return u; } }
function resolve(u,base){
  u=String(u).trim(); if(/^[a-z][a-z0-9+.-]*:/i.test(u)) return u;
  var m=/^([a-z][a-z0-9+.-]*:)(\/\/[^\/?#]*)?([^?#]*)(\?[^#]*)?/i.exec(base); if(!m) return u;
  if(u.slice(0,2)==='//') return m[1]+u;
  if(!u) return m[0]; if(u[0]==='#') return m[0]+u; if(u[0]==='?') return m[1]+(m[2]||'')+m[3]+u;
  var tail='', q=u.search(/[?#]/); if(q>=0){ tail=u.slice(q); u=u.slice(0,q); }
  var p=(u[0]==='/'?u:m[3].replace(/[^\/]*$/,'')+u).split('/'), o=[];
  p.forEach(function(s,i){ if(s==='..'){ if(o.length>1) o.pop(); if(i===p.length-1) o.push(''); } else if(s==='.'){ if(i===p.length-1) o.push(''); } else o.push(s); });
  p=o.join('/'); return m[1]+(m[2]||'')+(p[0]==='/'?'':'/')+p+tail;
}
reflect(HTMLElement,'s:title s:lang s:dir b:hidden n:tabIndex b:draggable s:role s:ariaLabel');

class HTMLAnchorElement extends HTMLElement{ toString(){ return this.href; } }
reflect(HTMLAnchorElement,'u:href s:target s:rel s:download s:type');
['protocol','host','hostname','port','pathname','search','hash','origin'].forEach(function(k){ Object.defineProperty(HTMLAnchorElement.prototype,k,{configurable:true,get:function(){ return parts(this.href)[k]; }}); });
class Control extends HTMLElement{
  get form(){ return this.closest('form'); }
  get value(){ return D(26,this.__h); } set value(v){ D(27,this.__h,0,v==null?'':String(v)); }
  get defaultValue(){ return this.getAttribute('value')||''; } set defaultValue(v){ this.setAttribute('value',v); }
  get labels(){ return this.id?doc.querySelectorAll('label[for="'+this.id+'"]'):list([]); }
  get validity(){ return {valid:this.checkValidity()}; } get validationMessage(){ return ''; } get willValidate(){ return true; }
  checkValidity(){ return !(this.required&&!this.value); } reportValidity(){ return this.checkValidity(); } setCustomValidity(){}
  select(){} setSelectionRange(){} get selectionStart(){ return this.value.length; } set selectionStart(v){} get selectionEnd(){ return this.value.length; } set selectionEnd(v){}
}
reflect(Control,'s:name b:disabled b:required b:readOnly s:placeholder b:autofocus s:autocomplete n:maxLength');
class HTMLInputElement extends Control{
  get value(){ return D(26,this.__h); } set value(v){ D(27,this.__h,0,v==null?'':String(v)); }
  get checked(){ return !!D(28,this.__h); } set checked(v){ D(29,this.__h,v?1:0); }
  get defaultChecked(){ return this.hasAttribute('checked'); } set defaultChecked(v){ this.toggleAttribute('checked',!!v); }
  get type(){ return (this.getAttribute('type')||'text').toLowerCase(); } set type(v){ this.setAttribute('type',v); }
  get valueAsNumber(){ return parseFloat(this.value); } get files(){ return null; }
}
reflect(HTMLInputElement,'s:min s:max s:step s:pattern u:src s:alt b:multiple s:accept n:size');
class HTMLTextAreaElement extends Control{ get value(){ return D(26,this.__h); } set value(v){ D(27,this.__h,0,v==null?'':String(v)); } get type(){ return 'textarea'; } }
reflect(HTMLTextAreaElement,'n:rows n:cols');
class HTMLSelectElement extends Control{
  get value(){ return D(26,this.__h); } set value(v){ D(27,this.__h,0,v==null?'':String(v)); }
  get options(){ var s=this, o=this.querySelectorAll('option'); o.add=function(x){ s.appendChild(x); }; Object.defineProperty(o,'selectedIndex',{get:function(){ return s.selectedIndex; }}); return o; }
  get selectedIndex(){ return D(30,this.__h); } set selectedIndex(v){ D(31,this.__h,v|0); }
  get selectedOptions(){ var o=this.options[this.selectedIndex]; return o?[o]:[]; } get length(){ return this.options.length; }
  get type(){ return 'select-one'; } add(o,b){ this.insertBefore(o,b||null); }
}
reflect(HTMLSelectElement,'b:multiple');
class HTMLOptionElement extends HTMLElement{
  get value(){ var v=this.getAttribute('value'); return v===null?this.text:v; } set value(v){ this.setAttribute('value',v); }
  get text(){ return this.textContent.trim(); } set text(v){ this.textContent=v; }
  get index(){ var s=this.closest('select'); return s?s.options.indexOf(this):0; }
  get selected(){ var s=this.closest('select'); return !!s&&s.selectedIndex===this.index; } set selected(v){ var s=this.closest('select'); if(v&&s) s.selectedIndex=this.index; else this.toggleAttribute('selected',!!v); }
}
reflect(HTMLOptionElement,'b:disabled s:label');
class HTMLButtonElement extends Control{ get type(){ return (this.getAttribute('type')||'submit').toLowerCase(); } set type(v){ this.setAttribute('type',v); } get value(){ return this.getAttribute('value')||''; } set value(v){ this.setAttribute('value',v); } }
class HTMLFormElement extends HTMLElement{
  __all(){ return this.querySelectorAll('input,select,textarea,button'); } get elements(){ return withNames(this.__all()); } get length(){ return this.__all().length; }
  submit(){ D(40,this.__h); } requestSubmit(){ if(dispatch(W(this.__h),new Event('submit',{bubbles:true,cancelable:true}))) D(40,this.__h); }
  reset(){ if(!dispatch(this,new Event('reset',{bubbles:true,cancelable:true}))) return; this.__all().forEach(function(e){ if(e.type==='checkbox'||e.type==='radio') e.checked=e.defaultChecked; else if(e instanceof HTMLInputElement&&e.type!=='submit'&&e.type!=='button'&&e.type!=='hidden') e.value=e.defaultValue; else if(e instanceof HTMLTextAreaElement) e.value=e.textContent; }); }
  checkValidity(){ return this.__all().every(function(e){ return e.checkValidity(); }); } reportValidity(){ return this.checkValidity(); }
}
reflect(HTMLFormElement,'u:action s:method s:target s:name s:enctype b:noValidate');
class HTMLImageElement extends HTMLElement{ get complete(){ return true; } get naturalWidth(){ return box(this)[2]; } get naturalHeight(){ return box(this)[3]; } get width(){ return parseInt(this.getAttribute('width'))||box(this)[2]; } set width(v){ this.setAttribute('width',v); } get height(){ return parseInt(this.getAttribute('height'))||box(this)[3]; } set height(v){ this.setAttribute('height',v); }
  get src(){ var v=this.getAttribute('src'); return v===null?'':abs(v); } set src(v){ this.setAttribute('src',v); var s=this; setTimeout(function(){ dispatch(s,new Event('load')); },0); } get currentSrc(){ return this.src; } decode(){ return Promise.resolve(); } }
reflect(HTMLImageElement,'s:alt s:srcset s:sizes s:loading s:crossOrigin');
class HTMLScriptElement extends HTMLElement{ get text(){ return this.textContent; } set text(v){ this.textContent=v; } }
reflect(HTMLScriptElement,'u:src s:type b:async b:defer s:crossOrigin');
class HTMLLinkElement extends HTMLElement{ get relList(){ return new DOMTokenList(this,'rel'); } get sheet(){ return null; } }
reflect(HTMLLinkElement,'u:href s:rel s:type s:media s:as b:disabled');
class HTMLStyleElement extends HTMLElement{ get sheet(){ var e=this; return {cssRules:[],ownerNode:e,insertRule:function(r){ e.textContent+='\n'+r; return 0; },deleteRule:NO}; } }
class HTMLCanvasElement extends HTMLElement{ get width(){ return parseInt(this.getAttribute('width'))||300; } set width(v){ this.setAttribute('width',v|0); } get height(){ return parseInt(this.getAttribute('height'))||150; } set height(v){ this.setAttribute('height',v|0); }
  getContext(t){ if(t!=='2d') return null; return this.__cx||(this.__cx=g.__canvas(this.__h,this)); } toDataURL(){ return 'data:,'; } }
class HTMLTemplateElement extends HTMLElement{ get content(){ if(!this.__ct){ var t=doc.createElement('div'), n; this.__ct=doc.createDocumentFragment(); t.innerHTML=this.innerHTML; while((n=t.firstChild)) this.__ct.appendChild(n); } return this.__ct; } }
class HTMLMediaElement extends HTMLElement{ play(){ return Promise.reject(new DOMException('not supported','NotSupportedError')); } pause(){} load(){} canPlayType(){ return ''; } get paused(){ return true; } get duration(){ return NaN; } }
reflect(HTMLMediaElement,'u:src b:autoplay b:loop b:muted b:controls s:preload s:poster');
class HTMLVideoElement extends HTMLMediaElement{} class HTMLAudioElement extends HTMLMediaElement{}
class HTMLIFrameElement extends HTMLElement{ get contentWindow(){ return null; } get contentDocument(){ return null; } } reflect(HTMLIFrameElement,'u:src s:name s:width s:height');
class HTMLLabelElement extends HTMLElement{ get control(){ return this.htmlFor?doc.getElementById(this.htmlFor):this.querySelector('input,select,textarea'); } } reflect(HTMLLabelElement,'s:htmlFor');
class HTMLDetailsElement extends HTMLElement{} reflect(HTMLDetailsElement,'b:open');
class HTMLDialogElement extends HTMLElement{ show(){ this.open=true; } showModal(){ this.open=true; } close(){ if(this.open){ this.open=false; fire(this,'close'); } } } reflect(HTMLDialogElement,'b:open');
class HTMLMetaElement extends HTMLElement{} reflect(HTMLMetaElement,'s:content s:name');
class HTMLTableCellElement extends HTMLElement{ get cellIndex(){ return Array.from(this.parentNode.children).indexOf(this); } } reflect(HTMLTableCellElement,'n:colSpan n:rowSpan');
class HTMLTableElement extends HTMLElement{ get rows(){ return this.querySelectorAll('tr'); } get tBodies(){ return this.querySelectorAll('tbody'); } insertRow(i){ var r=doc.createElement('tr'), b=this.tBodies[0]||this, k=b.querySelectorAll('tr'); b.insertBefore(r,i>=0&&k[i]||null); return r; } deleteRow(i){ var r=this.rows; r[i<0?r.length-1:i].remove(); } }
class HTMLTableRowElement extends HTMLElement{ get cells(){ return this.children; } get rowIndex(){ var t=this.closest('table'); return t?t.rows.indexOf(this):-1; } insertCell(i){ var c=doc.createElement('td'); this.insertBefore(c,i>=0&&this.children[i]||null); return c; } }
class SVGElement extends Element{ get style(){ return this.__st||(Object.defineProperty(this,'__st',{value:styleOf(this)}),this.__st); } get dataset(){ return dataset(this); } focus(){} blur(){} }
class HTMLDivElement extends HTMLElement{} class HTMLSpanElement extends HTMLElement{} class HTMLBodyElement extends HTMLElement{} class HTMLHeadElement extends HTMLElement{} class HTMLHtmlElement extends HTMLElement{}
var TAGS={a:HTMLAnchorElement,input:HTMLInputElement,textarea:HTMLTextAreaElement,select:HTMLSelectElement,option:HTMLOptionElement,button:HTMLButtonElement,form:HTMLFormElement,img:HTMLImageElement,script:HTMLScriptElement,link:HTMLLinkElement,style:HTMLStyleElement,canvas:HTMLCanvasElement,template:HTMLTemplateElement,video:HTMLVideoElement,audio:HTMLAudioElement,iframe:HTMLIFrameElement,label:HTMLLabelElement,details:HTMLDetailsElement,dialog:HTMLDialogElement,meta:HTMLMetaElement,td:HTMLTableCellElement,th:HTMLTableCellElement,table:HTMLTableElement,tr:HTMLTableRowElement,div:HTMLDivElement,span:HTMLSpanElement,body:HTMLBodyElement,head:HTMLHeadElement,html:HTMLHtmlElement};
['path','g','circle','rect','line','polyline','polygon','ellipse','defs','use','symbol','lineargradient','radialgradient','stop','clippath'].forEach(function(t){ TAGS[t]=SVGElement; });

/* ---- document */
class DOMException extends Error{ constructor(m,n){ super(m); this.name=n||'Error'; } }
var ROOT=D(1), BODY=D(2), HEAD=D(3);
class Document extends Node{
  constructor(){ super(KEY,ROOT); this.readyState='loading'; this.currentScript=null; this.hidden=false; this.visibilityState='visible'; this.compatMode='CSS1Compat'; this.characterSet=this.charset='UTF-8'; this.contentType='text/html'; this.designMode='off'; this.referrer=D(53,ROOT)||''; this.fonts={ready:Promise.resolve(),load:function(){ return Promise.resolve([]); },check:function(){ return true; },addEventListener:NO,forEach:NO}; this.implementation={createHTMLDocument:function(){ var d=doc.createElement('div'); return {body:d,documentElement:d,createElement:doc.createElement.bind(doc)}; },hasFeature:function(){ return true; }}; }
  get nodeType(){ return 9; } get nodeName(){ return '#document'; } get parentNode(){ return null; } get ownerDocument(){ return null; } get isConnected(){ return true; }
  get documentElement(){ return W(ROOT); } get body(){ return W(BODY); } get head(){ return W(HEAD); } get scrollingElement(){ return W(ROOT); }
  get firstChild(){ return W(ROOT); } get lastChild(){ return W(ROOT); } get childNodes(){ return list([W(ROOT)]); } get textContent(){ return null; }
  get defaultView(){ return g; } get location(){ return g.location; } set location(v){ g.location.href=v; } get URL(){ return g.location.href; } get documentURI(){ return this.URL; }
  get baseURI(){ var b=this.querySelector('base[href]'); return b?resolve(b.getAttribute('href'),g.location.href):g.location.href; }
  get domain(){ return g.location.hostname; } get title(){ return old.title; } set title(v){ old.title=String(v); } get cookie(){ return old.cookie; } set cookie(v){ old.cookie=String(v); }
  get activeElement(){ return W(D(41,ROOT))||this.body; } hasFocus(){ return true; }
  get forms(){ return withNames(this.querySelectorAll('form')); } get images(){ return this.querySelectorAll('img'); } get links(){ return this.querySelectorAll('a[href]'); } get scripts(){ return this.querySelectorAll('script'); } get styleSheets(){ return []; } get all(){ return this.querySelectorAll('*'); }
  getElementById(id){ return id==null||id===''?null:W(D(34,ROOT,0,String(id))); }
  getElementsByName(n){ return this.querySelectorAll('[name="'+n+'"]'); }
  querySelector(s){ var r=W(ROOT); return r.matches(s)?r:r.querySelector(s); }
  querySelectorAll(s){ var r=W(ROOT), a=r.querySelectorAll(s); if(r.matches(s)) a.unshift(r); return a; }
  getElementsByTagName(t){ return this.querySelectorAll(String(t).toLowerCase()); }
  getElementsByClassName(c){ return W(ROOT).getElementsByClassName(c); }
  get childElementCount(){ return 1; } get firstElementChild(){ return W(ROOT); } get lastElementChild(){ return W(ROOT); }
  append(){ throw new DOMException('Only one element on document allowed.','HierarchyRequestError'); }
  createElement(t){ return W(D(4,0,0,String(t).toLowerCase())); }
  createElementNS(ns,t){ return this.createElement(t); }
  createTextNode(s){ return W(D(5,0,0,String(s))); }
  createComment(s){ var c=W(D(4,0,0,'#comment')); c.data=String(s==null?'':s); return c; }
  createDocumentFragment(){ return W(D(4,0,0,'#fragment')); }
  createEvent(){ return new CustomEvent(''); }
  createRange(){ return {setStart:NO,setEnd:NO,selectNode:NO,selectNodeContents:NO,collapse:NO,getBoundingClientRect:function(){ return new DOMRect(0,0,0,0); },getClientRects:function(){ return []; },createContextualFragment:function(h){ var t=doc.createElement('template'); t.innerHTML=h; return t.content; }}; }
  createTreeWalker(r,w){ var a=[], i=0; (function f(n){ a.push(n); for(var c=n.firstChild;c;c=c.nextSibling) f(c); })(r); w=w===undefined?-1:w; var ok=function(n){ return !!(w&(1<<(n.nodeType-1))); }; return {root:r,currentNode:r,nextNode:function(){ while(++i<a.length) if(ok(a[i])) return this.currentNode=a[i]; return null; }}; }
  importNode(n,d){ return n.cloneNode(d); } adoptNode(n){ return n; }
  write(){ var s=Array.from(arguments).join(''); if(this.readyState==='loading') this.body.insertAdjacentHTML('beforeend',s); } writeln(s){ this.write(s+'\n'); } open(){ return this; } close(){}
  getSelection(){ return g.getSelection(); } execCommand(){ return false; } elementFromPoint(){ return null; } exitFullscreen(){ return Promise.resolve(); }
}
Object.defineProperty(Document.prototype,'children',{get:function(){ return list([W(ROOT)]); }});
var doc=new Document();

/* ---- window */
function parts(u){
  var m=/^([a-z][a-z0-9+.-]*:)?(?:\/\/(?:[^\/?#@]*@)?([^\/?#:]*)(?::(\d+))?)?([^?#]*)(\?[^#]*)?(#.*)?$/i.exec(u)||[]; var host=(m[2]||'')+(m[3]?':'+m[3]:'');
  return {protocol:m[1]||'',hostname:m[2]||'',port:m[3]||'',host:host,pathname:m[4]||'/',search:m[5]&&m[5]!=='?'?m[5]:'',hash:m[6]&&m[6]!=='#'?m[6]:'',origin:m[2]?(m[1]||'')+'//'+host:'null'};
}
['protocol','host','hostname','port','pathname','search','hash','origin'].forEach(function(k){
  Object.defineProperty(g.location,k,{configurable:true,enumerable:true,get:function(){ return parts(this.href)[k]; },set:function(v){ if(k==='hash') this.href='#'+String(v).replace(/^#/,''); else if(k==='search') this.href=parts(this.href).pathname+(v&&v[0]!=='?'?'?':'')+v; else if(k==='pathname') this.href=v; }});
});
g.location.toString=function(){ return this.href; };
class URLx{ constructor(u,b){ this.__u=b!==undefined?resolve(u,String(b)):String(u); if(!/^[a-z][a-z0-9+.-]*:/i.test(this.__u)) throw new TypeError('Invalid URL: '+u); this.__p=parts(this.__u); this.searchParams=new URLSearchParams(this.__p.search); }
  get href(){ var q=this.searchParams.toString(); return this.__p.protocol+(this.__p.host||/^file:/.test(this.__p.protocol)?'//':'')+this.__p.host+this.__p.pathname+(q?'?'+q:'')+this.__p.hash; }
  toString(){ return this.href; } toJSON(){ return this.href; }
  static createObjectURL(){ return 'blob:null'; } static revokeObjectURL(){} static canParse(u,b){ try{ new URLx(u,b); return true; }catch(e){ return false; } } }
['protocol','host','hostname','port','pathname','hash','origin'].forEach(function(k){ Object.defineProperty(URLx.prototype,k,{get:function(){ return this.__p[k]; },set:function(v){ this.__p[k]=k==='hash'&&v&&v[0]!=='#'?'#'+v:String(v); }}); });
Object.defineProperty(URLx.prototype,'search',{get:function(){ var q=this.searchParams.toString(); return q?'?'+q:''; },set:function(v){ this.searchParams=new URLSearchParams(v); }});
var USP=g.URLSearchParams.prototype;
USP.getAll=function(k){ return this._pairs.filter(function(p){ return p[0]===k; }).map(function(p){ return p[1]; }); };
USP.forEach=function(f){ var s=this; this._pairs.slice().forEach(function(p){ f(p[1],p[0],s); }); };
USP.entries=USP[Symbol.iterator]=function(){ return this._pairs.map(function(p){ return p.slice(); })[Symbol.iterator](); };
USP.keys=function(){ return this._pairs.map(function(p){ return p[0]; })[Symbol.iterator](); }; USP.values=function(){ return this._pairs.map(function(p){ return p[1]; })[Symbol.iterator](); };

class FormData{ constructor(f){ this.p=[]; if(f) for(var e of f.elements) if(e.name&&!e.disabled&&!(/^(submit|button|reset|file)$/.test(e.type))&&!((e.type==='checkbox'||e.type==='radio')&&!e.checked)) this.p.push([e.name,e.value]); }
  append(k,v){ this.p.push([String(k),String(v)]); } set(k,v){ this.delete(k); this.append(k,v); } get(k){ var x=this.p.find(function(p){ return p[0]===k; }); return x?x[1]:null; } getAll(k){ return this.p.filter(function(p){ return p[0]===k; }).map(function(p){ return p[1]; }); } has(k){ return this.get(k)!==null; } delete(k){ this.p=this.p.filter(function(p){ return p[0]!==k; }); }
  forEach(f){ this.p.forEach(function(p){ f(p[1],p[0]); }); } entries(){ return this.p[Symbol.iterator](); } keys(){ return this.p.map(function(p){ return p[0]; })[Symbol.iterator](); } [Symbol.iterator](){ return this.entries(); }
  toString(){ return this.p.map(function(p){ return encodeURIComponent(p[0])+'='+encodeURIComponent(p[1]); }).join('&'); } }
class MutationObserver{ constructor(cb){ this.cb=cb; this.targets=[]; this.queue=[]; } observe(n,o){ o=o||{}; if(o.attributeFilter||o.attributeOldValue) o.attributes=true; this.targets.push({n:n,o:o}); if(observers.indexOf(this)<0) observers.push(this); } disconnect(){ this.targets=[]; this.queue=[]; observers=observers.filter(function(x){ return x!==this; },this); } takeRecords(){ var q=this.queue; this.queue=[]; return q; } }
/* ---- requests of scripts */
function headerList(h){ var l=[]; if(!h) return l; if(h instanceof Headers) h.forEach(function(v,k){ l.push([k,v]); }); else if(Array.isArray(h)) h.forEach(function(p){ l.push([p[0],p[1]]); }); else for(var k in h) l.push([k,h[k]]); return l; }
function request(m,u,b,h,cred){
  var l=headerList(h), type=l.some(function(p){ return String(p[0]).toLowerCase()==='content-type'; }), body='';
  if(b!==undefined&&b!==null){
    if(!type&&(b instanceof FormData||b instanceof g.URLSearchParams)) l.push(['Content-Type','application/x-www-form-urlencoded;charset=UTF-8']);
    body=b instanceof ArrayBuffer||ArrayBuffer.isView(b)?new TextDecoder().decode(b):String(b);
  }
  var s='\u0001cred='+cred+'\r\n'; l.forEach(function(p){ s+=String(p[0]).trim()+': '+String(p[1]).replace(/[\r\n]+/g,' ').trim()+'\r\n'; });
  var r=http(String(m).toUpperCase(),abs(u),s,body), f=[]; (r.headers||'').split(/\r?\n/).forEach(function(x){ var c=x.indexOf(':'); if(c>0) f.push([x.slice(0,c).trim().toLowerCase(),x.slice(c+1).trim()]); });
  return {status:r.status,body:r.body||'',headers:f};
}
class Headers{ constructor(i){ this.m=new Map(); headerList(i).forEach(function(p){ this.append(p[0],p[1]); },this); }
  append(k,v){ k=String(k).toLowerCase(); this.m.set(k,this.m.has(k)?this.m.get(k)+', '+v:String(v)); } set(k,v){ this.m.set(String(k).toLowerCase(),String(v)); } get(k){ k=String(k).toLowerCase(); return this.m.has(k)?this.m.get(k):null; } has(k){ return this.m.has(String(k).toLowerCase()); } delete(k){ this.m.delete(String(k).toLowerCase()); }
  forEach(f,t){ var s=this; this.m.forEach(function(v,k){ f.call(t,v,k,s); }); } entries(){ return this.m.entries(); } keys(){ return this.m.keys(); } values(){ return this.m.values(); } [Symbol.iterator](){ return this.m.entries(); } }
class Response{ constructor(b,o){ o=o||{}; this._b=b===undefined||b===null?'':String(b); this.status=o.status===undefined?200:o.status; this.statusText=o.statusText||''; this.headers=new Headers(o.headers); this.ok=this.status>=200&&this.status<300; this.url=''; this.type='basic'; this.redirected=false; this.bodyUsed=false; }
  text(){ this.bodyUsed=true; return Promise.resolve(this._b); } json(){ var b=this._b; return new Promise(function(r){ r(JSON.parse(b)); }); } arrayBuffer(){ return Promise.resolve(new TextEncoder().encode(this._b).buffer); } clone(){ var r=new Response(this._b,this); r.url=this.url; return r; } }
class Request{ constructor(u,o){ o=o||{}; var q=u instanceof Request?u:null; this.url=q?q.url:abs(u); this.method=(o.method||q&&q.method||'GET').toUpperCase(); this.headers=new Headers(o.headers||q&&q.headers); this.body=o.body!==undefined?o.body:q?q.body:null; this.credentials=o.credentials||q&&q.credentials||'same-origin'; this.signal=o.signal||q&&q.signal||null; } }
function fetch(u,o){
  return new Promise(function(ok,no){
    var q=new Request(u,o), gone=function(){ no(q.signal.reason||new DOMException('aborted','AbortError')); };
    if(q.signal&&q.signal.aborted) return gone();
    if(q.signal) q.signal.addEventListener('abort',gone);
    st(function(){ if(q.signal&&q.signal.aborted) return; var r; try{ r=request(q.method,q.url,q.body,q.headers,q.credentials); }catch(e){ return no(e); }
      if(!r.status) return no(new TypeError('Failed to fetch')); var a=new Response(r.body,{status:r.status,headers:r.headers}); a.url=q.url; ok(a); },0);
  });
}
class XMLHttpRequest extends EventTarget{
  constructor(){ super(); this.readyState=0; this.status=0; this.statusText=''; this.responseText=''; this.response=''; this.responseType=''; this.responseURL=''; this.responseXML=null; this.timeout=0; this.withCredentials=false; this.upload=new EventTarget(); this.h=[]; this.f=[]; this.n=0; }
  open(m,u,a){ this.m=m; this.u=u; this.a=a!==false; this.h=[]; this.f=[]; this.n++; this.status=0; this.responseText=this.response=''; this.go(1); }
  setRequestHeader(k,v){ this.h.push([k,v]); } overrideMimeType(){}
  getAllResponseHeaders(){ return this.f.map(function(p){ return p[0]+': '+p[1]+'\r\n'; }).join(''); }
  getResponseHeader(k){ k=String(k).toLowerCase(); var v=this.f.filter(function(p){ return p[0]===k; }).map(function(p){ return p[1]; }); return v.length?v.join(', '):null; }
  go(s){ this.readyState=s; this.say('readystatechange'); }
  say(t){ dispatch(this,new Event(t)); }
  abort(){ this.n++; if(this.readyState>0&&this.readyState<4){ this.readyState=4; this.say('abort'); this.say('loadend'); } this.readyState=0; }
  send(b){ var x=this, n=x.n, run=function(){
      if(n!==x.n) return; var r=request(x.m,x.u,b,x.h,x.withCredentials?'include':'same-origin'); if(n!==x.n) return;
      x.status=r.status; x.statusText=r.status===200?'OK':''; x.f=r.headers; x.responseURL=r.status?abs(x.u):'';
      if(r.status){ x.go(2); x.go(3); }
      x.responseText=r.body; x.response=r.body; if(x.responseType==='json') try{ x.response=JSON.parse(r.body); }catch(e){ x.response=null; } if(x.responseType==='arraybuffer') x.response=new TextEncoder().encode(r.body).buffer;
      x.go(4); x.say(r.status?'load':'error'); x.say('loadend'); };
    if(x.a){ st(run,0); } else run(); }
}
['readystatechange','load','error','loadend','abort','timeout','progress','loadstart'].forEach(function(t){ var f='on'+t, k='_'+f; Object.defineProperty(XMLHttpRequest.prototype,f,{configurable:true,get:function(){ return this[k]||null; },set:function(v){ if(this[k]) this.removeEventListener(t,this[k]); this[k]=typeof v==='function'?v:null; if(this[k]) this.addEventListener(t,this[k]); }}); });
[['UNSENT',0],['OPENED',1],['HEADERS_RECEIVED',2],['LOADING',3],['DONE',4]].forEach(function(p){ XMLHttpRequest[p[0]]=XMLHttpRequest.prototype[p[0]]=p[1]; });
var watchers=[];
class IntersectionObserver{
  constructor(cb,o){ this.cb=cb; this.t=new Map(); this.root=null; this.m=parseInt(o&&o.rootMargin)||0; this.thresholds=[0]; }
  observe(n){ this.t.set(n,null); if(watchers.indexOf(this)<0) watchers.push(this); setTimeout(look,30); }
  unobserve(n){ this.t.delete(n); } disconnect(){ this.t.clear(); watchers=watchers.filter(function(x){ return x!==this; },this); } takeRecords(){ return []; }
}
function look(){
  var h=g.innerHeight;
  watchers.slice().forEach(function(o){
    var e=[]; o.t.forEach(function(was,n){
      var r=n.getBoundingClientRect(), on=n.isConnected&&r.bottom>=-o.m&&r.top<=h+o.m&&(r.width>0||r.height>0||r.top>0);
      if(on!==was){ o.t.set(n,on); e.push({target:n,isIntersecting:on,intersectionRatio:on?1:0,boundingClientRect:r,intersectionRect:r,rootBounds:new DOMRect(0,0,g.innerWidth,h),time:performance.now()}); }
    });
    if(e.length) try{ o.cb.call(o,e,o); }catch(x){ report(x); }
  });
}
class ResizeObserver{ constructor(cb){ this.cb=cb; } observe(n){ var s=this; setTimeout(function(){ var r=n.getBoundingClientRect(); try{ s.cb([{target:n,contentRect:r,borderBoxSize:[{inlineSize:r.width,blockSize:r.height}],contentBoxSize:[{inlineSize:r.width,blockSize:r.height}]}],s); }catch(e){ report(e); } },0); } unobserve(){} disconnect(){} }
class DOMParser{ parseFromString(s){ var d=doc.createElement('div'); d.innerHTML=s; return {body:d,documentElement:d,querySelector:d.querySelector.bind(d),querySelectorAll:d.querySelectorAll.bind(d),getElementById:function(i){ return d.querySelector('#'+esc(i)); },getElementsByTagName:d.getElementsByTagName.bind(d)}; } }
class AbortSignal extends EventTarget{ constructor(){ super(); this.aborted=false; this.reason=undefined; } throwIfAborted(){ if(this.aborted) throw this.reason; } }
class AbortController{ constructor(){ this.signal=new AbortSignal(); } abort(r){ if(this.signal.aborted) return; this.signal.aborted=true; this.signal.reason=r||new DOMException('aborted','AbortError'); dispatch(this.signal,new Event('abort')); } }

function getComputedStyle(el){ return new Proxy({},{ get:function(t,k){ if(typeof k!=='string') return undefined; if(k==='getPropertyValue') return function(n){ return D(33,el.__h,0,n)||''; }; var v=D(33,el.__h,0,kebab(k))||''; return k==='transform'&&v&&v!=='none'&&g.DOMMatrix?new DOMMatrix(v).toString():v; } }); }
function matchMedia(q){
  var w=g.innerWidth, h=g.innerHeight, ok=String(q).split(',').some(function(p){
    var not=/^\s*not\s/.test(p), r=(p.match(/\([^)]*\)/g)||[]).every(function(c){
      var m=/\(\s*(min|max)-(width|height)\s*:\s*([\d.]+)(px|r?em)?/.exec(c); if(m){ var v=parseFloat(m[3])*(m[4]&&m[4]!=='px'?16:1), x=m[2]==='width'?w:h; return m[1]==='min'?x>=v:x<=v; }
      if(/orientation/.test(c)) return (w>=h)===/landscape/.test(c); return /hover\s*:\s*hover|pointer\s*:\s*fine|color-scheme\s*:\s*light|motion\s*:\s*no-pref/.test(c); });
    if(/^\s*print/.test(p)) r=false; return not?!r:r; });
  return {matches:ok,media:String(q),addListener:NO,removeListener:NO,addEventListener:NO,removeEventListener:NO,onchange:null};
}
function wrap(f,a){ return a.length&&typeof f==='function'?function(){ f.apply(g,a); }:f; }
var win={
  document:doc,EventTarget,Node,Element,HTMLElement,SVGElement,CharacterData,Text,Comment,DocumentFragment,Document,HTMLDocument:Document,DOMException,DOMRect,DOMTokenList,
  Event,UIEvent,MouseEvent,PointerEvent,KeyboardEvent,InputEvent,FocusEvent,CustomEvent,MessageEvent,
  HTMLAnchorElement,HTMLInputElement,HTMLTextAreaElement,HTMLSelectElement,HTMLOptionElement,HTMLButtonElement,HTMLFormElement,HTMLImageElement,HTMLScriptElement,HTMLLinkElement,HTMLStyleElement,HTMLCanvasElement,HTMLTemplateElement,HTMLMediaElement,HTMLVideoElement,HTMLAudioElement,HTMLIFrameElement,HTMLLabelElement,HTMLDetailsElement,HTMLDialogElement,HTMLMetaElement,HTMLTableCellElement,HTMLTableElement,HTMLTableRowElement,HTMLDivElement,HTMLSpanElement,HTMLBodyElement,HTMLHeadElement,HTMLHtmlElement,
  URL:URLx,FormData,Headers,Response,Request,XMLHttpRequest,fetch,MutationObserver,IntersectionObserver,ResizeObserver,DOMParser,AbortSignal,AbortController,getComputedStyle,matchMedia,
  NodeFilter:{SHOW_ALL:-1,SHOW_ELEMENT:1,SHOW_TEXT:4,SHOW_COMMENT:128},
  Image:function(w,h){ var i=doc.createElement('img'); if(w) i.width=w; if(h) i.height=h; return i; },
  Option:function(t,v){ var o=doc.createElement('option'); if(t!==undefined) o.text=t; if(v!==undefined) o.value=v; return o; },
  customElements:{define:NO,get:function(){ return undefined; },whenDefined:function(){ return new Promise(NO); },upgrade:NO},
  addEventListener:function(t,f,o){ add(g,t,f,o); }, removeEventListener:function(t,f,o){ del(g,t,f,o); }, dispatchEvent:function(e){ return dispatch(g,e); },
  setTimeout:function(f,ms){ return st(wrap(f,Array.prototype.slice.call(arguments,2)),ms||0); }, setInterval:function(f,ms){ return si(wrap(f,Array.prototype.slice.call(arguments,2)),ms||0); },
  requestIdleCallback:function(f){ return st(function(){ f({didTimeout:false,timeRemaining:function(){ return 10; }}); },1); }, cancelIdleCallback:function(i){ g.clearTimeout(i); },
  getSelection:function(){ return {rangeCount:0,isCollapsed:true,toString:function(){ return ''; },removeAllRanges:NO,addRange:NO,getRangeAt:function(){ return doc.createRange(); }}; },
  structuredClone:function(v){ return v===undefined?undefined:JSON.parse(JSON.stringify(v)); }, postMessage:function(d){ st(function(){ dispatch(g,new MessageEvent('message',{data:d,origin:g.location.origin,source:g})); },0); },
  open:function(u){ if(u) g.location.href=u; return null; }, close:NO, focus:NO, blur:NO, print:NO, stop:NO, devicePixelRatio:1, name:'', closed:false, length:0, isSecureContext:true,
  scroll:function(a,b){ g.scrollTo(a,b); }
};
for(var k in win) try{ Object.defineProperty(g,k,{value:win[k],writable:true,configurable:true,enumerable:false}); }catch(e){}
win=null;
g.parent=g.top=g.frames=g;
var s2=g.scrollTo, sb=g.scrollBy;
g.scrollTo=function(a,b){ if(typeof a==='object'&&a) s2(0,(a.top===undefined?g.scrollY:a.top)|0); else s2(0,b|0); };
g.scrollBy=function(a,b){ if(typeof a==='object'&&a) sb(0,(a.top||0)|0); else sb(0,b|0); };
Object.defineProperty(g,'pageYOffset',{get:function(){ return g.scrollY; }}); g.scrollX=g.pageXOffset=0;
Object.defineProperty(g,'outerWidth',{get:function(){ return g.innerWidth; }}); Object.defineProperty(g,'outerHeight',{get:function(){ return g.innerHeight; }});
var ua=D(52,ROOT); if(ua){ g.navigator.userAgent=ua; g.navigator.platform='Win32'; }
Object.assign(g.navigator,{appName:'Netscape',appVersion:g.navigator.userAgent.replace(/^Mozilla\//,''),product:'Gecko',vendor:'',languages:['ko-KR','ko','en'],maxTouchPoints:0,webdriver:false,plugins:[],mimeTypes:[],doNotTrack:null,sendBeacon:function(u,b){ st(function(){ request('POST',u,b,null,'include'); },0); return true; },javaEnabled:function(){ return false; }});
var states={}, hkey=0;
Object.assign(g.history,{length:1,scrollRestoration:'auto'});
Object.defineProperty(g.history,'state',{configurable:true,get:function(){ return hkey in states?states[hkey]:null; }});
function setState(op,s,u){
  var k=D(op,ROOT,0,u===undefined||u===null?'':String(u));
  if(!k) throw new DOMException('A history state with this address cannot be created.','SecurityError');
  hkey=k; states[k]=s===undefined?null:structuredClone(s); if(op===50) g.history.length++;
}
g.history.pushState=function(s,t,u){ setState(50,s,u); };
g.history.replaceState=function(s,t,u){ setState(51,s,u); };

/* ---- called by the browser. node: number, -1 document, -2 window. Returns true if the page prevented the default action */
var KEYS={8:'Backspace',9:'Tab',13:'Enter',27:'Escape',32:' ',37:'ArrowLeft',38:'ArrowUp',39:'ArrowRight',40:'ArrowDown',46:'Delete',35:'End',36:'Home'};
/* Elements with an id are also names, as long as the page does not use the name itself */
function names(){
  doc.querySelectorAll('form[name],img[name],iframe[name]').forEach(function(n){
    var i=n.getAttribute('name'); if(!i) return;
    [doc,g].forEach(function(o){ if(!(i in o)) Object.defineProperty(o,i,{configurable:true,get:function(){ return doc.querySelector(n.nodeName.toLowerCase()+'[name="'+esc(i)+'"]')||undefined; },set:function(v){ Object.defineProperty(o,i,{configurable:true,writable:true,enumerable:true,value:v}); }}); });
  });
  doc.querySelectorAll('[id]').forEach(function(n){
    var i=n.getAttribute('id'); if(!i||i in g) return;
    Object.defineProperty(g,i,{configurable:true,get:function(){ return doc.getElementById(i)||undefined; },set:function(v){ Object.defineProperty(g,i,{configurable:true,enumerable:true,writable:true,value:v}); }});
  });
}
var named=false, touched=-1e9;       /* when the person last clicked or typed */
var over=null;
/*@js_dom2.js*/
g.__fire=function(h,t,x,y,key,ctrl,shift){
  var n=h===-1?doc:h===-2?g:W(h), e;
  if(t==='hover'){
    if(n&&n.nodeType===3) n=n.parentNode;
    if(n===over) return false;
    var o=over; over=n;
    var M=function(k,b,r){ return new MouseEvent(k,{bubbles:b,cancelable:b,clientX:x,clientY:y,relatedTarget:r}); };
    if(o&&o.isConnected){ dispatch(o,M('mouseout',true,n)); for(var p=o;p&&p!==doc;p=p.parentNode) if(!n||!p.contains(n)) dispatch(p,M('mouseleave',false,n)); }
    if(n){ dispatch(n,M('mouseover',true,o)); for(p=n;p&&p!==doc;p=p.parentNode) if(!o||!p.contains(o)) dispatch(p,M('mouseenter',false,o)); }
    return false;
  }
  if(!n) return false;
  if(t==='popstate'){ hkey=x; e=new Event(t); e.state=g.history.state; dispatch(g,e); return false; }
  if(t==='resize'&&resized) resized();
  if(t==='DOMContentLoaded'){ names(); doc.readyState='interactive'; dispatch(doc,new Event('readystatechange')); }
  if(t==='load'&&h===-2){ doc.readyState='complete'; dispatch(doc,new Event('readystatechange')); }
  if(t==='focus'||t==='blur'){ fire(n,t); return false; }
  if(t==='click'||t==='mousedown'||t==='mouseup'){
    var o2={bubbles:true,cancelable:true,clientX:x,clientY:y,pageX:x,pageY:y+g.scrollY,screenX:x,screenY:y,detail:1,ctrlKey:!!ctrl,shiftKey:!!shift,view:g};
    if(t!=='click') dispatch(n,new PointerEvent(t==='mousedown'?'pointerdown':'pointerup',o2));
    e=new (t==='click'?PointerEvent:MouseEvent)(t,o2);
  }
  else if(t==='keydown'||t==='keyup'||t==='keypress'){ var c=KEYS[key]||(key>=32&&key<127?String.fromCharCode(key):''); e=new KeyboardEvent(t,{bubbles:true,cancelable:true,key:c,code:KEYS[key]?c:'',keyCode:c.length===1?c.toUpperCase().charCodeAt(0):key,which:key,ctrlKey:!!ctrl,shiftKey:!!shift}); }
  else if(t==='input') e=new InputEvent(t,{bubbles:true});
  else e=new Event(t,{bubbles:t!=='load'&&t!=='scroll'&&t!=='resize'||h===-1,cancelable:t==='submit'});
  e.isTrusted=true; if(t==='click'||t==='mousedown'||t==='keydown') touched=g.performance.now();
  dispatch(n,e);
  if(t==='scroll'||t==='load'||t==='resize'){ if(watchers.length) look(); }
  return e.defaultPrevented;
};
g.__script=function(h){ if(!named){ named=true; names(); if(started) started(); } doc.currentScript=h?W(h):null; if(h) W(h).__ran=true; };
})(globalThis);
