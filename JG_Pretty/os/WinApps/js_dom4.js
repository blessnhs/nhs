/* js_dom4.js - fourth part of js_dom.js: what makes the document behave as in the big browsers: lists that follow the tree,
 * addresses, documents of their own (DOMParser), errors of scripts, observers, and the small parts of the web platform */
function no(n,c,m,t){ return new DOMException("Failed to execute '"+n+"' on '"+c+"': "+m,t); }
function getter(C,k,f,s){ Object.defineProperty(C.prototype||C,k,{configurable:true,enumerable:true,get:f,set:s}); }

/* ---- lists that follow the tree. A list is worked out again when the tree has changed since */
class NodeList extends Array{ static get [Symbol.species](){ return Array; } get [Symbol.toStringTag](){ return 'NodeList'; } get [Symbol.isConcatSpreadable](){ return false; } item(i){ return this[i]||null; } }
class HTMLCollection{ get [Symbol.toStringTag](){ return 'HTMLCollection'; } item(i){ return this[i]||null; } namedItem(n){ var v=this[n]; return v instanceof Node?v:null; } }
HTMLCollection.prototype[Symbol.iterator]=Array.prototype.values;
class LiveNodeList{ item(i){ return this[i]||null; } }
['forEach','entries','keys','values'].forEach(function(k){ Object.defineProperty(LiveNodeList.prototype,k,{value:Array.prototype[k],writable:true,configurable:true}); }); LiveNodeList.prototype[Symbol.iterator]=Array.prototype.values;
Object.defineProperty(LiveNodeList.prototype,Symbol.toStringTag,{value:'NodeList',configurable:true});
Object.defineProperty(NodeList,Symbol.hasInstance,{value:function(x){ return x instanceof LiveNodeList||(Array.isArray(x)&&Object.getPrototypeOf(x)===NodeList.prototype); }});
class HTMLOptionsCollection extends HTMLCollection{ get [Symbol.toStringTag](){ return 'HTMLOptionsCollection'; } }
class HTMLFormControlsCollection extends HTMLCollection{ get [Symbol.toStringTag](){ return 'HTMLFormControlsCollection'; } }
class RadioNodeList extends NodeList{ get value(){ var c=this.find(function(e){ return e.checked; }); return c?c.value:''; } set value(v){ this.forEach(function(e){ if(e.value===String(v)) e.checked=true; }); } }
list=function(a){ if(!(a instanceof NodeList)) Object.setPrototypeOf(a,NodeList.prototype); return a; };
var LIVE={
  _a:function(t){ if(t.v!==domVer){ t.v=domVer; t.a=t.f(); } return t.a; },
  get:function(t,k,r){ var a=LIVE._a(t); if(k==='length') return a.length; if(typeof k==='string'){ if(k>=0) return a[k]; if(k in t.C.prototype) return t.x&&k in t.x?t.x[k]:Reflect.get(t.C.prototype,k,r); if(t.x&&k in t.x) return t.x[k]; if(t.C!==LiveNodeList) return LIVE._n(t,a,k); return undefined; } return Reflect.get(t.C.prototype,k,r); },
  _n:function(t,a,k){ if(k==='') return undefined; var m=a.filter(function(e){ return e.id===k||e.getAttribute('name')===k; }); return m.length>1&&t.C===HTMLFormControlsCollection?Object.setPrototypeOf(m,RadioNodeList.prototype):m[0]; },
  set:function(t,k,v){ if(t.w) return t.w(k,v); return true; },
  has:function(t,k){ var a=LIVE._a(t); if(k==='length') return true; if(typeof k==='string'&&k>=0) return k<a.length; return k in t.C.prototype||(typeof k==='string'&&t.C!==LiveNodeList&&LIVE._n(t,a,k)!==undefined); },
  ownKeys:function(t){ return Object.keys(LIVE._a(t)); }, getPrototypeOf:function(t){ return t.C.prototype; },
  getOwnPropertyDescriptor:function(t,k){ var a=LIVE._a(t); return typeof k==='string'&&k>=0&&k<a.length?{value:a[k],enumerable:true,configurable:true,writable:false}:undefined; }
};
function live2(C,f,x,w){ var t=function(){}; t={C:C,f:f,x:x,w:w,v:-1,a:null}; return new Proxy(Object.assign(Object.create(null),t),LIVE); }
/* The same object every time, as pages compare them */
function kept(o,k,mk){ var m=o.__lv||(Object.defineProperty(o,'__lv',{value:{},configurable:true}),o.__lv); return m[k]||(m[k]=mk()); }
(function(){
  var kids=Object.getOwnPropertyDescriptor(Node.prototype,'childNodes').get;
  getter(Node,'childNodes',function(){ var e=this; return kept(e,'n',function(){ return live2(LiveNodeList,function(){ return Array.from(kids.call(e)); }); }); });
  rawKids=function(e){ return kids.call(e); };
  var P={
    get children(){ var e=this; return kept(e,'c',function(){ return live2(HTMLCollection,function(){ return kids.call(e).filter(function(n){ return n instanceof Element; }); }); }); },
    get childElementCount(){ return this.children.length; },
    get firstElementChild(){ var n=this.firstChild; while(n&&!(n instanceof Element)) n=n.nextSibling; return n; },
    get lastElementChild(){ var n=this.lastChild; while(n&&!(n instanceof Element)) n=n.previousSibling; return n; },
    querySelector(s){ var r=D(23,this.__h,0,String(s)); if(r<0) throw no('querySelector',tagOf(this),"'"+s+"' is not a valid selector.",'SyntaxError'); return W(r); },
    querySelectorAll(s){ var r=D(24,this.__h,0,String(s)); if(r===-1) throw no('querySelectorAll',tagOf(this),"'"+s+"' is not a valid selector.",'SyntaxError'); return many(r); },
    getElementsByTagName(t){ var e=this; t=String(t).toLowerCase(); return kept(e,'t'+t,function(){ var q=t==='*'?t:esc(t); return live2(HTMLCollection,function(){ return byTag(e,q); }); }); },
    getElementsByTagNameNS(n,t){ return this.getElementsByTagName(t); },
    getElementsByClassName(c){ var e=this; c=String(c).trim(); return kept(e,'.'+c,function(){ var q=c?c.split(/\s+/).map(function(x){ return '.'+esc(x); }).join(''):''; return live2(HTMLCollection,function(){ return q?byTag(e,q):[]; }); }); },
    replaceChildren(){ var f=doc.createDocumentFragment(), x; for(x of Array.from(arguments)) f.appendChild(asNode(x)); while(this.firstChild) this.removeChild(this.firstChild); this.appendChild(f); }
  };
  [Element,DocumentFragment].forEach(function(C){ mix(C,P); }); PARENT=P;
})();
var rawKids, PARENT;
function byTag(e,q){ var r=D(24,e.__h,0,q); return r===-1?[]:Array.from(many(r)); }
function tagOf(o){ return o===doc?'Document':o instanceof DocumentFragment?'DocumentFragment':'Element'; }
esc=function(s){
  s=String(s); var r='', i=0, c;
  for(;i<s.length;i++){ c=s.charCodeAt(i); if(!c) r+='\ufffd'; else if(c<32||c===127||(c>=48&&c<=57&&(!i||(i===1&&s[0]==='-')))) r+='\\'+c.toString(16)+' '; else if(c>=128||c===45&&s.length>1||c===95||c>=48&&c<=57||c>=65&&c<=90||c>=97&&c<=122) r+=s[i]; else r+='\\'+s[i]; }
  return r;
};
g.CSS.escape=function(s){ return esc(s); };
patch(Element,{
  matches(s){ var r=D(25,this.__h,0,String(s)); if(r<0) throw no('matches','Element',"'"+s+"' is not a valid selector.",'SyntaxError'); return !!r; },
  webkitMatchesSelector(s){ return this.matches(s); },
  closest(s){ s=String(s); for(var e=this,r;e instanceof Element;e=e.parentNode){ r=D(25,e.__h,0,s); if(r<0) throw no('closest','Element',"'"+s+"' is not a valid selector.",'SyntaxError'); if(r) return e; } return null; }
});
/* Lists of a document */
(function(){
  var L=function(k,q,C){ getter(Document,k,function(){ var d=this; return kept(d,k,function(){ return live2(C||HTMLCollection,function(){ return byTag(d===doc?W(ROOT):d,q); }); }); }); };
  L('forms','form'); L('images','img'); L('links','a[href],area[href]'); L('scripts','script'); L('anchors','a[name]'); L('embeds','embed'); L('plugins','embed');
  getter(Document,'all',function(){ return this.querySelectorAll('*'); });
  patch(Document,{
    querySelector(s){ var r=this===doc?W(ROOT):this; if(r instanceof Element){ if(r.matches(s)) return r; r=D(23,r.__h,0,String(s)); return r>0?W(r):null; } return PARENT.querySelector.call(this,s); },
    querySelectorAll(s){ if(this!==doc) return PARENT.querySelectorAll.call(this,s); var r=W(ROOT), a=PARENT.querySelectorAll.call(r,s); if(r.matches(s)) a.unshift(r); return a; },
    getElementsByTagName(t){ var d=this; t=String(t).toLowerCase(); return kept(d,'t'+t,function(){ var q=t==='*'?t:esc(t); return live2(HTMLCollection,function(){ return d===doc?Array.from(d.querySelectorAll(q)):byTag(d,q); }); }); },
    getElementsByTagNameNS(n,t){ return this.getElementsByTagName(t); },
    getElementsByClassName(c){ var d=this; c=String(c).trim(); return kept(d,'.'+c,function(){ var q=c?c.split(/\s+/).map(function(x){ return '.'+esc(x); }).join(''):''; return live2(HTMLCollection,function(){ return !q?[]:d===doc?Array.from(d.querySelectorAll(q)):byTag(d,q); }); }); },
    getElementsByName(n){ var d=this; return kept(d,'@'+n,function(){ return live2(LiveNodeList,function(){ return byTag(d===doc?W(ROOT):d,'[name="'+String(n).replace(/["\\]/g,'\\$&')+'"]'); }); }); }
  });
})();
getter(HTMLFormElement,'elements',function(){ var f=W(this.__h); return kept(this,'e',function(){ return live2(HTMLFormControlsCollection,function(){ return Array.from(f.__all()).filter(function(e){ return e.type!=='image'; }); }); }); });
patch(HTMLFormElement,{ __all(){ var i=this.getAttribute('id'), a=byTag(this,'input,select,textarea,button,fieldset,output,object').filter(function(e){ var f=e.getAttribute('form'); return !f||f===i; }); if(i) byTag(W(ROOT),'[form="'+i.replace(/["\\]/g,'\\$&')+'"]').forEach(function(e){ if(a.indexOf(e)<0) a.push(e); }); return a; } });
getter(Control,'form',function(){ var f=this.getAttribute('form'); return f?doc.getElementById(f):this.closest('form'); });
getter(HTMLSelectElement,'options',function(){ var s=this; return kept(s,'o',function(){ return live2(HTMLOptionsCollection,function(){ return byTag(s,'option'); },{ add:function(o,b){ s.add(o,b); }, remove:function(i){ s.remove(i); }, get selectedIndex(){ return s.selectedIndex; }, set selectedIndex(v){ s.selectedIndex=v; } },
  function(k,v){ var a=byTag(s,'option'); if(k==='length'){ v=v|0; while(a.length>v) a.pop().remove(); while(a.length<v){ var n=doc.createElement('option'); s.appendChild(n); a.push(n); } } else if(k>=0){ if(v==null){ if(a[k]) a[k].remove(); } else if(a[k]) a[k].replaceWith(v); else s.appendChild(v); } else if(k==='selectedIndex') s.selectedIndex=v; return true; }); }); });
patch(HTMLSelectElement,{ remove(i){ if(i===undefined){ Child.remove.call(this); return; } var o=this.options[i]; if(o) o.remove(); }, add(o,b){ if(typeof b==='number') b=this.options[b]||null; (b?b.parentNode:this).insertBefore(o,b||null); }, item(i){ return this.options.item(i); }, namedItem(n){ return this.options.namedItem(n); }, get length(){ return this.options.length; }, set length(v){ this.options.length=v; }, get selectedOptions(){ return list(byTag(this,'option').filter(function(o){ return o.selected; })); }, get type(){ return this.multiple?'select-multiple':'select-one'; } });
getter(HTMLOptionElement,'index',function(){ var s=this.closest('select'); return s?Math.max(0,byTag(s,'option').indexOf(this)):0; });
getter(HTMLOptionElement,'form',function(){ var s=this.closest('select'); return s?s.form:null; }); getter(HTMLOptionElement,'defaultSelected',function(){ return this.hasAttribute('selected'); },function(v){ this.toggleAttribute('selected',!!v); });
getter(HTMLOptionElement,'text',function(){ return this.textContent.replace(/[\t\n\f\r ]+/g,' ').trim(); },function(v){ this.textContent=v; });
patch(HTMLTableElement,{ get rows(){ var t=this; return kept(t,'r',function(){ return live2(HTMLCollection,function(){ var h=[], b=[], f=[]; rawKids(t).forEach(function(s){ var n=s.localName; if(n==='tr') b.push(s); else if(n==='thead'||n==='tbody'||n==='tfoot') rawKids(s).forEach(function(r){ if(r.localName==='tr') (n==='thead'?h:n==='tfoot'?f:b).push(r); }); }); return h.concat(b,f); }); }); },
  get tBodies(){ var t=this; return kept(t,'b',function(){ return live2(HTMLCollection,function(){ return rawKids(t).filter(function(n){ return n.localName==='tbody'; }); }); }); },
  get tHead(){ return rawKids(this).find(function(n){ return n.localName==='thead'; })||null; }, get tFoot(){ return rawKids(this).find(function(n){ return n.localName==='tfoot'; })||null; }, get caption(){ return rawKids(this).find(function(n){ return n.localName==='caption'; })||null; },
  createTHead(){ var h=this.tHead; if(!h){ h=doc.createElement('thead'); this.insertBefore(h,this.firstElementChild); } return h; }, createTFoot(){ var h=this.tFoot; if(!h){ h=doc.createElement('tfoot'); this.appendChild(h); } return h; }, createTBody(){ var b=doc.createElement('tbody'); this.appendChild(b); return b; }, createCaption(){ var c=this.caption; if(!c){ c=doc.createElement('caption'); this.insertBefore(c,this.firstChild); } return c; }, deleteTHead(){ var h=this.tHead; if(h) h.remove(); },
  insertRow(i){ var r=this.rows, n=doc.createElement('tr'), a=r[i]; if(a&&i>=0) a.parentNode.insertBefore(n,a); else if(r.length) r[r.length-1].parentNode.appendChild(n); else (this.tBodies[0]||this.createTBody()).appendChild(n); return n; }, deleteRow(i){ var r=this.rows; r[i<0?r.length-1:i].remove(); } });
class HTMLTableSectionElement extends HTMLElement{ get rows(){ return this.children; } insertRow(i){ var r=doc.createElement('tr'); this.insertBefore(r,i>=0&&this.children[i]||null); return r; } deleteRow(i){ var r=this.children; r[i<0?r.length-1:i].remove(); } }
patch(HTMLTableRowElement,{ get rowIndex(){ var t=this.closest('table'); return t?Array.from(t.rows).indexOf(this):-1; }, get sectionRowIndex(){ return Array.from(this.parentNode.children).indexOf(this); }, deleteCell(i){ var c=this.children; c[i<0?c.length-1:i].remove(); } });

/* ---- the classes of elements that need no more than their name */
var NAMED={p:'Paragraph',ul:'UList',ol:'OList',li:'LI',h1:'Heading',h2:'Heading',h3:'Heading',h4:'Heading',h5:'Heading',h6:'Heading',br:'BR',hr:'HR',pre:'Pre',blockquote:'Quote',q:'Quote',dl:'DList',title:'Title',base:'Base',fieldset:'FieldSet',legend:'Legend',optgroup:'OptGroup',progress:'Progress',meter:'Meter',output:'Output',picture:'Picture',source:'Source',track:'Track',map:'Map',area:'Area',object:'Object',embed:'Embed',param:'Param',datalist:'DataList',ins:'Mod',del:'Mod',time:'Time',data:'Data',menu:'Menu',caption:'TableCaption',col:'TableCol',colgroup:'TableCol',thead:0,tbody:0,tfoot:0}, more={HTMLTableSectionElement:HTMLTableSectionElement};
Object.keys(NAMED).forEach(function(t){ if(!NAMED[t]){ TAGS[t]=HTMLTableSectionElement; return; } var n='HTML'+NAMED[t]+'Element'; TAGS[t]=more[n]||(more[n]=({[n]:class extends HTMLElement{}})[n]); });
class HTMLUnknownElement extends HTMLElement{} more.HTMLUnknownElement=HTMLUnknownElement;
[['SVGGraphicsElement',SVGElement]].forEach(function(x){ more[x[0]]=({[x[0]]:class extends x[1]{ getBBox(){ var r=this.getBoundingClientRect(), s=this.ownerSVGElement, q=s?s.getBoundingClientRect():r; return new DOMRect(r.x-q.x,r.y-q.y,r.width,r.height); } getCTM(){ return new DOMMatrix(); } getScreenCTM(){ var r=(this.ownerSVGElement||this).getBoundingClientRect(); return new DOMMatrix([1,0,0,1,r.x,r.y]); } }})[x[0]]; });
var SVGG=more.SVGGraphicsElement;
more.SVGGeometryElement=class SVGGeometryElement extends SVGG{ getTotalLength(){ return svgLen(this,Infinity).l; } getPointAtLength(l){ var p=svgLen(this,+l||0); return new DOMPoint(p.x,p.y); } };
/* The way along an outline: curves as 24 lines */
function svgLen(e,at){
  var a=function(k){ return parseFloat(e.getAttribute(k))||0; }, t=e.localName, p=new Path2D(), l=0, x=0, y=0, sx=0, sy=0, q, i=0, done=false;
  if(t==='path') svgPath(p,e.getAttribute('d')||''); else if(t==='line'){ p.moveTo(a('x1'),a('y1')); p.lineTo(a('x2'),a('y2')); } else if(t==='circle') p.arc(a('cx'),a('cy'),a('r'),0,7); else if(t==='ellipse') p.ellipse(a('cx'),a('cy'),a('rx'),a('ry'),0,0,7); else if(t==='rect') p.rect(a('x'),a('y'),a('width'),a('height')); else (e.getAttribute('points')||'').trim().split(/[\s,]+/).map(Number).forEach(function(v,k,z){ if(k&1) p[k===1?'moveTo':'lineTo'](z[k-1],v); }); if(t==='polygon') p.closePath();
  function go(u,v){ var d=Math.hypot(u-x,v-y); if(done) return; if(l+d>=at&&d){ var f=(at-l)/d; x+=(u-x)*f; y+=(v-y)*f; l=at; done=true; return; } l+=d; x=u; y=v; }
  for(q=p._p;i<q.length&&!done;){ var o=q[i++]; if(o===0){ x=sx=q[i++]; y=sy=q[i++]; } else if(o===1) go(q[i++],q[i++]); else if(o===3) go(sx,sy); else{ var X=x,Y=y; for(var k=1;k<=24;k++){ var s=k/24, z=1-s; go(z*z*z*X+3*z*z*s*q[i]+3*z*s*s*q[i+2]+s*s*s*q[i+4],z*z*z*Y+3*z*z*s*q[i+1]+3*z*s*s*q[i+3]+s*s*s*q[i+5]); } i+=6; } }
  return {l:l,x:x,y:y};
}
getter(SVGElement,'ownerSVGElement',function(){ var p=this.parentElement; return p?p.closest('svg'):null; }); getter(SVGElement,'viewportElement',function(){ return this.ownerSVGElement; });
getter(SVGElement,'className',function(){ var e=this; return {get baseVal(){ return e.getAttribute('class')||''; },set baseVal(v){ e.setAttribute('class',v); },get animVal(){ return this.baseVal; },toString:function(){ return this.baseVal; }}; },function(v){ this.setAttribute('class',v); });
['x','y','width','height','cx','cy','r','rx','ry','x1','y1','x2','y2'].forEach(function(k){ getter(SVGG,k,function(){ var e=this, v={get value(){ return parseFloat(e.getAttribute(k))||0; },set value(n){ e.setAttribute(k,n); },get valueInSpecifiedUnits(){ return this.value; }}; return {baseVal:v,animVal:v}; }); });
var SVGS={};
'svg:SVG g:G defs:Defs use:Use symbol:Symbol text:Text tspan:TSpan image:Image a:A lineargradient:LinearGradient radialgradient:RadialGradient stop:Stop clippath:ClipPath mask:Mask pattern:Pattern filter:Filter marker:Marker title:Title desc:Desc foreignobject:ForeignObject animate:Animate animatetransform:AnimateTransform path:+Path circle:+Circle rect:+Rect line:+Line polyline:+Polyline polygon:+Polygon ellipse:+Ellipse'.split(' ').forEach(function(x){
  x=x.split(':'); var geo=x[1][0]==='+', n='SVG'+x[1].replace('+','')+'Element'; more[n]=({[n]:class extends (geo?more.SVGGeometryElement:SVGG){}})[n]; SVGS[x[0]]=more[n]; if(!(x[0] in TAGS)||TAGS[x[0]]===SVGElement) TAGS[x[0]]=more[n]; });
TAGS.svg=more.SVGSVGElement; TAGS.image=more.SVGImageElement;
patch(more.SVGSVGElement,{ createSVGPoint(){ return new DOMPoint(); }, createSVGMatrix(){ return new DOMMatrix(); }, createSVGRect(){ return new DOMRect(0,0,0,0); }, get viewBox(){ var v=(this.getAttribute('viewBox')||'0 0 0 0').trim().split(/[\s,]+/).map(Number), r=new DOMRect(v[0],v[1],v[2],v[3]); return {baseVal:r,animVal:r}; } });
Document.prototype.createElementNS=function(ns,t){ t=String(t); var x=t.indexOf(':'), e; if(/svg$/.test(ns)){ e=make0.call(this,x>0?t.slice(x+1):t); var C=SVGS[e.localName]||SVGElement; if(!(e instanceof SVGElement)) Object.setPrototypeOf(e,C.prototype); return e; } return this.createElement(t); };
reflect(TAGS.ol,'n:start b:reversed s:type'); reflect(TAGS.li,'n:value'); reflect(TAGS.fieldset,'b:disabled s:name'); reflect(TAGS.optgroup,'b:disabled s:label'); reflect(TAGS.source,'u:src s:srcset s:type s:media s:sizes'); reflect(TAGS.base,'u:href s:target'); reflect(TAGS.time,'s:dateTime'); reflect(TAGS.object,'s:data s:type s:name'); reflect(TAGS.embed,'u:src s:type'); reflect(TAGS.area,'u:href s:target s:alt');
['progress','meter'].forEach(function(t){ ['value','max','min'].forEach(function(k){ getter(TAGS[t],k,function(){ var v=parseFloat(this.getAttribute(k)); return isNaN(v)?(k==='max'?1:0):v; },function(v){ this.setAttribute(k,+v); }); }); }); getter(TAGS.progress,'position',function(){ return this.hasAttribute('value')?this.value/this.max:-1; });
getter(TAGS.title,'text',function(){ return this.textContent; },function(v){ this.textContent=v; }); getter(TAGS.datalist,'options',function(){ return this.querySelectorAll('option'); }); getter(TAGS.output,'value',function(){ return this.textContent; },function(v){ this.textContent=v; });
reflect(HTMLElement,'b:inert s:enterKeyHint s:inputMode s:accessKey s:slot s:autocapitalize s:nonce b:autofocus s:part'); reflect(HTMLAnchorElement,'s:hreflang s:ping s:referrerPolicy s:name'); reflect(HTMLScriptElement,'s:integrity b:noModule s:referrerPolicy s:charset'); reflect(HTMLLinkElement,'s:integrity s:hreflang s:sizes s:referrerPolicy s:crossOrigin'); reflect(HTMLImageElement,'s:useMap b:isMap s:decoding s:referrerPolicy s:fetchPriority s:name'); reflect(HTMLIFrameElement,'s:allow b:allowFullscreen s:loading s:referrerPolicy s:srcdoc'); reflect(HTMLMetaElement,'s:httpEquiv s:media'); reflect(HTMLInputElement,'s:formAction s:dirName s:capture s:formMethod b:formNoValidate'); reflect(HTMLButtonElement,'s:formAction s:formMethod b:formNoValidate s:formTarget'); reflect(HTMLStyleElement,'s:media s:type'); reflect(HTMLTextAreaElement,'s:wrap'); reflect(HTMLFormElement,'s:autocomplete s:acceptCharset s:encoding s:rel');
getter(HTMLElement,'spellcheck',function(){ return this.getAttribute('spellcheck')!=='false'; },function(v){ this.setAttribute('spellcheck',!!v); }); getter(HTMLElement,'translate',function(){ return this.getAttribute('translate')!=='no'; },function(v){ this.setAttribute('translate',v?'yes':'no'); });
getter(HTMLElement,'draggable',function(){ var v=this.getAttribute('draggable'); return v===null?this.localName==='img'||(this.localName==='a'&&this.hasAttribute('href')):v==='true'; },function(v){ this.setAttribute('draggable',!!v); });
getter(HTMLMetaElement,'httpEquiv',function(){ return this.getAttribute('http-equiv')||''; },function(v){ this.setAttribute('http-equiv',v); });
getter(HTMLElement,'tabIndex',function(){ var v=this.getAttribute('tabindex'); return v!==null&&!isNaN(parseInt(v))?parseInt(v):/^(a|button|input|select|textarea|iframe|summary)$/.test(this.localName)?0:-1; },function(v){ this.setAttribute('tabindex',v|0); });
'Atomic AutoComplete Busy Checked ColCount ColIndex ColSpan Current Description Disabled Expanded HasPopup Hidden Invalid KeyShortcuts Label Level Live Modal MultiLine MultiSelectable Orientation Placeholder PosInSet Pressed ReadOnly Required RoleDescription RowCount RowIndex RowSpan Selected SetSize Sort ValueMax ValueMin ValueNow ValueText'.split(' ').forEach(function(k){ var a='aria-'+k.toLowerCase(); getter(Element,'aria'+k,function(){ return this.getAttribute(a); },function(v){ if(v==null) this.removeAttribute(a); else this.setAttribute(a,v); }); }); delete HTMLElement.prototype.ariaLabel;
getter(Element,'role',function(){ return this.getAttribute('role'); },function(v){ if(v==null) this.removeAttribute('role'); else this.setAttribute('role',v); }); delete HTMLElement.prototype.role;

/* ---- attributes as objects */
class Attr{ constructor(e,n,v){ Object.defineProperties(this,{_e:{value:e,writable:true},_v:{value:v,writable:true}}); this.name=n; }
  get value(){ return this._e?this._e.getAttribute(this.name)||'':this._v; } set value(v){ this._v=String(v); if(this._e) this._e.setAttribute(this.name,this._v); } get nodeValue(){ return this.value; } set nodeValue(v){ this.value=v; } get textContent(){ return this.value; } get localName(){ return this.name.replace(/^.*:/,''); } get nodeName(){ return this.name; } get nodeType(){ return 2; } get ownerElement(){ return this._e; } get specified(){ return true; } get prefix(){ var i=this.name.indexOf(':'); return i>0?this.name.slice(0,i):null; } get namespaceURI(){ return null; } }
class NamedNodeMap extends Array{ static get [Symbol.species](){ return Array; } get [Symbol.toStringTag](){ return 'NamedNodeMap'; } item(i){ return this[i]||null; } getNamedItem(n){ return this._e.getAttributeNode(n); } getNamedItemNS(s,n){ return this._e.getAttributeNode(n); } setNamedItem(a){ return this._e.setAttributeNode(a); } removeNamedItem(n){ var a=this._e.getAttributeNode(n); if(!a) throw no('removeNamedItem','NamedNodeMap',"No item with name '"+n+"' was found.",'NotFoundError'); this._e.removeAttribute(n); return a; } }
patch(Element,{
  get attributes(){ var e=this, m=new NamedNodeMap(); Object.defineProperty(m,'_e',{value:e}); e.getAttributeNames().forEach(function(n){ var a=new Attr(e,n); m.push(a); if(!(n in m)) Object.defineProperty(m,n,{value:a,configurable:true}); }); return m; },
  getAttributeNode(n){ return this.hasAttribute(n)?new Attr(this,String(n).toLowerCase()):null; }, getAttributeNodeNS(s,n){ return this.getAttributeNode(n); }, setAttributeNode(a){ var o=this.getAttributeNode(a.name), v=a.value; a._e=this; this.setAttribute(a.name,v); return o; }, removeAttributeNode(a){ a._v=a.value; a._e=null; this.removeAttribute(a.name); return a; }, hasAttributeNS(s,n){ return this.hasAttribute(n); },
  get prefix(){ return null; },
  get clientWidth(){ if(this.__h===ROOT||this.__h===BODY&&false) return g.innerWidth; var b=box(this); return Math.max(0,b[2]-b[7]-b[9]); }, get clientHeight(){ if(this.__h===ROOT) return g.innerHeight; var b=box(this); return Math.max(0,b[3]-b[6]-b[8]); }, get clientTop(){ return box(this)[6]||0; }, get clientLeft(){ return box(this)[9]||0; },
  get scrollWidth(){ return this.__h===ROOT?g.innerWidth:this.clientWidth; }, get scrollHeight(){ var b=box(this); return this.__h===ROOT||this.__h===BODY?Math.max(b[4],g.innerHeight):Math.max(b[4],this.clientHeight); },
  scrollIntoViewIfNeeded(){ var r=this.getBoundingClientRect(); if(r.top<0||r.bottom>g.innerHeight) this.scrollIntoView({block:'center'}); },
  checkVisibility(o){ if(!this.isConnected) return false; for(var e=this;e;e=e.parentElement){ if(D(33,e.__h,0,'display')==='none') return false; if(o&&(o.opacityProperty||o.checkOpacity)&&D(33,e.__h,0,'opacity')==='0') return false; } return !(o&&(o.visibilityProperty||o.checkVisibilityCSS)&&D(33,this.__h,0,'visibility')!=='visible'); },
  getHTML(){ return this.innerHTML; }, setHTMLUnsafe(v){ this.innerHTML=v; }, moveBefore(n,r){ this.insertBefore(n,r); }, computedStyleMap(){ var s=getComputedStyle(this); return {get:function(k){ var v=s.getPropertyValue(k), n=parseFloat(v); return {value:isNaN(n)?v:n,unit:/px$/.test(v)?'px':'number',toString:function(){ return v; }}; },has:function(k){ return !!s.getPropertyValue(k); }}; }
});
Element.prototype.setHTMLUnsafe=function(v){ this.innerHTML=v; declared(); };

/* ---- the tree: errors that the big browsers raise too */
(function(){
  var P=Node.prototype, ins=P.insertBefore, inh=Object.getOwnPropertyDescriptor(Element.prototype,'innerHTML');
  P.insertBefore=function(n,ref){
    if(!(n instanceof Node)) throw new TypeError("Failed to execute 'insertBefore' on 'Node': parameter 1 is not of type 'Node'.");
    if(ref===undefined) ref=null;
    if(n===this||n instanceof Document||(n.firstChild&&n.contains(this))||this instanceof CharacterData) throw no('appendChild','Node','The new child element contains the parent.','HierarchyRequestError');
    if(ref&&ref.parentNode!==this) throw no('insertBefore','Node','The node before which the new node is to be inserted is not a child of this node.','NotFoundError');
    if(ref===n) ref=n.nextSibling;
    var was=observers.length?n.parentNode:null; if(was) changed(was,'childList',{removedNodes:[n]});
    return ins.call(this,n,ref);
  };
  P.appendChild=function(n){ return this.insertBefore(n,null); };
  P.replaceChild=function(n,o){ if(!o||o.parentNode!==this) throw no('replaceChild','Node','The node to be replaced is not a child of this node.','NotFoundError'); if(n!==o){ var r=o.nextSibling; if(r===n) r=n.nextSibling; this.removeChild(o); this.insertBefore(n,r); } return o; };
  P.normalize=function(){ for(var c=this.firstChild,n;c;c=n){ n=c.nextSibling; if(c instanceof Text){ if(!c.data){ c.remove(); continue; } while(n instanceof Text){ var d=n.data, q=n.nextSibling; c.data+=d; n.remove(); n=q; } } else if(c.firstChild) c.normalize(); } };
  P.isEqualNode=function(o){ if(!o||o.nodeType!==this.nodeType||o.nodeName!==this.nodeName||o.nodeValue!==this.nodeValue) return false; var a=this, i, x=rawKids(a), y=rawKids(o); if(a instanceof Element){ var n=a.getAttributeNames(); if(n.length!==o.getAttributeNames().length||!n.every(function(k){ return a.getAttribute(k)===o.getAttribute(k); })) return false; } if(x.length!==y.length) return false; for(i=0;i<x.length;i++) if(!x[i].isEqualNode(y[i])) return false; return true; };
  P.compareDocumentPosition=function(o){ if(o===this) return 0; if(this.contains(o)) return 20; if(o.contains(this)) return 10; var a=[],b=[],n; for(n=this;n;n=n.parentNode) a.unshift(n); for(n=o;n;n=n.parentNode) b.unshift(n); if(a[0]!==b[0]) return 37; var i=0; while(a[i]===b[i]) i++; for(n=a[i];n;n=n.nextSibling) if(n===b[i]) return 4; return 2; };
  P.lookupNamespaceURI=function(){ return this.namespaceURI||null; }; P.lookupPrefix=function(){ return null; }; P.isDefaultNamespace=function(){ return true; };
  P.getRootNode=function(o){ var n=this, p; for(;;){ p=n.parentNode; if(!p&&o&&o.composed&&n.host) p=n.host; if(!p) return n; n=p; } };
  var K={ATTRIBUTE_NODE:2,CDATA_SECTION_NODE:4,PROCESSING_INSTRUCTION_NODE:7,DOCUMENT_TYPE_NODE:10,DOCUMENT_POSITION_DISCONNECTED:1,DOCUMENT_POSITION_PRECEDING:2,DOCUMENT_POSITION_FOLLOWING:4,DOCUMENT_POSITION_CONTAINS:8,DOCUMENT_POSITION_CONTAINED_BY:16,DOCUMENT_POSITION_IMPLEMENTATION_SPECIFIC:32}; hide(Node,K); hide(P,K);
  patch(CharacterData,{ insertData(i,s){ var d=this.data; this.data=d.slice(0,i)+s+d.slice(i); }, deleteData(i,n){ var d=this.data; this.data=d.slice(0,i)+d.slice(i+n); }, replaceData(i,n,s){ var d=this.data; this.data=d.slice(0,i)+s+d.slice(i+n); }, substringData(i,n){ return this.data.substr(i,n); }, get nextElementSibling(){ var n=this.nextSibling; while(n&&!(n instanceof Element)) n=n.nextSibling; return n; }, get previousElementSibling(){ var n=this.previousSibling; while(n&&!(n instanceof Element)) n=n.previousSibling; return n; } });
})();

/* ---- addresses */
var PORTS={'http:':'80','https:':'443','ws:':'80','wss:':'443','ftp:':'21','file:':''};
function pct(s,re){ return s.replace(re,function(c){ try{ return c.length===1&&c<'\x80'?'%'+(c<'\x10'?'0':'')+c.charCodeAt(0).toString(16).toUpperCase():encodeURIComponent(c); }catch(e){ return '%EF%BF%BD'; } }); }
var ENC_PATH=/[\ud800-\udbff][\udc00-\udfff]|[\x00-\x20"#<>?`{}^\x7f-\uffff]/g, ENC_Q=/[\ud800-\udbff][\udc00-\udfff]|[\x00-\x20"#<>'\x7f-\uffff]/g, ENC_H=/[\ud800-\udbff][\udc00-\udfff]|[\x00-\x20"<>`\x7f-\uffff]/g, ENC_U=/[\ud800-\udbff][\udc00-\udfff]|[\x00-\x20"#<>?`{}\/:;=@[\\\]^|\x7f-\uffff]/g;
function puny(l){
  var a=Array.from(l,function(c){ return c.codePointAt(0); }), out=a.filter(function(c){ return c<128; }), h=out.length, b=h, n=128, d=0, bias=72;
  var o=String.fromCharCode.apply(null,out)+(b?'-':''), dg=function(x){ return String.fromCharCode(x<26?x+97:x+22); };
  while(h<a.length){ var m=0x7fffffff; a.forEach(function(c){ if(c>=n&&c<m) m=c; }); d+=(m-n)*(h+1); n=m; a.forEach(function(c){ if(c<n) d++; if(c===n){ var q=d; for(var k=36;;k+=36){ var t=k<=bias?1:k>=bias+26?26:k-bias; if(q<t) break; o+=dg(t+(q-t)%(36-t)); q=Math.floor((q-t)/(36-t)); } o+=dg(q); var e=h===b?Math.floor(d/700):d>>1; e+=Math.floor(e/(h+1)); for(k=0;e>455;k+=36) e=Math.floor(e/35); bias=k+Math.floor(36*e/(e+38)); d=0; h++; } }); d++; n++; }
  return 'xn--'+o;
}
function hostOf(h,special){
  if(h[0]==='[') return /^\[[0-9a-fA-F:.]+\]$/.test(h)?h.toLowerCase():null;
  if(!special) return /[\x00\t\n\r #\/<>?@[\\\]^|]/.test(h)?null:pct(h,ENC_H);
  if(h.indexOf('%')>=0) try{ h=decodeURIComponent(h); }catch(e){ return null; }
  h=(/[^\x00-\x7f]/.test(h)?h.normalize('NFKC').replace(/\u3002/g,'.'):h).toLowerCase(); if(!h||/[\x00-\x20#%\/:<>?@[\\\]^|\x7f]/.test(h)) return null;
  if(/[^\x00-\x7f]/.test(h)) h=h.split('.').map(function(l){ return /[^\x00-\x7f]/.test(l)?puny(l):l; }).join('.');
  if(/^\d+$/.test(h)&&+h<4294967296) h=[h>>>24,h>>>16&255,h>>>8&255,h&255].join('.'); return h;
}
function dots(p,win){ var o=[], a=p.split('/'); if(p[0]==='/') a.shift(); a.forEach(function(s,i){ var l=s.toLowerCase().replace(/%2e/g,'.'), end=i===a.length-1; if(l==='..'){ o.pop(); if(end) o.push(''); } else if(l==='.'){ if(end) o.push(''); } else o.push(s); }); return '/'+o.join('/'); }
/* Returns {p protocol, u user, w password, h host, o port, a path, q query, f hash, s slashes} or null */
function parseUrl(u,base){
  u=String(u).replace(/^[\x00-\x20]+|[\x00-\x20]+$/g,'').replace(/[\t\n\r]/g,''); var m=/^([a-zA-Z][a-zA-Z0-9+.-]*):/.exec(u), r={p:'',u:'',w:'',h:'',o:'',a:'',q:'',f:'',s:false}, i, sp, rest;
  if(m&&base&&base.p===m[1].toLowerCase()+':'&&base.p in PORTS&&!/^[\/\\]/.test(u.slice(m[0].length))){ u=u.slice(m[0].length); m=null; }
  if(!m){
    if(!base) return null; i=u.indexOf('#'); if(i>=0){ r.f=pct(u.slice(i),ENC_H); u=u.slice(0,i); }
    if(!base.s&&base.a[0]!=='/'){ if(u) return null; return Object.assign({},base,{f:r.f}); }
    sp=base.p in PORTS; r.p=base.p; r.s=base.s; if(sp) u=(function(x){ var k=x.indexOf('?'); return k<0?x.replace(/\\/g,'/'):x.slice(0,k).replace(/\\/g,'/')+x.slice(k); })(u);
    if(u.slice(0,2)==='//') return auth(r,u.slice(2),sp);
    r.u=base.u; r.w=base.w; r.h=base.h; r.o=base.o; i=u.indexOf('?'); if(i>=0){ r.q=pct(u.slice(i),ENC_Q); u=u.slice(0,i); }
    if(!u){ r.a=base.a; if(i<0) r.q=base.q; return r; } r.a=dots(pct(u[0]==='/'?u:base.a.replace(/[^\/]*$/,'')+u,ENC_PATH)); return r;
  }
  r.p=m[1].toLowerCase()+':'; rest=u.slice(m[0].length); i=rest.indexOf('#'); if(i>=0){ r.f=pct(rest.slice(i),ENC_H); rest=rest.slice(0,i); } sp=r.p in PORTS;
  if(sp){ i=rest.indexOf('?'); rest=(i<0?rest:rest.slice(0,i)).replace(/\\/g,'/')+(i<0?'':rest.slice(i)); rest=rest.replace(/^\/*/,r.p==='file:'?function(x){ return x.length===3||x.length<2?'//':'//'; }:'//'); if(r.p==='file:'&&/^\/\/[a-zA-Z]:/.test(rest)) rest='///'+rest.slice(2); else if(r.p==='file:'&&/^[^:]*:\/\/\/[^\/]/.test(u)) rest='//'+rest.slice(2).replace(/^/,'/'); }
  if(rest.slice(0,2)==='//') return auth(r,rest.slice(2),sp);
  i=rest.indexOf('?'); if(i>=0){ r.q=pct(rest.slice(i),ENC_Q); rest=rest.slice(0,i); } r.a=rest[0]==='/'?dots(pct(rest,ENC_PATH)):pct(rest,/[\ud800-\udbff][\udc00-\udfff]|[\x00-\x1f\x7f-\uffff]/g); return r;
}
function auth(r,s,sp){
  r.s=true; var i=s.search(/[\/?]/), a=i<0?s:s.slice(0,i), t=i<0?'':s.slice(i), k=a.lastIndexOf('@'); if(k>=0){ var c=a.slice(0,k), j=c.indexOf(':'); r.u=pct(j<0?c:c.slice(0,j),ENC_U); r.w=j<0?'':pct(c.slice(j+1),ENC_U); a=a.slice(k+1); }
  var m=/:(\d*)$/.exec(a); if(m&&!(a[0]==='['&&a.indexOf(']')>m.index)){ a=a.slice(0,m.index); if(m[1]){ if(+m[1]>65535) return null; r.o=String(+m[1]); if(r.o===PORTS[r.p]) r.o=''; } } else if(a[0]!=='['&&a.indexOf(':')>=0) return null;
  if(a||(sp&&r.p!=='file:')){ a=hostOf(a,sp); if(a===null) return null; if(r.p==='file:'&&a==='localhost') a=''; r.h=a; }
  i=t.indexOf('?'); if(i>=0){ r.q=pct(t.slice(i),ENC_Q); t=t.slice(0,i); } r.a=t?dots(pct(t,ENC_PATH)):sp?'/':''; if(r.q==='?') r.q=''; if(r.f==='#') r.f=''; return r;
}
function urlText(r){ return r.p+(r.s||r.p==='file:'?'//':'')+(r.u||r.w?r.u+(r.w?':'+r.w:'')+'@':'')+r.h+(r.o?':'+r.o:'')+r.a+(r.q==='?'?'':r.q)+(r.f==='#'?'':r.f); }
var lastBase='', lastRec=null;
function recOf(b){ if(b!==lastBase){ lastRec=parseUrl(b); lastBase=b; } return lastRec; }
resolve=function(u,b){ var r=parseUrl(u,recOf(String(b))); return r?urlText(r):String(u); };
abs=function(u,n){ var o=n&&others?n.ownerDocument:doc; return resolve(u,(o||doc).baseURI); };
class URLSearchParams{
  constructor(i){ Object.defineProperty(this,'_pairs',{value:[],writable:true}); Object.defineProperty(this,'_url',{value:null,writable:true}); var p=this._pairs;
    if(i===undefined||i===null) return; if(typeof i==='object'||typeof i==='function'){ if(typeof i[Symbol.iterator]==='function'){ for(var x of i){ x=Array.from(x); if(x.length!==2) throw new TypeError("Failed to construct 'URLSearchParams': Sequence initializer must only contain pair elements"); p.push([wf(x[0]),wf(x[1])]); } } else Object.keys(i).forEach(function(k){ p.push([wf(k),wf(i[k])]); }); }
    else this._pairs=unform(String(i).replace(/^\?/,'')); }
  _on(){ if(this._url){ var s=this.toString(); this._url._r.q=s?'?'+s:''; } }
  get size(){ return this._pairs.length; } append(k,v){ this._pairs.push([wf(k),wf(v)]); this._on(); } delete(k,v){ k=String(k); this._pairs=this._pairs.filter(function(p){ return p[0]!==k||(v!==undefined&&p[1]!==String(v)); }); this._on(); }
  get(k){ k=String(k); var p=this._pairs.find(function(x){ return x[0]===k; }); return p?p[1]:null; } getAll(k){ k=String(k); return this._pairs.filter(function(p){ return p[0]===k; }).map(function(p){ return p[1]; }); } has(k,v){ k=String(k); return this._pairs.some(function(p){ return p[0]===k&&(v===undefined||p[1]===String(v)); }); }
  set(k,v){ k=wf(k); v=wf(v); var hit=false; this._pairs=this._pairs.filter(function(p){ if(p[0]!==k) return true; if(hit) return false; hit=true; p[1]=v; return true; }); if(!hit) this._pairs.push([k,v]); this._on(); }
  sort(){ this._pairs.sort(function(a,b){ return a[0]<b[0]?-1:a[0]>b[0]?1:0; }); this._on(); } forEach(f,t){ var s=this; this._pairs.slice().forEach(function(p){ f.call(t,p[1],p[0],s); }); }
  *entries(){ for(var i=0;i<this._pairs.length;i++) yield this._pairs[i].slice(); } *keys(){ for(var i=0;i<this._pairs.length;i++) yield this._pairs[i][0]; } *values(){ for(var i=0;i<this._pairs.length;i++) yield this._pairs[i][1]; } [Symbol.iterator](){ return this.entries(); }
  toString(){ return this._pairs.map(function(p){ return formEnc(p[0])+'='+formEnc(p[1]); }).join('&'); }
}
function wf(s){ s=String(s); return /[\ud800-\udfff]/.test(s)&&s.toWellFormed?s.toWellFormed():s; }
function formEnc(s){ return encodeURIComponent(s).replace(/%20/g,'+').replace(/[!'()~]/g,function(c){ return '%'+c.charCodeAt(0).toString(16).toUpperCase(); }); }
function formDec(s){ s=s.replace(/\+/g,' '); if(s.indexOf('%')<0) return s; try{ return decodeURIComponent(s); }catch(e){ var b=[], i=0, q=utf8(s); for(;i<q.length;i++) if(q[i]===37&&/^[0-9a-f]{2}$/i.test(String.fromCharCode(q[i+1]||0,q[i+2]||0))){ b.push(parseInt(String.fromCharCode(q[i+1],q[i+2]),16)); i+=2; } else b.push(q[i]); return text8(new Uint8Array(b)); } }
function unform(s){ return s.split('&').filter(Boolean).map(function(x){ var i=x.indexOf('='); return i<0?[formDec(x),'']:[formDec(x.slice(0,i)),formDec(x.slice(i+1))]; }); }
var URLold=URLx;
class URL{
  constructor(u,b){ if(!arguments.length) throw new TypeError("Failed to construct 'URL': 1 argument required, but only 0 present."); var base=null; if(b!==undefined){ base=parseUrl(b); if(!base) throw new TypeError("Failed to construct 'URL': Invalid base URL"); } this._set(u,base); }
  _set(u,b){ var r=parseUrl(u,b); if(!r) throw new TypeError("Failed to construct 'URL': Invalid URL"); if(!this._r){ Object.defineProperty(this,'_r',{value:r,writable:true}); Object.defineProperty(this,'_s',{value:null,writable:true}); } else{ this._r=r; this._link(); } }
  _link(){ if(this._s) this._s._pairs=unform(this._r.q.slice(1)); }
  get searchParams(){ if(!this._s){ this._s=new URLSearchParams(this._r.q); this._s._url=this; } return this._s; }
  get href(){ return urlText(this._r); } set href(v){ this._set(v); } get origin(){ var r=this._r; if(r.p==='blob:'){ var i=parseUrl(r.a); return i&&/^http/.test(i.p)?i.p+'//'+i.h+(i.o?':'+i.o:''):'null'; } return r.p in PORTS&&r.p!=='file:'?r.p+'//'+r.h+(r.o?':'+r.o:''):'null'; }
  get protocol(){ return this._r.p; } set protocol(v){ v=String(v).replace(/:.*$/,'').toLowerCase()+':'; if((v in PORTS)===(this._r.p in PORTS)){ this._r.p=v; if(this._r.o===PORTS[v]) this._r.o=''; } }
  get username(){ return this._r.u; } set username(v){ this._r.u=pct(String(v),ENC_U); } get password(){ return this._r.w; } set password(v){ this._r.w=pct(String(v),ENC_U); }
  get host(){ return this._r.h+(this._r.o?':'+this._r.o:''); } set host(v){ v=String(v); var m=/^([^:\/?#]*|\[[^\]]*\])(?::(\d+))?/.exec(v), h=m&&hostOf(m[1],this._r.p in PORTS); if(h){ this._r.h=h; if(m[2]) this.port=m[2]; } } get hostname(){ return this._r.h; } set hostname(v){ var h=hostOf(String(v).replace(/[:\/?#].*$/,''),this._r.p in PORTS); if(h) this._r.h=h; }
  get port(){ return this._r.o; } set port(v){ v=/^\d*/.exec(String(v))[0]; if(v===''||+v<65536) this._r.o=v===''||String(+v)===PORTS[this._r.p]?'':String(+v); }
  get pathname(){ return this._r.a; } set pathname(v){ if(this._r.s||this._r.a[0]==='/') this._r.a=dots(pct(String(v),ENC_PATH)); } get search(){ return this._r.q==='?'?'':this._r.q; } set search(v){ v=String(v).replace(/^\?/,''); this._r.q=v?'?'+pct(v,ENC_Q):''; this._link(); }
  get hash(){ return this._r.f==='#'?'':this._r.f; } set hash(v){ v=String(v).replace(/^#/,''); this._r.f=v?'#'+pct(v,ENC_H):''; } toString(){ return this.href; } toJSON(){ return this.href; }
  static canParse(u,b){ var x=b===undefined?null:parseUrl(b); return !(b!==undefined&&!x)&&!!parseUrl(u,x); } static parse(u,b){ try{ return b===undefined?new URL(u):new URL(u,b); }catch(e){ return null; } }
}
URL.createObjectURL=URLold.createObjectURL; URL.revokeObjectURL=URLold.revokeObjectURL; URLx=URL;
parts=function(u){ var r=u===lastBase?lastRec:parseUrl(u); if(!r) return {protocol:':',hostname:'',port:'',host:'',pathname:'',search:'',hash:'',origin:'null'}; return {protocol:r.p,hostname:r.h,port:r.o,host:r.h+(r.o?':'+r.o:''),pathname:r.a,search:r.q==='?'?'':r.q,hash:r.f==='#'?'':r.f,origin:r.p in PORTS&&r.p!=='file:'?r.p+'//'+r.h+(r.o?':'+r.o:''):'null'}; };
['protocol','host','hostname','port','pathname','search','hash','origin','username','password'].forEach(function(k){
  [HTMLAnchorElement,TAGS.area].forEach(function(C){ getter(C,k,function(){ var u=this.href; if(!u) return k==='protocol'?':':''; try{ return new URL(u)[k]; }catch(e){ return ''; } },function(v){ if(k==='origin') return; try{ var u=new URL(this.href); u[k]=v; this.href=u.href; }catch(e){} }); });
  if(k==='username'||k==='password') return;
  Object.defineProperty(g.location,k,{configurable:true,enumerable:true,get:function(){ recOf(this.href); return parts(this.href)[k]; },set:function(v){ if(k==='origin') return; var u=new URL(this.href); u[k]=v; if(k==='hash'&&u.hash===''&&String(v)==='') this.href=u.href+'#'; else if(k!=='hash'||u.hash!==this.hash) this.href=k==='hash'?u.hash:u.href; }}); });
hide(g.location,{toString:function(){ return this.href; }}); Object.defineProperty(g.location,'ancestorOrigins',{configurable:true,value:list([])});

/* ---- errors that no script catches, and promises that fail */
var raising2=false;
function textOf(e){ return e instanceof Error||(e&&typeof e==='object'&&'message' in e&&'name' in e)?e.name+(e.message?': '+e.message:''):String(e); }
function placeOf(e){ var m=e&&typeof e.stack==='string'&&/\((?!<dom>|native)([^()]*?)(?::(\d+))?(?::(\d+))?\)/.exec(e.stack); return m?{f:/^</.test(m[1])?g.location.href:m[1],l:+m[2]||0,c:+m[3]||0}:{f:g.location.href,l:0,c:0}; }
function uncaught(e){
  var no2=false, t='Uncaught '; try{ t+=textOf(e); }catch(x){}
  if(!raising2){ raising2=true; try{ var p=placeOf(e), v=new ErrorEvent('error',{cancelable:true,message:t,error:e,filename:p.f,lineno:p.l,colno:p.c}); v.isTrusted=true; no2=!dispatch(g,v); }finally{ raising2=false; } }
  if(!no2) console.error(t+(e&&e.stack?'\n'+String(e.stack).split('\n').slice(1,12).join('\n'):'')); return true;
}
report=uncaught;
var broken=new Map(), brokenOn=false;
hide(g,{__dataText:function(u){ return http('GET',u,'','').body; }});
hide(g,{ __error:uncaught, __rejected:function(p,e,ok){
  if(ok){ if(broken.delete(p)) return; var v=new PromiseRejectionEvent('rejectionhandled',{promise:p,reason:e}); st(function(){ dispatch(g,v); },0); return; }
  broken.set(p,e); if(brokenOn) return; brokenOn=true;
  st(function(){ brokenOn=false; var l=Array.from(broken); broken.clear(); l.forEach(function(x){ var w=new PromiseRejectionEvent('unhandledrejection',{promise:x[0],reason:x[1],cancelable:true}); w.isTrusted=true; if(dispatch(g,w)){ var t; try{ t=textOf(x[1]); }catch(q){ t='?'; } console.error('Uncaught (in promise) '+t+(x[1]&&x[1].stack?'\n'+String(x[1].stack).split('\n').slice(1,8).join('\n'):'')); } }); },0);
}});
/* The text of an error comes before the places */
(function(){
  var d=Object.getOwnPropertyDescriptor(Error.prototype,'stack'); if(!d||!d.get) return;
  Object.defineProperty(Error.prototype,'stack',{configurable:true,get:function(){ var s=d.get.call(this); if(typeof s!=='string'||!/^ {4}at |^$/.test(s)) return s; var n; try{ n=this.name+(this.message?': '+this.message:''); }catch(e){ n='Error'; } return n+'\n'+s.replace(/\n$/,''); },set:d.set});
  Error.captureStackTrace=function(o){ var s=new Error().stack.split('\n'); s.splice(1,1); var n=o&&o.name?o.name+(o.message?': '+o.message:''):'Error'; s[0]=n; Object.defineProperty(o,'stack',{value:s.join('\n'),writable:true,configurable:true}); }; if(!('stackTraceLimit' in Error)) Error.stackTraceLimit=10;
})();
var hrefWas=g.location.href;

/* ---- documents that no window shows: DOMParser, createHTMLDocument, templates of frames */
var others=0;
class DocumentType{ constructor(n){ this.name=n; this.publicId=this.systemId=''; } get nodeType(){ return 10; } get nodeName(){ return this.name; } get parentNode(){ return doc; } get textContent(){ return null; } get nodeValue(){ return null; } get ownerDocument(){ return doc; } remove(){} cloneNode(){ return new DocumentType(this.name); } contains(n){ return n===this; } compareDocumentPosition(n){ return n===this?0:n===doc?10:4; } get nextSibling(){ return W(ROOT); } get previousSibling(){ return null; } get firstChild(){ return null; } get childNodes(){ return list([]); } }
var doctype=new DocumentType('html');
class HTMLDocument extends Document{ constructor(k){ if(k!==KEY) return doc.implementation.createHTMLDocument(''); super(); } } class XMLDocument extends Document{ constructor(k){ if(k!==KEY) return subDoc('application/xml'); super(); } }
Object.setPrototypeOf(doc,HTMLDocument.prototype);
getter(Document,'doctype',function(){ return this===doc?doctype:this.__dt||null; });
var SUB={
  get documentElement(){ return this.firstElementChild; }, get body(){ var r=this.documentElement; return r&&rawKids(r).find(function(n){ return n.localName==='body'; })||null; }, get head(){ var r=this.documentElement; return r&&rawKids(r).find(function(n){ return n.localName==='head'; })||null; }, get scrollingElement(){ return this.documentElement; },
  get title(){ var t=this.querySelector('title'); return t?t.textContent.trim():''; }, set title(v){ var t=this.querySelector('title'); if(!t){ t=doc.createElement('title'); if(this.head) this.head.appendChild(t); } t.textContent=v; }, get defaultView(){ return this.__win||null; }, get activeElement(){ return this.body; }, get cookie(){ return ''; }, set cookie(v){}, get styleSheets(){ return list([]); }, get readyState(){ return 'complete'; }, set readyState(v){}, get contentType(){ return this.__type; }, set contentType(v){}, get URL(){ return this.__url||g.location.href; }, get location(){ return null; }, get isConnected(){ return true; }, get doctype(){ return this.__dt||null; },
  getElementById(i){ i=String(i); return i?PARENT.querySelector.call(this,'#'+esc(i)):null; }, createTextNode(s){ return doc.createTextNode(s); }, append(){ for(var x of arguments) this.appendChild(x); },
  write(){ var s=Array.from(arguments).join(''); if(this.__open===undefined) this.open(); this.__open+=s; fillDoc(this,this.__open); }, writeln(s){ this.write(s+'\n'); }, open(){ Object.defineProperty(this,'__open',{value:'',writable:true,configurable:true}); return this; }, close(){ if(this.__open!==undefined) this.__open=undefined; }, hasFocus(){ return false; },
  createElement(t,o){ return hide(Document.prototype.createElement.call(doc,t,o),{__od:this}); },
  importNode(n,d){ return n.cloneNode(d); }, adoptNode(n){ if(n.parentNode) n.parentNode.removeChild(n); return n; }
};
(function(){ var P=Node.prototype, D2=Object.getOwnPropertyDescriptors(SUB); ['childNodes','firstChild','lastChild'].forEach(function(k){ D2[k]=Object.getOwnPropertyDescriptor(P,k); }); ['children','childElementCount','firstElementChild','lastElementChild'].forEach(function(k){ D2[k]=Object.getOwnPropertyDescriptor(PARENT,k); }); SUB=D2; })();
function subDoc(type,url){
  var h=D(4,0,0,'#fragment'), html=/html/.test(type), o=Object.create((type==='text/html'?HTMLDocument:XMLDocument).prototype,SUB); others++;
  Object.defineProperties(o,{__h:{value:h},__type:{value:type},__url:{value:url||'about:blank',writable:true},__dt:{value:html?new DocumentType('html'):null,writable:true},implementation:{value:doc.implementation},compatMode:{value:'CSS1Compat'},characterSet:{value:'UTF-8'},charset:{value:'UTF-8'},currentScript:{value:null},hidden:{value:true},visibilityState:{value:'hidden'},referrer:{value:''},designMode:{value:'off',writable:true}}); cache.set(h,o); return o;
}
getter(Node,'ownerDocument',function(){ if(!others) return doc; var n=this, p; while((p=n.parentNode)) n=p; return n instanceof Document?n:n.__od||doc; });
/* The tree lets go of html, head and body inside of an element, so they are made here */
function fillDoc(d,s){
  var r=d.documentElement, make=function(t){ return make0.call(doc,t); }, attrs=function(e,t){ var m=new RegExp('<'+t+'(\\s(?:"[^"]*"|\'[^\']*\'|[^>"\'])*)?>','i').exec(s); if(m&&m[1]){ var x=make('div'); x.innerHTML='<i'+m[1].replace(/\/\s*$/,'')+'></i>'; x=x.firstChild; x.getAttributeNames().forEach(function(n){ e.setAttribute(n,x.getAttribute(n)); }); } };
  while(d.firstChild) Node.prototype.removeChild.call(d,d.firstChild); r=make('html'); var h=make('head'), b=make('body'), t=make('div'), n, k; attrs(r,'html'); attrs(b,'body'); r.appendChild(h); r.appendChild(b); Node.prototype.insertBefore.call(d,r,null);
  k=/<\/head\s*>|<body[\s>]/i.exec(s); if(k){ t.innerHTML=s.slice(0,k.index).replace(/<!doctype[^>]*>/i,''); while((n=t.firstChild)) if(n instanceof Element||h.firstChild) h.appendChild(n); else n.remove(); t.innerHTML=s.slice(k.index).replace(/^<\/head\s*>/i,''); }
  else{ t.innerHTML=s.replace(/<!doctype[^>]*>/i,''); while((n=t.firstChild)&&(n instanceof Element?/^(title|meta|link|base|style|script|noscript|template)$/.test(n.localName):n instanceof Comment||(n instanceof Text&&!n.data.trim()))) if(n instanceof Text&&!h.firstChild) n.remove(); else h.appendChild(n); }
  n=t.firstChild; if(k&&n instanceof Text&&!n.data.trim()) n.remove(); while((n=t.firstChild)) b.appendChild(n); return d;
}
/* Elements of XML keep the letters of their names */
class XMLElement extends Element{
  get tagName(){ return D(14,this.__h); } get localName(){ return this.tagName.replace(/^.*:/,''); } get prefix(){ var t=this.tagName, i=t.indexOf(':'); return i>0?t.slice(0,i):null; } get namespaceURI(){ for(var e=this,p=this.prefix,v;e instanceof Element;e=e.parentNode){ v=e.getAttribute(p?'xmlns:'+p:'xmlns'); if(v!==null) return v; } return null; }
  getAttribute(n){ var v=D(15,this.__h,0,String(n)); return typeof v==='string'?v:null; } setAttribute(n,v){ D(16,this.__h,1,String(n),String(v)); domVer++; } removeAttribute(n){ D(17,this.__h,1,String(n)); domVer++; } getAttributeNode(n){ return this.hasAttribute(n)?new Attr(this,String(n)):null; }
  get outerHTML(){ return xmlText(this,true); } get innerHTML(){ return rawKids(this).map(function(n){ return xmlText(n,true); }).join(''); } set innerHTML(v){ while(this.firstChild) this.firstChild.remove(); var d=parseXml('<x>'+v+'</x>','application/xml'), n; while((n=d.documentElement.firstChild)) this.appendChild(n); }
  cloneNode(deep){ var n=xmlNode(this.tagName), s=this; s.getAttributeNames().forEach(function(k){ n.setAttribute(k,s.getAttribute(k)); }); if(deep) rawKids(s).forEach(function(c){ n.appendChild(c.cloneNode(true)); }); return n; }
}
function xmlNode(t){ var h=D(4,0,1,t), o=new XMLElement(KEY,h); cache.set(h,o); return o; }
/* Selectors know small letters only: names with capitals are looked for by hand */
var XQ={ getElementsByTagName(t){ var e=this; t=String(t); return kept(e,'x'+t,function(){ return live2(HTMLCollection,function(){ var a=[]; (function f(n){ rawKids(n).forEach(function(c){ if(c instanceof Element){ if(t==='*'||c.tagName===t) a.push(c); f(c); } }); })(e); return a; }); }); },
  getElementsByTagNameNS(ns,t){ return list(Array.from(this.getElementsByTagName('*')).filter(function(c){ return t==='*'||c.localName===t; })); }, querySelectorAll(s){ s=String(s); if(!/[A-Z]/.test(s)&&!/\\:/.test(s)) return PARENT.querySelectorAll.call(this,s); var out=new Set(), top=this; s.split(',').forEach(function(q){ var a=[top]; q.trim().replace(/\s*>\s*/g,' >').split(/\s+/).forEach(function(w){ var kid=w[0]==='>', m=/^([^\[#.:]*(?:\\:[\w-]+)?)(.*)$/.exec(kid?w.slice(1):w), t=m[1].replace(/\\/g,'')||'*', r=new Set(); a.forEach(function(n){ (kid?rawKids(n).filter(function(c){ return c instanceof Element&&(t==='*'||c.tagName===t); }):Array.from(n.getElementsByTagName(t))).forEach(function(c){ if(!m[2]||D(25,c.__h,0,m[2])>0) r.add(c); }); }); a=Array.from(r); }); a.forEach(function(n){ out.add(n); }); }); return list(Array.from(out)); }, querySelector(s){ return this.querySelectorAll(s)[0]||null; } };
patch(XMLElement,XQ); patch(XMLDocument,XQ); hide(XMLDocument.prototype,{ createElement:function(t){ return xmlNode(String(t)); }, createElementNS:function(ns,t){ var e=xmlNode(String(t)); if(ns) e.setAttribute(String(t).indexOf(':')>0?'xmlns:'+String(t).split(':')[0]:'xmlns',ns); return e; } });
var XE={amp:'&',lt:'<',gt:'>',quot:'"',apos:"'"};
function unxml(s){ return s.replace(/&(#x[0-9a-f]+|#\d+|\w+);/gi,function(m,e){ return e[0]==='#'?String.fromCodePoint(e[1]==='x'||e[1]==='X'?parseInt(e.slice(2),16):+e.slice(1)):e in XE?XE[e]:(function(){ throw new Error("Entity '"+e+"' not defined"); })(); }); }
function parseXml(s,type){
  var d=subDoc(type), cur=d, i=0, m, any=false, put=function(n){ Node.prototype.insertBefore.call(cur,n,null); }, svg=0; s=String(s).replace(/^\ufeff/,'');
  try{
    while(i<s.length){
      if(s[i]!=='<'){ m=s.indexOf('<',i); if(m<0) m=s.length; var t=s.slice(i,m); if(cur!==d) put(doc.createTextNode(unxml(t))); else if(t.trim()) throw new Error(any?'Extra content at the end of the document':"Start tag expected, '<' not found"); i=m; continue; }
      if(s.startsWith('<!--',i)){ m=s.indexOf('-->',i); if(m<0) throw new Error('Comment not terminated'); put(doc.createComment(s.slice(i+4,m))); i=m+3; continue; }
      if(s.startsWith('<![CDATA[',i)){ m=s.indexOf(']]>',i); if(m<0) throw new Error('CData section not finished'); put(doc.createTextNode(s.slice(i+9,m))); i=m+3; continue; }
      if(s[i+1]==='?'){ m=s.indexOf('?>',i); if(m<0) throw new Error('PI not finished'); i=m+2; continue; } if(s[i+1]==='!'){ var k=0; for(m=i;m<s.length;m++){ if(s[m]==='[') k++; else if(s[m]===']') k--; else if(s[m]==='>'&&!k) break; } i=m+1; continue; }
      if(s[i+1]==='/'){ m=s.indexOf('>',i); var n=s.slice(i+2,m).trim(); if(m<0||cur===d||cur.tagName!==n) throw new Error('Opening and ending tag mismatch: '+(cur===d?'':cur.tagName)+' and '+n); cur=cur.parentNode; i=m+1; continue; }
      var re=/<([^\s\/>=<]+)((?:\s+[^\s=\/>]+\s*=\s*(?:"[^"<]*"|'[^'<]*'))*)\s*(\/?)>/y; re.lastIndex=i; m=re.exec(s); if(!m) throw new Error('error parsing attribute name'); if(cur===d&&any) throw new Error('Extra content at the end of the document');
      var e=/svg/.test(type)||(type!=='text/xml'&&/xhtml/.test(type))?doc.createElementNS(/svg/.test(type)?'http://www.w3.org/2000/svg':'',m[1]):xmlNode(m[1]); m[2].replace(/([^\s=]+)\s*=\s*(?:"([^"]*)"|'([^']*)')/g,function(a,x,y,z){ e.setAttribute(x,unxml(y!==undefined?y:z)); return ''; }); put(e); any=true; i=re.lastIndex; if(!m[3]) cur=e;
    }
    if(cur!==d) throw new Error('Premature end of data in tag '+cur.tagName); if(!any) throw new Error('Document is empty');
  }catch(x){ d=subDoc(type); var r=xmlNode('html'), b=xmlNode('body'), pe=xmlNode('parsererror'); pe.appendChild(doc.createTextNode('This page contains the following errors:error on line '+(s.slice(0,i).split('\n').length)+' at column 1: '+x.message)); b.appendChild(pe); r.appendChild(b); Node.prototype.insertBefore.call(d,r,null); }
  return d;
}
function escXml(s,q){ s=String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/\u00a0/g,'\u00a0'); return q?s.replace(/"/g,'&quot;'):s; }
function xmlText(n,top){
  if(n instanceof Document) return rawKids(n).map(function(c){ return xmlText(c); }).join(''); if(n instanceof DocumentFragment) return rawKids(n).map(function(c){ return xmlText(c); }).join('');
  if(n instanceof Comment) return '<!--'+n.data+'-->'; if(n instanceof Text) return escXml(n.data); if(!(n instanceof Element)) return '';
  var x=n instanceof XMLElement, t=x?n.tagName:n.localName, s='<'+t, k=rawKids(n), names=n.getAttributeNames(); if(!x&&!top&&names.indexOf('xmlns')<0) s+=' xmlns="'+n.namespaceURI+'"'; names.forEach(function(a){ s+=' '+(a==='viewbox'?'viewBox':a)+'="'+escXml(n.getAttribute(a),true)+'"'; });
  if(!k.length) return s+(x||n instanceof SVGElement?'/>':/^(area|base|br|col|embed|hr|img|input|link|meta|source|track|wbr)$/.test(t)?' />':'></'+t+'>'); return s+'>'+k.map(function(c){ return xmlText(c,true); }).join('')+'</'+t+'>';
}
class XMLSerializer2{ serializeToString(n){ if(!(n instanceof Node)) throw new TypeError("Failed to execute 'serializeToString' on 'XMLSerializer': parameter 1 is not of type 'Node'."); if(n===doc) return '<!DOCTYPE html>'+xmlText(W(ROOT)); return (n instanceof HTMLDocument?'<!DOCTYPE html>':'')+xmlText(n); } }
class DOMParser2{ parseFromString(s,t){ t=String(t); if(t==='text/html') return fillDoc(subDoc(t,g.location.href),String(s)); if(!/^(text\/xml|application\/(xml|xhtml\+xml)|image\/svg\+xml)$/.test(t)) throw new TypeError("Failed to execute 'parseFromString' on 'DOMParser': The provided value '"+t+"' is not a valid enum value of type SupportedType."); return parseXml(s,t); } }
class DOMImplementation{ createHTMLDocument(t){ var d=fillDoc(subDoc('text/html'),''); if(t!==undefined) d.title=String(t); return d; } createDocument(ns,q){ var d=subDoc('application/xml'); if(q) Node.prototype.insertBefore.call(d,d.createElementNS(ns,q),null); return d; } createDocumentType(n){ return new DocumentType(n); } hasFeature(){ return true; } }
doc.implementation=new DOMImplementation();
Document.parseHTMLUnsafe=function(s){ return new DOMParser2().parseFromString(s,'text/html'); };
getter(HTMLTemplateElement,'content',function(){ if(!this.__ct){ var t=make0.call(doc,'div'), n, f=doc.createDocumentFragment(); t.innerHTML=this.innerHTML; while((n=t.firstChild)) f.appendChild(n); Object.defineProperty(this,'__ct',{value:f,writable:true,configurable:true}); } return this.__ct; });
(function(){ var ih=Object.getOwnPropertyDescriptor(Element.prototype,'innerHTML'), cl=Node.prototype.cloneNode; Object.defineProperty(HTMLTemplateElement.prototype,'innerHTML',{configurable:true,enumerable:true,get:function(){ return this.__ct?rawKids(this.__ct).map(function(n){ return n instanceof Element?n.outerHTML:n instanceof Comment?'<!--'+n.data+'-->':String(n.data).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;'); }).join(''):ih.get.call(this); },set:function(v){ if(this.__ct) this.__ct=null; ih.set.call(this,v); }});
  HTMLTemplateElement.prototype.cloneNode=function(d){ var n=cl.call(this,false); if(d&&this.__ct){ var f=this.__ct.cloneNode(true); Object.defineProperty(n,'__ct',{value:f,writable:true,configurable:true}); } else if(d) ih.set.call(n,ih.get.call(this)); return n; }; })();

/* ---- walking through a tree */
function NodeFilter(){ throw new TypeError('Illegal constructor'); } hide(NodeFilter,{FILTER_ACCEPT:1,FILTER_REJECT:2,FILTER_SKIP:3,SHOW_ALL:4294967295,SHOW_ELEMENT:1,SHOW_ATTRIBUTE:2,SHOW_TEXT:4,SHOW_CDATA_SECTION:8,SHOW_PROCESSING_INSTRUCTION:64,SHOW_COMMENT:128,SHOW_DOCUMENT:256,SHOW_DOCUMENT_TYPE:512,SHOW_DOCUMENT_FRAGMENT:1024});
function tryNode(w,n){ if(!(w.whatToShow/Math.pow(2,n.nodeType-1)&1)) return 3; var f=w.filter; return !f?1:typeof f==='function'?f(n):f.acceptNode(n); }
class TreeWalker{ constructor(r,w,f){ this.root=this.currentNode=r; this.whatToShow=w===undefined||w===null?4294967295:w>>>0; this.filter=f||null; }
  nextNode(){ var n=this.currentNode, r=1, c; for(;;){ while(r!==2&&(c=n.firstChild)){ n=c; r=tryNode(this,n); if(r===1) return this.currentNode=n; } for(c=null;n;n=n.parentNode){ if(n===this.root) return null; if((c=n.nextSibling)) break; } if(!c) return null; n=c; r=tryNode(this,n); if(r===1) return this.currentNode=n; } }
  previousNode(){ var n=this.currentNode, p, r; while(n!==this.root){ p=n.previousSibling; while(p){ n=p; r=tryNode(this,n); while(r!==2&&n.lastChild){ n=n.lastChild; r=tryNode(this,n); } if(r===1) return this.currentNode=n; p=n.previousSibling; } if(n===this.root||!n.parentNode) return null; n=n.parentNode; if(tryNode(this,n)===1) return this.currentNode=n; } return null; }
  parentNode(){ var n=this.currentNode; while(n&&n!==this.root){ n=n.parentNode; if(n&&tryNode(this,n)===1) return this.currentNode=n; } return null; }
  _kid(a,b){ var n=this.currentNode[a]; while(n){ var r=tryNode(this,n); if(r===1) return this.currentNode=n; if(r===3&&n[a]){ n=n[a]; continue; } while(n&&!n[b]){ n=n.parentNode; if(!n||n===this.root||n===this.currentNode) return null; } n=n&&n[b]; } return null; } firstChild(){ return this._kid('firstChild','nextSibling'); } lastChild(){ return this._kid('lastChild','previousSibling'); }
  _sib(a,b){ var n=this.currentNode; if(n===this.root) return null; for(;;){ var s=n[b]; while(s){ n=s; var r=tryNode(this,n); if(r===1) return this.currentNode=n; s=r===2||!n[a]?n[b]:n[a]; } n=n.parentNode; if(!n||n===this.root||tryNode(this,n)===1) return null; } } nextSibling(){ return this._sib('firstChild','nextSibling'); } previousSibling(){ return this._sib('lastChild','previousSibling'); } }
class NodeIterator{ constructor(r,w,f){ this.root=this.referenceNode=r; this.pointerBeforeReferenceNode=true; this.whatToShow=w===undefined||w===null?4294967295:w>>>0; this.filter=f||null; }
  nextNode(){ var n=this.referenceNode, b=this.pointerBeforeReferenceNode; for(;;){ if(b) b=false; else{ var c=n.firstChild; for(;!c&&n&&n!==this.root;n=n.parentNode) c=n.nextSibling; if(!c) return null; n=c; } if(tryNode(this,n)===1){ this.referenceNode=n; this.pointerBeforeReferenceNode=false; return n; } } }
  previousNode(){ var n=this.referenceNode, b=this.pointerBeforeReferenceNode; for(;;){ if(!b) b=true; else{ if(n===this.root) return null; var p=n.previousSibling; if(p){ while(p.lastChild) p=p.lastChild; n=p; } else n=n.parentNode; if(!n) return null; } if(tryNode(this,n)===1){ this.referenceNode=n; this.pointerBeforeReferenceNode=true; return n; } } } detach(){} }
patch(Document,{ createTreeWalker(r,w,f){ return new TreeWalker(r,w,f); }, createNodeIterator(r,w,f){ return new NodeIterator(r,w,f); }, createAttribute(n){ return new Attr(null,String(n).toLowerCase(),''); }, createAttributeNS(s,n){ return new Attr(null,String(n),''); }, createEvent(t){ var C={mouseevent:MouseEvent,mouseevents:MouseEvent,uievent:UIEvent,uievents:UIEvent,keyboardevent:KeyboardEvent,customevent:CustomEvent,messageevent:MessageEvent,event:Event,events:Event,htmlevents:Event}[String(t).toLowerCase()]; if(!C) throw no('createEvent','Document',"The provided event type ('"+t+"') is invalid.",'NotSupportedError'); return new C(''); },
  adoptNode(n){ if(n.parentNode) n.parentNode.removeChild(n); return n; }, get childNodes(){ return list([doctype,W(ROOT)]); }, get firstChild(){ return doctype; }, get lastModified(){ var d=new Date(P0+0), p=function(n){ return (n<10?'0':'')+n; }; return p(d.getMonth()+1)+'/'+p(d.getDate())+'/'+d.getFullYear()+' '+p(d.getHours())+':'+p(d.getMinutes())+':'+p(d.getSeconds()); }, get dir(){ return W(ROOT).dir; }, set dir(v){ W(ROOT).dir=v; }, get inputEncoding(){ return 'UTF-8'; }, get fullscreenElement(){ return null; }, get fullscreenEnabled(){ return false; }, get pictureInPictureEnabled(){ return false; }, get pointerLockElement(){ return null; }, get wasDiscarded(){ return false; }, get prerendering(){ return false; }, get timeline(){ return TL; }, get rootElement(){ return null; },
  caretRangeFromPoint(x,y){ var e=this.elementFromPoint(x,y); if(!e) return null; var r=doc.createRange(), t=rawKids(e).find(function(n){ return n instanceof Text; }); r.setStart(t||e,0); r.collapse(true); return r; }, caretPositionFromPoint(x,y){ var r=this.caretRangeFromPoint(x,y); return r&&{offsetNode:r.startContainer,offset:r.startOffset,getClientRect:function(){ return r.getBoundingClientRect(); }}; }, hasStorageAccess(){ return Promise.resolve(true); }, requestStorageAccess(){ return Promise.resolve(); }, exitPointerLock(){}, getAnimations(){ var a=[]; byTag(W(ROOT),'[style]').forEach(function(e){ a=a.concat(e.getAnimations()); }); return a; }, evaluate:xpathDoc.evaluate, prepend(){ throw no('prepend','Document','Only one element on document allowed.','HierarchyRequestError'); } });
var P0=Date.now(), TL={get currentTime(){ return g.performance.now(); }};

/* ---- style: colours are given back as rgb(), and wrong values are not taken */
var known=new Map();
function propKnown(k){ if(k.slice(0,2)==='--') return true; var v=known.get(k); if(v===undefined){ v=!!D(55,ROOT,0,k+': inherit',' ')||/^(?:-webkit-|border-|margin-|padding-|text-|font-|background-|animation-|transition-|mask|scroll-|overflow|column-|page-|break-|outline-|list-style|grid-|flex-|inset|place-|offset-|perspective|backface|image-|line-|hyphens|quotes|counter-|orphans|widows|zoom|ruby-|shape-|stroke|fill|marker|paint-order|tab-size|white-space|word-|writing-mode|clip|all$|contain|filter|rotate|scale|translate|src$|unicode-range|size$)/.test(k); known.set(k,v); } return v; }
function styleOk(k,v){ if(k.slice(0,2)==='--'||/var\(|^(inherit|initial|unset|revert|revert-layer)$/i.test(v)) return true; if(/(^|-)color$/.test(k)) return /^(currentcolor|transparent|auto)$/i.test(v)||typeof D(57,ROOT,0,v)==='string'; if(/^((min-|max-)?(width|height)|top|right|bottom|left|(margin|padding)(-\w+)?|font-size|border(-\w+)?-width|border-radius|gap|text-indent|letter-spacing)$/.test(k)&&/(^|\s)[-+]?(\d+\.?\d*|\.\d+)(?=\s|$)/.test(v.replace(/(^|\s)[-+]?0*\.?0+(?=\s|$)/g,'$1'))) return false; if(/^((min-|max-)?(width|height)|display|position)$/.test(k)) return !!D(55,ROOT,0,k+':'+v,' '); return true; }
var SIDES=['top','right','bottom','left'];
/* The parts of "background: url(a.png) no-repeat #fff" */
function bgPart(v,k){
  v=v.replace(/\s*!important$/,''); if(/^(inherit|initial|unset|revert)$/.test(v)) return v; if(v.search(/,(?![^(]*\))/)>=0) return '';
  var im=/(?:url|[a-z-]*gradient|image-set)\((?:[^()]|\([^()]*\))*\)/i.exec(v), s=im?v.replace(im[0],' '):v, w=s.replace(/\//g,' / ').match(/[\w-]+\([^)]*\)|[^\s]+/g)||[], c=w.find(function(x){ return !/^[-+.\d]|^\/$/.test(x)&&styleOk('background-color',x); }), n=w.indexOf('/'), len=/^(left|right|top|bottom|center|auto|cover|contain|calc\(.*|[-+]?[.\d]+[a-z%]*)$/i;
  if(k==='image') return im?im[0].replace(/^url\(\s*['"]?(.*?)['"]?\s*\)$/i,'url("$1")'):'none'; if(k==='color') return c||'initial';
  if(k==='repeat') return w.filter(function(x){ return /^(no-repeat|repeat(-x|-y)?|space|round)$/i.test(x); }).join(' ')||'repeat'; if(k==='attachment') return w.find(function(x){ return /^(fixed|local|scroll)$/i.test(x); })||'scroll';
  if(k==='size') return n<0?'auto':w.slice(n+1).filter(function(x){ return len.test(x); }).slice(0,2).join(' ')||'auto'; return (n<0?w:w.slice(0,n)).filter(function(x){ return len.test(x)&&!/^(auto|cover|contain)$/i.test(x); }).slice(0,2).join(' ')||'0% 0%';
}
function fromShort(o,k){ var m=/^(margin|padding)-(top|right|bottom|left)$/.exec(k), v; if(m&&(v=o.get(m[1]))){ v=v.replace(/\s*!important$/,'').split(/\s+(?![^(]*\))/); var i=SIDES.indexOf(m[2]); return v[i]!==undefined?v[i]:i===3?(v[1]!==undefined?v[1]:v[0]):v[0]; } if(k==='background-color'&&(v=o.get('background'))&&styleOk(k,v)) return v; if(/^background-(image|repeat|position|size|attachment|color)$/.test(k)&&(v=o.get('background'))) return bgPart(v,k.slice(11)); if(/^overflow-[xy]$/.test(k)&&(v=o.get('overflow'))){ v=v.split(/\s+/); return k==='overflow-x'?v[0]:v[1]||v[0]; } return ''; }
styleOf=function(el){
  var api=Object.create(CSSStyleDeclaration.prototype), F={
    setProperty:function(k,v,p){ k=String(k); if(k.slice(0,2)!=='--') k=k.toLowerCase(); var o=readStyle(el); if(v===''||v==null){ if(!o.delete(k)) return; } else{ v=String(v).trim(); if(!styleOk(k,v)) return; if(/!important$/i.test(v)) return; if(/color$/.test(k)&&/^(#|hsl|rgb)/i.test(v)){ var c=D(57,ROOT,0,v); if(typeof c==='string') v=c; } o.set(k,v+(p?' !'+p:'')); } writeStyle(el,o); },
    removeProperty:function(k){ var o=readStyle(el), v=o.get(k)||''; if(o.delete(k)) writeStyle(el,o); return v; },
    getPropertyValue:function(k){ var o=readStyle(el), v=(o.get(k)||'').replace(/\s*!important$/,'')||fromShort(o,k); if(v&&/color$/.test(k)&&/^(#|rgb|hsl)/i.test(v)){ var c=D(57,ROOT,0,v); if(typeof c==='string') return c; } return v; },
    getPropertyPriority:function(k){ return /!important$/.test(readStyle(el).get(k)||'')?'important':''; }, item:function(i){ return Array.from(readStyle(el).keys())[i]||''; }
  };
  return new Proxy(api,{
    get:function(t,k){ if(typeof k!=='string') return k===Symbol.iterator?function(){ return readStyle(el).keys(); }:t[k]; if(k in F) return F[k]; if(k==='cssText') return el.getAttribute('style')||''; if(k==='length') return readStyle(el).size; if(k==='parentRule') return null; if(k>=0) return F.item(+k)||undefined; if(k in api) return api[k]; k=kebab(k==='cssFloat'?'float':k); return propKnown(k)?F.getPropertyValue(k):undefined; },
    set:function(t,k,v){ if(k==='cssText') el.setAttribute('style',String(v)); else if(typeof k==='string') F.setProperty(kebab(k==='cssFloat'?'float':k),v); return true; },
    has:function(t,k){ return k in F||k in api||k==='cssText'||k==='length'||(typeof k==='string'&&propKnown(kebab(k==='cssFloat'?'float':k))); }
  });
};
class CSSStyleDeclaration{}
g.CSS.supports=function(k,v){ return !!(v===undefined?D(55,ROOT,0,/^\s*(\(|not|selector)/.test(k)?String(k):'('+k+')',null):D(55,ROOT,0,k+':'+v,' '))&&(v===undefined||styleOk(String(k),String(v))); };
g.CSS.registerProperty=NO;
CSSRule=class CSSRule{ constructor(t){ var i=t.indexOf('{'), h=t.slice(0,i<0?t.length:i).trim(), s=this; hide(s,{_t:t}); s.type=h[0]!=='@'?1:/^@media/.test(h)?4:/keyframes/.test(h)?7:/^@import/.test(t)?3:/^@font/.test(h)?5:/^@supports/.test(h)?12:0; s.parentStyleSheet=null; if(s.type===1||s.type===5){ if(s.type===1) s.selectorText=h; var e=make0.call(doc,'i'); D(16,e.__h,0,'style',t.slice(i+1,-1)); s.style=styleOf(e); } else if(s.type===4||s.type===12||(i>0&&!s.type)){ s.conditionText=h.replace(/^@\S+\s*/,''); if(s.type===4) s.media={mediaText:s.conditionText,length:1}; s.cssRules=rules(t.slice(i+1,-1)); } else if(s.type===7) s.name=h.replace(/^@\S+\s*/,''); }
  get cssText(){ if(this.type!==1) return this._t; var o=[]; readStyle({getAttribute:function(s){ return function(){ return s; }; }(this.style.cssText)}).forEach(function(v,k){ o.push(k+': '+v+';'); }); return this.selectorText+' { '+o.join(' ')+(o.length?' ':'')+'}'; } };
/* Rules are put in one by one by many pages: the text is split only once */
split=(function(f){ var last='', l=null; return function(t){ if(t!==last||!l){ l=f(t); last=t; } return l.slice(); }; })(split);

/* ---- what is computed: also for ::before, and with the short names */
var CNAMES='align-content align-items align-self animation-name appearance aspect-ratio backdrop-filter background-color background-image background-position background-repeat background-size border-bottom-color border-bottom-left-radius border-bottom-right-radius border-bottom-style border-bottom-width border-collapse border-left-color border-left-style border-left-width border-right-color border-right-style border-right-width border-top-color border-top-left-radius border-top-right-radius border-top-style border-top-width bottom box-shadow box-sizing clear clip-path color column-gap content cursor direction display fill filter flex-basis flex-direction flex-grow flex-shrink flex-wrap float font-family font-size font-style font-weight grid-template-columns grid-template-rows height justify-content left letter-spacing line-height list-style-type margin-bottom margin-left margin-right margin-top max-height max-width min-height min-width object-fit opacity order outline-color outline-style outline-width overflow-x overflow-y padding-bottom padding-left padding-right padding-top pointer-events position right row-gap stroke stroke-width text-align text-decoration-line text-indent text-overflow text-shadow text-transform top transform transition-delay transition-duration transition-property user-select vertical-align visibility white-space width word-break word-spacing writing-mode z-index'.split(' ');
function cval(h,k,ps){
  var r=function(n){ var v=D(33,h,ps,n); return typeof v==='string'?v:''; }, v=/^(margin|padding|inset|border-(width|style|color|radius)|gap|overflow|border|border-(top|right|bottom|left)|outline|flex|background)$/.test(k)?null:r(k), a;
  if(v===null){
    if(k==='gap'){ a=[r('row-gap'),r('column-gap')]; } else if(k==='overflow') a=[r('overflow-x')||'visible',r('overflow-y')||'visible']; else if(k==='flex') return r('flex-grow')+' '+r('flex-shrink')+' '+r('flex-basis'); else if(k==='background') return r('background-color')+' '+r('background-image'); else if(k==='outline') return r('outline-color')+' '+r('outline-style')+' '+r('outline-width');
    else if(k==='border') return r('border-top-width')+' '+r('border-top-style')+' '+r('border-top-color'); else if(/^border-(top|right|bottom|left)$/.test(k)) return r(k+'-width')+' '+r(k+'-style')+' '+r(k+'-color');
    else if(k==='border-radius') a=['top-left','top-right','bottom-right','bottom-left'].map(function(s){ return r('border-'+s+'-radius'); }); else a=SIDES.map(function(s){ return r(k==='inset'?s:k.slice(0,7)==='border-'?'border-'+s+k.slice(6):k+'-'+s); });
    if(a.length===4){ if(a[3]===a[1]){ a.pop(); if(a[2]===a[0]) a.pop(); } } if(a.length===2&&a[0]===a[1]) a.pop(); return a.join(' ');
  }
  if(k==='transform'&&v&&v!=='none') return new DOMMatrix(v).toString(); if(k==='content'&&ps&&(!v||v==='normal')) return 'none'; return v;
}
getComputedStyle=function(el,ps){
  if(!(el instanceof Element)) throw new TypeError("Failed to execute 'getComputedStyle' on 'Window': parameter 1 is not of type 'Element'."); var h=el.__h, p=ps?/before/.test(ps)?1:/after/.test(ps)?2:0:0, F={getPropertyValue:function(n){ return cval(h,String(n),p); },getPropertyPriority:function(){ return ''; },item:function(i){ return CNAMES[i]||''; },setProperty:function(){ throw no('setProperty','CSSStyleDeclaration','These styles are computed, and therefore read-only.','NoModificationAllowedError'); }};
  return new Proxy(Object.create(CSSStyleDeclaration.prototype),{ get:function(t,k){ if(typeof k!=='string') return k===Symbol.iterator?function(){ return CNAMES[Symbol.iterator](); }:t[k]; if(k in F) return F[k]; if(k==='length') return CNAMES.length; if(k>=0) return CNAMES[k]; if(k==='cssText') return ''; if(k in t) return t[k]; k=kebab(k==='cssFloat'?'float':k); return propKnown(k)?cval(h,k,p):undefined; }, has:function(t,k){ return typeof k==='string'&&(k in F||propKnown(kebab(k))); }, set:function(){ return true; } });
};
mm0=function(q){ return {matches:!!D(58,ROOT,0,String(q))}; };

/* ---- innerText as it is shown */
(function(){
  var BL=/^(block|flex|grid|table|list-item|flow-root|table-row|table-caption)$/;
  function text(e){
    var out='', nl=0, sp=false; function brk(n){ if(out&&n>nl) nl=n; sp=false; } function put(s){ if(!s) return; if(nl){ out=out.replace(/ +$/,'')+'\n'.repeat(nl); nl=0; } out+=s; }
    (function f(n,ws,up){ if(n instanceof Text){ var s=n.data; if(!/^pre/.test(ws)){ s=s.replace(/[\t\n\r\f ]+/g,' '); if(!out||nl||/[ \n]$/.test(out)) s=s.replace(/^ /,''); } if(up==='uppercase') s=s.toUpperCase(); else if(up==='lowercase') s=s.toLowerCase(); put(s); return; } if(!(n instanceof Element)) return; var t=n.localName; if(t==='br'){ if(nl){ put('\n'); } else out+='\n'; return; } if(/^(script|style|noscript|template|textarea|select|svg|iframe|canvas|video|audio)$/.test(t)) return;
      var d=D(33,n.__h,0,'display'); if(d==='none') return; if(D(33,n.__h,0,'visibility')==='hidden'){ return; } var b=n!==e&&BL.test(d), q=t==='p'?2:1, w=D(33,n.__h,0,'white-space')||ws, u=D(33,n.__h,0,'text-transform'); if(b) brk(q); if((d==='table-cell')&&n.previousElementSibling) put('\t'); rawKids(n).forEach(function(c){ f(c,w,u); }); if(b) brk(q); })(e,'normal','');
    return out.replace(/ +(\n|$)/g,'$1');
  }
  var it={get:function(){ return this.isConnected&&D(33,this.__h,0,'display')!=='none'?text(this):this.textContent; },set:function(v){ v=v==null?'':String(v); this.textContent=''; if(!/[\r\n]/.test(v)){ if(v) this.appendChild(doc.createTextNode(v)); return; } var f=doc.createDocumentFragment(); v.split(/\r\n|\r|\n/).forEach(function(l,i){ if(i) f.appendChild(doc.createElement('br')); if(l) f.appendChild(doc.createTextNode(l)); }); this.appendChild(f); }};
  getter(HTMLElement,'innerText',it.get,it.set); getter(HTMLElement,'outerText',it.get,function(v){ this.replaceWith(String(v)); });
})();

/* An element with a shadow tree inside is written without what this browser keeps in it */
(function(){
  var o=Object.getOwnPropertyDescriptor(Element.prototype,'outerHTML'), i=Object.getOwnPropertyDescriptor(Element.prototype,'innerHTML'), at=/ jgh="[^"]*"/;
  function out(n){ if(n.nodeType===8) return '<!--'+n.data+'-->'; if(n.nodeType!==1) return String(n.data).replace(/&/g,'&amp;').replace(/\u00a0/g,'&nbsp;').replace(/</g,'&lt;').replace(/>/g,'&gt;'); if(!n.querySelector('[jgh]')&&!n.__sr) return o.get.call(n); var c=D(19,D(36,n.__h,0),1).replace(at,''), e=c.lastIndexOf('</'); return e<0?c:c.slice(0,e)+Array.from(n.childNodes,out).join('')+c.slice(e); }
  Object.defineProperty(Element.prototype,'outerHTML',{configurable:true,enumerable:true,get:function(){ return shadows?out(this):o.get.call(this); },set:o.set});
  Object.defineProperty(Element.prototype,'innerHTML',{configurable:true,enumerable:true,get:function(){ return shadows&&(this.__sr||this.querySelector('[jgh]'))?Array.from(this.childNodes,out).join(''):i.get.call(this); },set:i.set});
})();

/* ---- observers of size and sight. They look again when the page has changed */
var sizes=[], seenVer=-1, looks=0;
function tick2(){ if(!looks) looks=si(function(){ if(!sizes.length&&!watchers.length){ g.clearInterval(looks); looks=0; return; } if(seenVer===domVer&&(++idle&7)) return; seenVer=domVer; if(watchers.length) look(); if(sizes.length) measure(); },50); }
var idle=0;
class ResizeObserverSize{ constructor(w,h){ this.inlineSize=w; this.blockSize=h; } } class ResizeObserverEntry{}
function px(h,k){ return parseFloat(D(33,h,0,k))||0; }
function measure(){ sizes.slice().forEach(function(o){ var l=[]; o._t.forEach(function(was,n){
  var b=box(n), pl=px(n.__h,'padding-left'), pt=px(n.__h,'padding-top'), w=n.isConnected?Math.max(0,b[2]-b[7]-b[9]-pl-px(n.__h,'padding-right')):0, h=n.isConnected?Math.max(0,b[3]-b[6]-b[8]-pt-px(n.__h,'padding-bottom')):0, key=w+' '+h+(was.b?' '+b[2]+' '+b[3]:''); if(was.k===key||(was.k===''&&!w&&!h&&!b[2]&&!b[3])) return; was.k=key;
  var e=new ResizeObserverEntry(); e.target=n; e.contentRect=new DOMRect(pl,pt,w,h); e.contentBoxSize=[new ResizeObserverSize(w,h)]; e.borderBoxSize=[new ResizeObserverSize(b[2],b[3])]; e.devicePixelContentBoxSize=e.contentBoxSize; l.push(e); }); if(l.length) try{ o._f.call(o,l,o); }catch(e){ report(e); } }); }
ResizeObserver=class ResizeObserver{ constructor(f){ if(typeof f!=='function') throw new TypeError("Failed to construct 'ResizeObserver': parameter 1 is not of type 'Function'."); hide(this,{_f:f,_t:new Map()}); } observe(n,o){ this._t.set(n,{k:' ',b:!!(o&&o.box==='border-box')}); if(sizes.indexOf(this)<0) sizes.push(this); st(measure,0); tick2(); } unobserve(n){ this._t.delete(n); } disconnect(){ this._t.clear(); var s=this; sizes=sizes.filter(function(x){ return x!==s; }); } };
class IntersectionObserverEntry{} getter(IntersectionObserverEntry,'isVisible',function(){ return false; });
IntersectionObserver=class IntersectionObserver{
  constructor(f,o){ o=o||{}; var t=[].concat(o.threshold===undefined?0:o.threshold).map(Number).sort(function(a,b){ return a-b; }), m=String(o.rootMargin||'0px').trim().split(/\s+/); if(t.some(function(v){ return !(v>=0&&v<=1); })) throw new RangeError("Failed to construct 'IntersectionObserver': Threshold values must be numbers between 0 and 1"); if(m.some(function(x){ return !/^-?[\d.]+(px|%)$|^0$/.test(x); })) throw new DOMException("Failed to construct 'IntersectionObserver': rootMargin must be specified in pixels or percent.",'SyntaxError'); m=[m[0],m[1]||m[0],m[2]||m[0],m[3]||m[1]||m[0]]; hide(this,{cb:f,t:new Map(),_m:m,_q:[]}); this.root=o.root||null; this.rootMargin=m.map(function(x){ return x==='0'?'0px':x; }).join(' '); this.thresholds=t.length?t:[0]; }
  observe(n){ if(this.t.has(n)) return; this.t.set(n,-1); if(watchers.indexOf(this)<0) watchers.push(this); st(look,20); tick2(); } unobserve(n){ this.t.delete(n); } disconnect(){ this.t.clear(); var s=this; watchers=watchers.filter(function(x){ return x!==s; }); } takeRecords(){ return this._q.splice(0); }
};
look=function(){ watchers.slice().forEach(function(o){
  var l=[], R=o.root instanceof Element?o.root.getBoundingClientRect():new DOMRect(0,0,g.innerWidth,g.innerHeight), m=o._m.map(function(x,i){ var v=parseFloat(x); return /%/.test(x)?v*(i&1?R.width:R.height)/100:v; }), rb=new DOMRect(R.left-m[3],R.top-m[0],R.width+m[1]+m[3],R.height+m[0]+m[2]);
  o.t.forEach(function(was,n){ var r=n.getBoundingClientRect(), x=Math.max(r.left,rb.left), y=Math.max(r.top,rb.top), X=Math.min(r.right,rb.right), Y=Math.min(r.bottom,rb.bottom), on=n.isConnected&&X>=x&&Y>=y&&(r.width>0||r.height>0||(n.offsetParent!==null&&D(33,n.__h,0,'display')!=='none')), a=r.width*r.height, q=on?(a?Math.min(1,(X-x)*(Y-y)/a):1):0, i=0; if(on){ while(i<o.thresholds.length&&q>=o.thresholds[i]) i++; if(!i) on=on&&o.thresholds[0]===0; } i=on||i?i+1:0;
    if(i===was) return; o.t.set(n,i); var e=new IntersectionObserverEntry(); Object.assign(e,{target:n,isIntersecting:on,intersectionRatio:q,boundingClientRect:r,intersectionRect:on?new DOMRect(x,y,X-x,Y-y):new DOMRect(0,0,0,0),rootBounds:rb,time:g.performance.now()}); l.push(e); });
  if(l.length) try{ o.cb.call(o,l,o); }catch(e){ report(e); } }); };
MutationObserver=class MutationObserver{ constructor(f){ hide(this,{cb:f,targets:[],queue:[]}); } observe(n,o){ o=Object.assign({},o); if((o.attributeFilter||o.attributeOldValue)&&o.attributes===undefined) o.attributes=true; if(o.characterDataOldValue&&o.characterData===undefined) o.characterData=true; if(!o.attributes&&!o.childList&&!o.characterData) throw new TypeError("Failed to execute 'observe' on 'MutationObserver': The options object must set at least one of 'attributes', 'characterData', or 'childList' to true."); this.targets=this.targets.filter(function(t){ return t.n!==n; }); this.targets.push({n:n,o:o}); if(observers.indexOf(this)<0) observers.push(this); } disconnect(){ this.targets=[]; this.queue=[]; var s=this; observers=observers.filter(function(x){ return x!==s; }); } takeRecords(){ var q=this.queue; this.queue=[]; return q; } };

/* ---- animations that can be stopped and moved */
(function(){
  var A=Element.prototype.animate; Element.prototype.animate=function(k,o){ var a=A.call(this,k,o); o=a.effect.getTiming(); hide(a,{_o:o,_at:g.performance.now(),_hold:null,_rate:1}); return a; };
  function show(a,paused){ if(!a._n) return; var o=a._o, d=Math.max(1,+o.duration||0), n=o.iterations===undefined?1:o.iterations, name='jga'+(++aniNo); a._n.textContent=a._n.textContent.replace(/@keyframes \S+?\{/,'@keyframes '+name+'{'); a._name=name; a._e.style.animation=name+' '+d/Math.abs(a._rate||1)+'ms '+(o.easing||'linear')+' '+((+o.delay||0)-a._t0())/Math.abs(a._rate||1)+'ms '+(n===Infinity?'infinite':n)+' '+(o.direction||'normal')+' '+(paused?'both':o.fill||'none')+(paused?' paused':''); }
  function clock(a){ g.clearTimeout(a._t); var o=a._o, n=o.iterations===undefined?1:o.iterations; if(n!==Infinity) a._t=st(function(){ a.finish(); },Math.max(0,((+o.delay||0)+(+o.duration||0)*n-a._t0())/Math.abs(a._rate||1))); }
  Object.assign(Animation.prototype,{}); hide(Animation.prototype,{ _t0:function(){ return this._hold!==null&&this._hold!==undefined?this._hold:(g.performance.now()-this._at)*(this._rate||1); },
    pause:function(){ if(this.playState!=='running'||!this._o) return; this._hold=this._t0(); this.playState='paused'; g.clearTimeout(this._t); show(this,true); }, play:function(){ if(this.playState!=='paused'||!this._o) return; this._at=g.performance.now()-this._hold/(this._rate||1); this._hold=null; this.playState='running'; show(this,false); clock(this); }, updatePlaybackRate:function(r){ this.playbackRate=r; } });
  getter(Animation,'currentTime',function(){ return this.playState==='idle'||!this._o?null:this.playState==='finished'?(+this._o.delay||0)+(+this._o.duration||0)*(this._o.iterations||1):this._t0(); },function(v){ if(!this._o||v===null||v===undefined) return; v=+v; if(this._hold!==null) this._hold=v; else this._at=g.performance.now()-v/(this._rate||1); show(this,this.playState==='paused'); if(this.playState==='running') clock(this); });
  getter(Animation,'playbackRate',function(){ return this._rate||1; },function(v){ if(!this._o||!v) return; var t=this._t0(); this._rate=+v; if(this._hold===null) this._at=g.performance.now()-t/v; if(this.playState==='running'){ show(this,false); clock(this); } });
})();
class KeyframeEffect{ constructor(t,k,o){ this.target=t; hide(this,{_k:k,_o:o}); } getKeyframes(){ return this._k; } getTiming(){ return typeof this._o==='number'?{duration:this._o}:this._o||{}; } }

/* ---- drawing text on a canvas with every font of the page */
(function(){
  var C=CanvasRenderingContext2D.prototype, fd=Object.getOwnPropertyDescriptor(C,'font'), W0={normal:400,bold:700,bolder:700,lighter:300};
  Object.defineProperty(C,'font',{configurable:true,enumerable:true,get:fd.get,set:function(v){ v=String(v).trim(); var m=/^(.*?)(-?[\d.]+)(px|pt|em|rem|%|vw)(?:\s*\/\s*\S+)?\s+(.+)$/i.exec(v); if(!m) return; fd.set.call(this,v); var w=/\b(normal|bold|bolder|lighter|[1-9]\d\d)\b(?!.*\b(bold|bolder|lighter|[1-9]\d\d)\b)/.exec(m[1]), n=w?W0[w[1]]||+w[1]:400; this._s[24]=n+(/italic|oblique/.test(m[1])?10000:0); this._v.fam=m[4]; }});
  C._do=function(k,p,q,n){ if(this._cid||this._s[31]) this._clipOn(); if((k===2||k===3)&&this._v.fam) p=this._v.fam+'\x01'+p; return cv(this._h,k,this._s,p,q,n||0); };
  var mt=C.measureText; C.measureText=function(t){ var f=this._v.fam, r; t=String(t).replace(/[\t\n\f\r]/g,' '); return mt.call(this,f?f+'\x01'+t:t); };
  hide(C,{createConicGradient:C.createConicGradient}); Object.defineProperty(C,'letterSpacing',{configurable:true,get:function(){ return this._v.letterSpacing; },set:function(v){ this._v.letterSpacing=String(v); }}); C.roundRect.length;
})();

/* ---- letters: what a person takes for one sign, and the order of letters with accents */
(function(){
  var S=g.Intl&&g.Intl.Segmenter; if(!S||!S.prototype) return; var seg=S.prototype.segment, re=/\r\n|(?:\p{RI}\p{RI}|(?:\p{Extended_Pictographic}|[^\p{M}])(?:[\p{M}\u200d\ufe0f\u{1f3fb}-\u{1f3ff}](?:(?<=\u200d)\p{Extended_Pictographic})?)*|\p{M}+)/gsu;
  S.prototype.segment=function(s){ s=String(s); var at=0, a, r, sent=this.o.granularity==='sentence'; if(this.o.granularity==='word') return seg.call(this,s); a=sent?s.match(/[^.!?。！？]+[.!?。！？]*\s*|[.!?。！？]+\s*/g)||[]:/[^\x00-\x7f\uac00-\ud7a3]|\r/.test(s)?s.match(re)||[]:Array.from(s); r=a.map(function(x){ var q={segment:x,index:at,input:s}; at+=x.length; return q; }); r.containing=function(i){ return r.find(function(q){ return i>=q.index&&i<q.index+q.segment.length; }); }; return r; };
})();
order=function(a,b,o){ if(a===b) return 0; var z=o&&o.sensitivity, u=/[^\x00-\x7f]/, s=function(x){ return (u.test(x)?x.normalize('NFD').replace(/[\u0300-\u036f]/g,''):x).toLowerCase(); }, x=s(a), y=s(b); if(x!==y) return x<y?-1:1; if(z==='base') return 0; var p=a.toLowerCase().normalize('NFC'), q=b.toLowerCase().normalize('NFC'); if(p!==q&&z!=='case') return p<q?-1:1; if(z==='accent') return 0; return a>b?-1:a<b?1:0; };

/* ---- values of fields that have a form of their own */
(function(){ var d=Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,'value'); getter(HTMLInputElement,'value',function(){ var t=this.getAttribute('type'); if((t==='checkbox'||t==='radio')&&!this.hasAttribute('value')) return 'on'; return d.get.call(this); },function(v){ v=v==null?'':String(v); var t=this.type, m;
  if(t==='date'){ m=/^(\d{4,})-(\d\d)-(\d\d)$/.exec(v); if(m){ var x=new Date(Date.UTC(+m[1],m[2]-1,+m[3])); if(x.getUTCMonth()!==m[2]-1||x.getUTCDate()!==+m[3]) v=''; } else v=''; } else if(t==='number'){ if(!/^-?(\d+\.?\d*|\.\d+)([eE][-+]?\d+)?$/.test(v)) v=''; } else if(t==='color'){ if(!/^#[0-9a-f]{6}$/i.test(v)) v='#000000'; else v=v.toLowerCase(); } else if(t==='checkbox'||t==='radio'){ this.setAttribute('value',v); return; } else if(!/^(hidden|file|submit|button|reset|image)$/.test(t)) v=v.replace(/[\r\n]/g,''); d.set.call(this,v); }); })();

/* ---- frames without an address of their own: scripts write into them, and take clean functions out of them */
function frameWin(f){ return f.__fw||(Object.defineProperty(f,'__fw',{value:(function(){
  var own=Object.create(null), d=fillDoc(subDoc('text/html'),f.getAttribute('srcdoc')||''), w, foreign=function(){ var s=f.getAttribute('src'); return !!s&&!/^(about:|javascript:)/i.test(s); }; Object.assign(own,{parent:g,top:g,frameElement:f,closed:false,length:0,name:f.getAttribute('name')||'',postMessage:NO,focus:NO,blur:NO,stop:NO,addEventListener:NO,removeEventListener:NO,location:{href:'about:blank',replace:function(u){ f.src=u; },assign:function(u){ f.src=u; },toString:function(){ return this.href; }}});
  w=new Proxy(own,{get:function(t,k){ if(k==='window'||k==='self'||k==='globalThis'||k==='frames') return w; if(k==='document'){ if(foreign()) throw no('document','Window','Blocked a frame from accessing a cross-origin frame.','SecurityError'); return d; } if(k in t) return t[k]; if(k==='innerWidth') return f.clientWidth; if(k==='innerHeight') return f.clientHeight; if(foreign()) return undefined; var v=g[k]; return typeof v==='function'&&!v.prototype?v.bind(g):v; },set:function(t,k,v){ t[k]=v; return true; },has:function(t,k){ return k in t||k in g; }});
  Object.defineProperty(d,'__win',{value:w}); return {w:w,d:d,x:foreign}; })(),configurable:true}),f.__fw); }
patch(HTMLIFrameElement,{ get contentWindow(){ return this.isConnected?frameWin(this).w:null; }, get contentDocument(){ if(!this.isConnected) return null; var f=frameWin(this); return f.x()?null:f.d; }, getSVGDocument(){ return null; } });
inserted=(function(f){ return function(n){ f(n); if(!(n instanceof Element)||!n.isConnected) return; var a=n.localName==='iframe'?[n]:n.firstChild?byTag(n,'iframe,script'):[]; a.forEach(function(x){ if(x.localName==='script'){ if(!x.__par) runScript(x); return; } if(x.__sent) return; x.__sent=true; st(function(){ dispatch(x,new Event('load')); },x.getAttribute('src')?400:0); }); }; })(inserted);
/* Scripts that came in as text (innerHTML) do not run */
(function(){ ['innerHTML'].forEach(function(k){ var d=Object.getOwnPropertyDescriptor(Element.prototype,k); Object.defineProperty(Element.prototype,k,{configurable:true,enumerable:true,get:d.get,set:function(v){ d.set.call(this,v); if(typeof v==='string'&&/<script/i.test(v)) byTag(this,'script').forEach(function(s){ s.__par=s.__ran=true; }); }}); }); })();

/* ---- events */
class EventEx{} 
patch(MouseEvent,{ get x(){ return this.clientX; }, get y(){ return this.clientY; }, get which(){ return this.type==='mousemove'&&!this.buttons?0:this.button+1; }, get layerX(){ return this.offsetX; }, get layerY(){ return this.offsetY; }, getModifierState(k){ return !!({Control:this.ctrlKey,Shift:this.shiftKey,Alt:this.altKey,Meta:this.metaKey})[k]; }, get movementX(){ return this.__mx||0; }, get movementY(){ return this.__my||0; }, initMouseEvent(t,b,c,v,d,sx,sy,cx,cy,ct,al,sh,me,bt,rt){ this.initEvent(t,b,c); Object.assign(this,{detail:d,screenX:sx,screenY:sy,clientX:cx,clientY:cy,ctrlKey:!!ct,altKey:!!al,shiftKey:!!sh,metaKey:!!me,button:bt||0,relatedTarget:rt||null}); } });
patch(KeyboardEvent,{ getModifierState(k){ return !!({Control:this.ctrlKey,Shift:this.shiftKey,Alt:this.altKey,Meta:this.metaKey})[k]; }, get location(){ return 0; } }); patch(PointerEvent,{ get width(){ return 1; }, get height(){ return 1; }, get pressure(){ return this.buttons?0.5:0; }, get tiltX(){ return 0; }, get tiltY(){ return 0; }, getCoalescedEvents(){ return [this]; }, getPredictedEvents(){ return []; } });
patch(CustomEvent,{ initCustomEvent(t,b,c,d){ this.initEvent(t,b,c); this.detail=d; } }); hide(Event,{NONE:0,CAPTURING_PHASE:1,AT_TARGET:2,BUBBLING_PHASE:3}); hide(Event.prototype,{NONE:0,CAPTURING_PHASE:1,AT_TARGET:2,BUBBLING_PHASE:3});
getter(MessageEvent,'lastEventId',function(){ return this._l||''; },function(v){ hide(this,{_l:v}); }); getter(MessageEvent,'ports',function(){ return []; });
class DataTransfer{ constructor(){ hide(this,{_d:{}}); this.dropEffect='none'; this.effectAllowed='all'; this.files=list([]); this.items=list([]); } get types(){ return Object.keys(this._d); } setData(t,v){ this._d[t==='text'?'text/plain':t]=String(v); } getData(t){ return this._d[t==='text'?'text/plain':t]||''; } clearData(t){ if(t) delete this._d[t]; else this._d={}; } setDragImage(){} }
class ClipboardEvent extends Event{ constructor(t,o){ super(t,o); this.clipboardData=o&&o.clipboardData||null; } } class BeforeUnloadEvent extends Event{} class PageTransitionEvent extends Event{ constructor(t,o){ super(t,o); this.persisted=!!(o&&o.persisted); } } class SecurityPolicyViolationEvent extends Event{} class AnimationPlaybackEvent extends Event{} class MediaQueryListEvent extends Event{ constructor(t,o){ super(t,o); this.media=o&&o.media||''; this.matches=!!(o&&o.matches); } }
'blur error focus load resize scroll'.split(' ').forEach(function(t){ delete HTMLElement.prototype['on'+t]; });
var ALLEV='abort animationcancel animationend animationiteration animationstart auxclick beforeinput beforetoggle blur cancel canplay canplaythrough change click close contextmenu copy cut cuechange dblclick drag dragend dragenter dragleave dragover dragstart drop durationchange emptied ended error focus focusin focusout formdata gotpointercapture input invalid keydown keypress keyup load loadeddata loadedmetadata loadstart lostpointercapture mousedown mouseenter mouseleave mousemove mouseout mouseover mouseup paste pause play playing pointercancel pointerdown pointerenter pointerleave pointermove pointerout pointerover pointerup progress ratechange reset resize scroll scrollend securitypolicyviolation seeked seeking select selectionchange selectstart slotchange stalled submit suspend timeupdate toggle transitioncancel transitionend transitionrun transitionstart volumechange waiting wheel'.split(' ');
(function(){
  EVENTS.forEach(function(t){ delete Element.prototype['on'+t]; });
  [HTMLElement,SVGElement].forEach(function(C){ ALLEV.forEach(function(t){ var k='on'+t; Object.defineProperty(C.prototype,k,{configurable:true,enumerable:true,get:function(){ if(this.__on&&k in this.__on) return this.__on[k]; var s=this.getAttribute(k), e=this; if(!s) return null; if(!this.__inl) hide(this,{__inl:{}}); if(!this.__inl[k]) try{ this.__inl[k]=new Function('event',t==='error'?s:s); }catch(x){ report(x); this.__inl[k]=NO; } return this.__inl[k]; },
    set:function(f){ if(!this.__on) Object.defineProperty(this,'__on',{value:{},enumerable:false}); this.__on[k]=typeof f==='function'||f&&f.handleEvent?f:null; if(heard) heard(this,t); }}); }); });
  handlers(Document,ALLEV.concat(['readystatechange','visibilitychange','fullscreenchange','pointerlockchange','DOMContentLoaded']).join(' '));
  ALLEV.concat('afterprint beforeprint beforeunload hashchange languagechange message messageerror offline online pagehide pageshow popstate rejectionhandled storage unhandledrejection unload'.split(' ')).forEach(function(t){ var k='on'+t; if(!(k in g)) Object.defineProperty(g,k,{value:null,writable:true,configurable:true,enumerable:true}); });
})();

/* ---- the small parts */
class URLPattern{ constructor(i,b){ var s=typeof i==='string'?i:null, o=s===null?i||{}:{}; if(s!==null){ var m=/^([a-z*:?+()]+:\/\/)?([^\/]*)?(\/[^?#]*)?(?:\?([^#]*))?(?:#(.*))?$/i.exec(s); if(m&&m[1]){ o={protocol:m[1].slice(0,-3),hostname:(m[2]||'*').replace(/:\d+$/,''),pathname:m[3]||'/',search:m[4],hash:m[5]}; } else{ m=/^([^?#]*)(?:\?([^#]*))?(?:#(.*))?$/.exec(s); o={pathname:m[1],search:m[2],hash:m[3]}; if(b){ var u=new URL(b); o.protocol=u.protocol.slice(0,-1); o.hostname=u.hostname; } } } var t=this; hide(t,{_r:{}}); ['protocol','hostname','port','pathname','search','hash','username','password'].forEach(function(k){ var p=t[k]=o[k]===undefined?'*':String(o[k]), n=[], c=0; t._r[k]={n:n,r:new RegExp('^'+p.replace(/\/?:(\w+)(\([^)]*\))?([?*+])?|\/?\*|\/?\{([^}]*)\}([?*+])?|[.+?^${}()|[\]\\]/g,function(a,id,re,mod,gr,gm){ var sl=a[0]==='/'?'\\/':''; if(id){ n.push(id); re=re||'([^\\/]+?)'; return mod==='?'?'(?:'+sl+re+')?':mod?sl+(mod==='*'?'(.*?)':'(.+?)'):sl+re; } if(a==='*'||a==='/*'){ n.push(String(c++)); return sl+'(.*)'; } if(gr!==undefined) return '(?:'+sl+gr.replace(/[.+?^$|[\]\\]/g,'\\$&')+')'+(gm||''); return '\\'+a; })+'$')}; }); }
  exec(i,b){ var u, o={inputs:[i]}, t=this, ok; try{ u=typeof i==='string'?new URL(i,b):null; }catch(e){ return null; } ok=Object.keys(t._r).every(function(k){ var v=u?u[k]:i&&i[k]||'', m; v=String(v); if(k==='protocol') v=v.replace(/:$/,''); if(k==='search') v=v.replace(/^\?/,''); if(k==='hash') v=v.replace(/^#/,''); m=t._r[k].r.exec(v); if(!m) return false; var q={}; t._r[k].n.forEach(function(n,j){ q[n]=m[j+1]; }); o[k]={input:v,groups:q}; return true; }); return ok?o:null; } test(i,b){ return !!this.exec(i,b); } }
class FontFace{ constructor(f,s,d){ d=d||{}; this.family=String(f); hide(this,{_s:s}); this.style=d.style||'normal'; this.weight=String(d.weight||'normal'); this.stretch=d.stretch||'normal'; this.unicodeRange=d.unicodeRange||'U+0-10FFFF'; this.display=d.display||'auto'; this.status='unloaded'; var t=this; hide(this,{_p:new Promise(function(a,b){ t._ok=a; t._no=b; })}); hide(this,{_ok:this._ok,_no:this._no}); this._p.catch(NO); if(s&&typeof s!=='string'){ hide(this,{_s:'url('+dataURL(new Blob([s],{type:'font/woff2'}))+')'}); this.load(); } }
  get loaded(){ return this._p; } load(){ var t=this; if(t.status!=='unloaded') return t._p; t.status='loading'; var m=/url\(\s*["']?([^"')]+)/.exec(t._s); if(!m){ st(function(){ t.status='loaded'; t._ok(t); },0); return t._p; } if(/^data:/i.test(m[1])){ st(function(){ t.status='loaded'; t._ok(t); },0); return t._p; } fetch(abs(m[1])).then(function(r){ if(!r.ok) throw 0; t.status='loaded'; t._ok(t); }).catch(function(){ t.status='error'; t._no(new DOMException('A network error occurred.','NetworkError')); }); return t._p; }
  _css(){ return '@font-face{font-family:"'+this.family.replace(/["\\]/g,'')+'";src:'+String(this._s).replace(/url\(\s*["']?([^"')]+)["']?\s*\)/g,function(a,u){ return 'url("'+abs(u)+'")'; })+';font-weight:'+this.weight+';font-style:'+this.style+';unicode-range:'+this.unicodeRange+'}'; } }
class FontFaceSet extends EventTarget{ constructor(){ super(); hide(this,{_l:new Set(),_n:null}); this.status='loaded'; } get size(){ return this._l.size; } get ready(){ var s=this; return Promise.all(Array.from(this._l,function(f){ return f.status==='loading'?f._p.catch(NO):0; })).then(function(){ return s; }); } _w(){ if(!this._n) hide(this,{_n:doc.createElement('style')}); this._n.textContent=Array.from(this._l,function(f){ return f._css(); }).join('\n'); if(!this._n.isConnected&&doc.head) doc.head.appendChild(this._n); } add(f){ this._l.add(f); if(f.status==='unloaded') f.load(); this._w(); return this; } delete(f){ var r=this._l.delete(f); if(r) this._w(); return r; } clear(){ this._l.clear(); this._w(); } has(f){ return this._l.has(f); } forEach(f,t){ this._l.forEach(function(x){ f.call(t,x,x,this); },this); } [Symbol.iterator](){ return this._l[Symbol.iterator](); } values(){ return this._l.values(); } check(){ return true; }
  load(f){ var m=/(?:px|pt|em|rem|%)(?:\/\S+)?\s+(.+)$/.exec(String(f)), n=m?m[1].split(',')[0].trim().replace(/^["']|["']$/g,''):''; var own=Array.from(this._l).filter(function(x){ return x.family===n; }); return own.length?Promise.all(own.map(function(x){ return x.load(); })):new Promise(function(ok){ st(function(){ var x=new FontFace(n,'local(x)'); x.status='loaded'; ok(n?[x]:[]); },30); }); } }
handlers(FontFaceSet,'loading loadingdone loadingerror'); Object.defineProperty(doc,'fonts',{value:new FontFaceSet(),configurable:true,enumerable:true});
class CacheX{ constructor(){ hide(this,{_m:new Map()}); } _k(r){ return new Request(r).url; } match(r){ var v=this._m.get(this._k(r)); return Promise.resolve(v&&v.clone()); } put(r,v){ this._m.set(this._k(r),v.clone()); return Promise.resolve(); } delete(r){ return Promise.resolve(this._m.delete(this._k(r))); } keys(){ return Promise.resolve(Array.from(this._m.keys(),function(u){ return new Request(u); })); } matchAll(){ return Promise.resolve(Array.from(this._m.values(),function(v){ return v.clone(); })); } add(r){ var c=this; return fetch(r).then(function(v){ if(!v.ok) throw new TypeError('Request failed'); return c.put(r,v); }); } addAll(l){ return Promise.all(Array.from(l,this.add,this)).then(NO); } }
var cacheMap=new Map(), caches={ open:function(n){ if(!cacheMap.has(n)) cacheMap.set(n,new CacheX()); return Promise.resolve(cacheMap.get(n)); },has:function(n){ return Promise.resolve(cacheMap.has(n)); },delete:function(n){ return Promise.resolve(cacheMap.delete(n)); },keys:function(){ return Promise.resolve(Array.from(cacheMap.keys())); },match:function(r){ return Array.from(cacheMap.values()).reduce(function(p,c){ return p.then(function(v){ return v||c.match(r); }); },Promise.resolve(undefined)); } };
var cookieStore=Object.assign(new EventTarget(),{ getAll:function(n){ n=n&&n.name||n; return Promise.resolve(doc.cookie.split(/;\s*/).filter(Boolean).map(function(c){ var i=c.indexOf('='); return {name:c.slice(0,i),value:c.slice(i+1)}; }).filter(function(c){ return n===undefined||c.name===n; })); },get:function(n){ return this.getAll(n).then(function(l){ return l[0]||null; }); },set:function(a,b){ var o=typeof a==='object'?a:{name:a,value:b}; doc.cookie=o.name+'='+o.value+';path='+(o.path||'/')+(o.expires?';expires='+new Date(+o.expires).toUTCString():'')+(o.domain?';domain='+o.domain:''); return Promise.resolve(); },delete:function(n){ doc.cookie=(n&&n.name||n)+'=;path=/;expires=Thu, 01 Jan 1970 00:00:00 GMT'; return Promise.resolve(); } });
var held=new Map(), locks={ request:function(n,o,f){ if(typeof o==='function'){ f=o; o={}; } var p=held.get(n); if(p&&o.ifAvailable) return Promise.resolve(f(null)); var r=(p||Promise.resolve()).then(function(){ return f({name:n,mode:o.mode||'exclusive'}); }), q=r.catch(NO); held.set(n,q); q.then(function(){ if(held.get(n)===q) held.delete(n); }); return r; },query:function(){ return Promise.resolve({held:Array.from(held.keys(),function(n){ return {name:n,mode:'exclusive'}; }),pending:[]}); } };
var scheduler={ postTask:function(f,o){ return new Promise(function(a,b){ st(function(){ try{ a(f()); }catch(e){ b(e); } },o&&o.delay||0); }); },yield:function(){ return new Promise(function(a){ st(a,0); }); } };
var trusted=function(n){ return ({[n]:class{ constructor(v){ hide(this,{_v:v}); } toString(){ return this._v; } toJSON(){ return this._v; } }})[n]; }, TH=trusted('TrustedHTML'), TS=trusted('TrustedScript'), TU=trusted('TrustedScriptURL');
var trustedTypes={ createPolicy:function(n,r){ r=r||{}; return {name:n,createHTML:function(s){ return new TH(String(r.createHTML?r.createHTML.apply(r,arguments):s)); },createScript:function(s){ return new TS(String(r.createScript?r.createScript.apply(r,arguments):s)); },createScriptURL:function(s){ return new TU(String(r.createScriptURL?r.createScriptURL.apply(r,arguments):s)); }}; },isHTML:function(x){ return x instanceof TH; },isScript:function(x){ return x instanceof TS; },isScriptURL:function(x){ return x instanceof TU; },emptyHTML:new TH(''),emptyScript:new TS(''),defaultPolicy:null };
class ElementInternals{ constructor(e){ hide(this,{_e:e}); this.states=new Set(); } setFormValue(v){ hide(this,{_v:v}); } setValidity(f,m){ hide(this,{_f:f,_g:m}); } get validity(){ return Object.assign({valid:!this._f||!Object.keys(this._f).length},this._f); } get validationMessage(){ return this._g||''; } checkValidity(){ return this.validity.valid; } reportValidity(){ return this.validity.valid; } get willValidate(){ return true; } get form(){ return this._e.closest('form'); } get shadowRoot(){ return this._e.__sr||null; } get labels(){ return list([]); } }
patch(HTMLElement,{ attachInternals(){ if(this.__ei) throw no('attachInternals','HTMLElement','ElementInternals for the specified element was already attached.','NotSupportedError'); var i=new ElementInternals(this); hide(this,{__ei:i}); return i; } });
class Touch{ constructor(o){ Object.assign(this,o); } }
(function(){
  var N=g.navigator, P=g.performance, deny=function(m,n){ return function(){ return Promise.reject(new DOMException(m,n)); }; };
  Object.assign(N,{ vendor:'Google Inc.', plugins:list([]), mimeTypes:list([]), pdfViewerEnabled:false, hardwareConcurrency:N.hardwareConcurrency||4, deviceMemory:4,
    mediaDevices:Object.assign(new EventTarget(),{enumerateDevices:function(){ return Promise.resolve([]); },getUserMedia:deny('Requested device not found','NotFoundError'),getDisplayMedia:deny('Permission denied','NotAllowedError'),getSupportedConstraints:function(){ return {}; }}),
    geolocation:{getCurrentPosition:function(a,b){ if(b) st(function(){ b({code:1,message:'User denied Geolocation',PERMISSION_DENIED:1,POSITION_UNAVAILABLE:2,TIMEOUT:3}); },0); },watchPosition:function(a,b){ this.getCurrentPosition(a,b); return 1; },clearWatch:NO},
    storage:{estimate:function(){ return Promise.resolve({quota:24*1048576,usage:0}); },persist:function(){ return Promise.resolve(false); },persisted:function(){ return Promise.resolve(false); },getDirectory:deny('not supported','SecurityError')}, locks:locks, connection:Object.assign(new EventTarget(),{effectiveType:'4g',rtt:50,downlink:10,saveData:false,onchange:null}),
    getBattery:function(){ return Promise.resolve(Object.assign(new EventTarget(),{charging:true,chargingTime:0,dischargingTime:Infinity,level:1})); }, mediaSession:{metadata:null,playbackState:'none',setActionHandler:NO,setPositionState:NO}, credentials:{get:function(){ return Promise.resolve(null); },create:deny('not supported','NotSupportedError'),store:function(){ return Promise.resolve(); },preventSilentAccess:function(){ return Promise.resolve(); }} });
  if(/Chrome\//.test(N.userAgent)){ var v=(/Chrome\/(\d+)/.exec(N.userAgent)||[])[1], b=[{brand:'Chromium',version:v},{brand:'JGBrowser',version:'6'},{brand:'Not/A)Brand',version:'8'}]; N.userAgentData={brands:b,mobile:false,platform:'Windows',getHighEntropyValues:function(){ return Promise.resolve({brands:b,mobile:false,platform:'Windows',platformVersion:'10.0.0',architecture:'x86',bitness:'64',model:'',uaFullVersion:v+'.0.0.0',fullVersionList:b}); },toJSON:function(){ return {brands:b,mobile:false,platform:'Windows'}; }}; }
  if(g.screen) Object.assign(g.screen,{colorDepth:24,pixelDepth:24});
  var et=P.getEntriesByType, ea=P.getEntries, t0=P.now(), done=0, nav=function(){ return {name:g.location.href,entryType:'navigation',type:'navigate',initiatorType:'navigation',startTime:0,duration:done,redirectCount:0,fetchStart:0,domainLookupStart:0,domainLookupEnd:0,connectStart:0,connectEnd:0,secureConnectionStart:0,requestStart:0,responseStart:1,responseEnd:t0,domInteractive:t0,domContentLoadedEventStart:t0,domContentLoadedEventEnd:t0,domComplete:done,loadEventStart:done,loadEventEnd:done,transferSize:0,encodedBodySize:0,decodedBodySize:0,nextHopProtocol:'http/1.1',workerStart:0,activationStart:0,toJSON:function(){ return Object.assign({},this); }}; }, paint=function(){ return ['first-paint','first-contentful-paint'].map(function(n){ return {name:n,entryType:'paint',startTime:t0,duration:0}; }); };
  add(g,'load',function(){ done=P.now(); }); P.getEntriesByType=function(t){ return t==='navigation'?[nav()]:t==='paint'?paint():et(t); }; P.getEntries=function(){ return [nav()].concat(paint(),ea()); };
  PerformanceObserver=class PerformanceObserver{ constructor(f){ hide(this,{_f:f}); } observe(o){ var s=this, l=[]; if(o&&o.buffered||o&&o.entryTypes) [].concat(o.type||o.entryTypes||[]).forEach(function(t){ l=l.concat(P.getEntriesByType(t)); }); if(l.length) st(function(){ if(!s._x) s._f({getEntries:function(){ return l; },getEntriesByType:function(t){ return l.filter(function(e){ return e.entryType===t; }); },getEntriesByName:function(n){ return l.filter(function(e){ return e.name===n; }); }},s); },0); } disconnect(){ hide(this,{_x:true}); } takeRecords(){ return []; } static get supportedEntryTypes(){ return ['mark','measure','navigation','paint']; } };
  try{ delete g.SharedArrayBuffer; }catch(e){}
})();
class Window extends EventTarget{ constructor(k){ throw new TypeError('Illegal constructor'); } } class Navigator{} class Location{} class History{} class Screen{} class Performance extends EventTarget{} class Storage{}
Object.defineProperty(Window.prototype,Symbol.toStringTag,{value:'Window',configurable:true}); Object.setPrototypeOf(g,Window.prototype); delete g.addEventListener; delete g.removeEventListener; delete g.dispatchEvent; try{ delete g[Symbol.toStringTag]; }catch(e){}
patch(EventTarget,{ addEventListener(t,f,o){ add(this==null||this===own0?g:this,t,f,o); }, removeEventListener(t,f,o){ del(this==null||this===own0?g:this,t,f,o); }, dispatchEvent(e){ if(!(e instanceof Event)) throw new TypeError("Failed to execute 'dispatchEvent' on 'EventTarget': parameter 1 is not of type 'Event'."); return dispatch(this==null||this===own0?g:this,e); } });
var own0=undefined;
[[g.navigator,Navigator],[g.location,Location],[g.history,History],[g.screen,Screen],[g.performance,Performance]].forEach(function(x){ if(x[0]) try{ Object.setPrototypeOf(x[0],x[1].prototype); }catch(e){} });

var G4=Object.assign({NodeList,HTMLCollection,HTMLOptionsCollection,HTMLFormControlsCollection,RadioNodeList,Attr,NamedNodeMap,URL,webkitURL:URL,URLSearchParams,DocumentType,HTMLDocument,XMLDocument,Document,XMLSerializer:XMLSerializer2,DOMParser:DOMParser2,DOMImplementation,TreeWalker,NodeIterator,NodeFilter,CSSStyleDeclaration,CSSRule,CSSStyleRule:CSSRule,getComputedStyle,ResizeObserver,ResizeObserverEntry,ResizeObserverSize,IntersectionObserver,IntersectionObserverEntry,MutationObserver,PerformanceObserver,KeyframeEffect,
  DataTransfer,ClipboardEvent,BeforeUnloadEvent,PageTransitionEvent,SecurityPolicyViolationEvent,AnimationPlaybackEvent,MediaQueryListEvent,URLPattern,FontFace,FontFaceSet,Cache:CacheX,caches,cookieStore,scheduler,trustedTypes,TrustedHTML:TH,TrustedScript:TS,TrustedScriptURL:TU,ElementInternals,Touch,Window,Navigator,Location,History,Screen,Performance,Storage,Text,Comment,DocumentFragment,reportError:uncaught,crossOriginIsolated:false,origin:g.location.origin||'null',opener:null,frameElement:null,status:'',screenX:0,screenY:0,screenLeft:0,screenTop:0,clientInformation:g.navigator,external:{},find:function(){ return false; },moveTo:NO,moveBy:NO,resizeTo:NO,resizeBy:NO,captureEvents:NO,releaseEvents:NO,chrome:{app:{}},SVGAnimatedString:function(){},SVGAnimatedLength:function(){}},more);
delete G4.HTMLUnknownElement; G4.HTMLUnknownElement=HTMLUnknownElement; pub(G4);
/* Names of the objects, and functions that look like built-in ones */
(function(){
  Object.getOwnPropertyNames(g).forEach(function(n){ var C; if(!/^[A-Z]/.test(n)) return; try{ C=Object.getOwnPropertyDescriptor(g,n).value; }catch(e){} if(typeof C==='function'&&C.fileName==='<dom>'){ if(C.name!==n&&!/^(webkitURL|WebKitCSSMatrix|CSSStyleRule|DOM\w+ReadOnly)$/.test(n)) try{ Object.defineProperty(C,'name',{value:n,configurable:true}); }catch(e){} if(C.prototype&&!Object.prototype.hasOwnProperty.call(C.prototype,Symbol.toStringTag)&&!/^(CSSRule|CSSStyleRule)$/.test(n)) try{ Object.defineProperty(C.prototype,Symbol.toStringTag,{value:n,configurable:true}); }catch(e){} } });
  var ts=Function.prototype.toString, f=function toString(){ var s=ts.call(this); return this.fileName==='<dom>'?'function '+(this.name||'')+'() { [native code] }':s; }; hide(Function.prototype,{toString:f});
  ['document','window','self','location','navigator','name','screen','history','parent','top','frames','length','innerWidth','innerHeight','scrollX','scrollY','localStorage','sessionStorage','fetch','setTimeout','setInterval','clearTimeout','clearInterval','requestAnimationFrame','cancelAnimationFrame','queueMicrotask','getComputedStyle','matchMedia','alert','confirm','prompt','performance','crypto','caches','indexedDB','customElements','postMessage','open','close','event'].forEach(function(k){ var d=Object.getOwnPropertyDescriptor(g,k); if(d&&d.configurable&&!d.enumerable){ d.enumerable=true; Object.defineProperty(g,k,d); } });
})();
/* :target follows the address */
function aim(){ var h=g.location.hash.slice(1); try{ h=decodeURIComponent(h); }catch(e){} D(56,ROOT,0,h); }
started=(function(f){ return function(){ f(); aim(); doc.querySelectorAll('iframe').forEach(function(x){ if(x.__sent) return; x.__sent=true; if(!x.hasAttribute('src')) st(function(){ dispatch(x,new Event('load')); },0); else add(g,'load',function(){ st(function(){ dispatch(x,new Event('load')); },300); },{once:true}); }); }; })(started);

/* Names of styles are asked for all the time */
kebab=(function(f){ var m=new Map(); return function(k){ var v=m.get(k); if(v===undefined) m.set(k,v=f(k)); return v; }; })(kebab);
/* The interfaces of objects that exist here, by the names of the standard. Pages ask for PluginArray, Navigator.prototype and so on
   without looking whether they are there. Only names of what the browser really has: no WebGL, USB or sound graph. */
(function(){
  var N=g.navigator, P=g.performance, def=Object.defineProperty, OP=Object.prototype, has=OP.hasOwnProperty;
  function make(n,B){ var C=has.call(g,n)&&g[n]; if(typeof C==='function') return C; C=B?class extends B{ constructor(k){ throw new TypeError('Illegal constructor'); } }:class{ constructor(k){ throw new TypeError('Illegal constructor'); } }; def(C,'name',{value:n,configurable:true}); def(C.prototype,Symbol.toStringTag,{value:n,configurable:true}); pub({[n]:C}); return C; }
  /* moves what one object has to its interface: functions as they are, values as getters. on...: can be set */
  function adopt(n,o,B,keep){
    var C=make(n,B), p=C.prototype; if(!o) return;
    Reflect.ownKeys(o).forEach(function(k){
      var d=Reflect.getOwnPropertyDescriptor(o,k); if(!d.configurable||typeof k!=='string'||/^\d|^_/.test(k)||keep&&keep.test(k)) return;
      if(k==='length'&&Array.isArray(o)) return;
      if(typeof d.value==='function'&&!/^on/.test(k)) def(p,k,{value:d.value,writable:true,enumerable:true,configurable:true});
      else if(d.get||d.set) def(p,k,{get:d.get,set:d.set,enumerable:true,configurable:true});
      else{ var v=d.value, s=/^on/.test(k)||k==='metadata'||k==='playbackState'||k==='scrollRestoration'; if(s) return; def(p,k,{get:function(){ return v; },set:undefined,enumerable:true,configurable:true}); def(Reflect.getOwnPropertyDescriptor(p,k).get,'name',{value:'get '+k,configurable:true}); }
      delete o[k];
    });
    Object.setPrototypeOf(o,p); return o;
  }
  /* a list without entries, not an Array */
  function empty(n,m){ var o={}, C=make(n), p=C.prototype; def(p,'length',{get:function length(){ return 0; },enumerable:true,configurable:true}); def(p,Symbol.iterator,{value:Array.prototype[Symbol.iterator],writable:true,configurable:true}); m.forEach(function(k){ def(p,k,{value:k==='refresh'?function(){}:function(){ return null; },writable:true,enumerable:true,configurable:true}); def(p[k],'name',{value:k,configurable:true}); }); Object.setPrototypeOf(o,p); return o; }
  N.plugins=empty('PluginArray',['item','namedItem','refresh']); N.mimeTypes=empty('MimeTypeArray',['item','namedItem']);
  ['Plugin','MimeType','PermissionStatus','BatteryManager','GeolocationPosition','GeolocationCoordinates','GeolocationPositionError','DOMRectList','TimeRanges','MediaError','IdleDeadline','HTMLAllCollection','MediaList','CSSRuleList','StyleSheetList','LockManager','Lock'].forEach(function(n){ make(n,/Status|Battery/.test(n)?EventTarget:undefined); });
  N.productSub='20030107'; N.vendorSub=''; if(!N.getGamepads) N.getGamepads=function getGamepads(){ return [null,null,null,null]; };
  adopt('Permissions',N.permissions); (function(p,q){ p.query=function query(o){ return q.call(this,o).then(function(r){ Object.setPrototypeOf(r,PermissionStatus.prototype); return r; }); }; })(Permissions.prototype,Permissions.prototype.query);
  (function(q){ N.getBattery=function getBattery(){ return q.call(N).then(function(r){ Object.setPrototypeOf(r,BatteryManager.prototype); return r; }); }; })(N.getBattery);
  adopt('Geolocation',N.geolocation); adopt('MediaDevices',N.mediaDevices,EventTarget); adopt('StorageManager',N.storage); adopt('LockManager',N.locks); adopt('NetworkInformation',N.connection,EventTarget);
  adopt('MediaSession',N.mediaSession); adopt('CredentialsContainer',N.credentials); adopt('Clipboard',N.clipboard,EventTarget); adopt('UserActivation',N.userActivation); adopt('NavigatorUAData',N.userAgentData);
  if(g.screen){ adopt('ScreenOrientation',g.screen.orientation,EventTarget); g.screen.isExtended=false; adopt('Screen',g.screen); }
  if(!g.MediaMetadata) pub({MediaMetadata:class MediaMetadata{ constructor(o){ o=o||{}; this.title=String(o.title||''); this.artist=String(o.artist||''); this.album=String(o.album||''); this.artwork=o.artwork||[]; } }});
  adopt('External',g.external); adopt('PerformanceTiming',P.timing); adopt('PerformanceNavigation',P.navigation);
  /* entries of the performance list */
  (function(){
    var E=make('PerformanceEntry'), K={mark:make('PerformanceMark',E),measure:make('PerformanceMeasure',E),navigation:make('PerformanceNavigationTiming',make('PerformanceResourceTiming',E)),resource:g.PerformanceResourceTiming,paint:make('PerformancePaintTiming',E)}, js=function toJSON(){ return Object.assign({},this); };
    function kind(e){ if(e&&typeof e==='object'&&Object.getPrototypeOf(e)===OP){ delete e.toJSON; Object.setPrototypeOf(e,(K[e.entryType]||E).prototype); } return e; }
    def(E.prototype,'toJSON',{value:js,writable:true,enumerable:true,configurable:true});
    ['getEntries','getEntriesByType','getEntriesByName'].forEach(function(k){ var f=P[k]; P[k]={[k]:function(a,b){ return f.call(P,a,b).map(kind); }}[k]; }); ['mark','measure'].forEach(function(k){ var f=P[k]; P[k]={[k]:function(a,b,c){ return kind(f.call(P,a,b,c)); }}[k]; });
  })();
  adopt('Performance',P,EventTarget); adopt('Navigator',N,undefined,/^clipboard$|^userAgent$/);
  ['locationbar','menubar','personalbar','scrollbars','statusbar','toolbar'].forEach(function(k){ if(!(k in g)) pub({[k]:adopt('BarProp',{visible:true})}); });
  /* Storage.prototype.setItem.call(localStorage,...) */
  (function(){
    var p=make('Storage').prototype, own=new Map(); [g.localStorage,g.sessionStorage].forEach(function(s){ if(!s) return; var f={}; ['getItem','setItem','removeItem','clear','key'].forEach(function(k){ f[k]=s[k]; }); own.set(s,f); });
    ['getItem','setItem','removeItem','clear','key'].forEach(function(k){ def(p,k,{value:{[k]:function(a,b){ var f=own.get(this); if(!f) throw new TypeError('Illegal invocation'); return k==='setItem'?f[k](a,b):f[k](a); }}[k],writable:true,enumerable:true,configurable:true}); });
    own.forEach(function(f,s){ try{ Object.setPrototypeOf(s,p); }catch(e){} });
  })();
  /* kinds that are made in many places: known by what they have */
  function kinds(n,B,f){ var C=make(n,B); if(!has.call(C,Symbol.hasInstance)) def(C,Symbol.hasInstance,{value:function(o){ return o!==null&&typeof o==='object'&&(OP.isPrototypeOf.call(C.prototype,o)||!!f(o)); },configurable:true}); }
  kinds('FileList',undefined,function(o){ return Array.isArray(o)&&typeof o.item==='function'&&o.length>0&&o[0] instanceof File; });
  kinds('MutationRecord',undefined,function(o){ return 'addedNodes' in o&&'target' in o&&'type' in o; });
  kinds('TextMetrics',undefined,function(o){ return typeof o.width==='number'&&'actualBoundingBoxAscent' in o; });
  kinds('ValidityState',undefined,function(o){ return typeof o.valid==='boolean'; });
  kinds('StyleSheet',undefined,function(o){ return typeof CSSStyleSheet==='function'&&o instanceof CSSStyleSheet; });
  Object.setPrototypeOf(DSP,make('DOMStringMap').prototype);
  if(!('srcElement' in Event.prototype)) def(Event.prototype,'srcElement',{get:function srcElement(){ return this.target; },set:function(v){},enumerable:true,configurable:true});
  if(!('minLength' in HTMLInputElement.prototype)) [HTMLInputElement,HTMLTextAreaElement].forEach(function(C){ def(C.prototype,'minLength',{get:function(){ var v=parseInt(this.getAttribute('minlength'),10); return v>=0?v:-1; },set:function(v){ this.setAttribute('minlength',v); },enumerable:true,configurable:true}); });
  /* functions without a name */
  [doc,N,P,g.history,g.location].concat(Object.getOwnPropertyNames(g).map(function(n){ if(!/^[A-Z]/.test(n)) return; var d=Object.getOwnPropertyDescriptor(g,n); return d&&typeof d.value==='function'?d.value.prototype:undefined; })).forEach(function(o){ if(o) Object.getOwnPropertyNames(o).forEach(function(k){ var d=Object.getOwnPropertyDescriptor(o,k), f=d&&d.value; if(typeof f==='function'&&f.name===''&&f.fileName==='<dom>') def(f,'name',{value:k,configurable:true}); }); });
})();
