/* js_dom5.js - fifth part of js_dom.js: form controls as in the big browsers: values, lists, what a click does, sending a form */

/* ---- values. The page engine keeps them (operations 26 to 31); here they get the form that the kind of control wants */
var UNTYPED=/^(hidden|file|submit|button|reset|image|checkbox|radio)$/, KINDS=/^(hidden|text|search|tel|url|email|password|date|month|week|time|datetime-local|number|range|color|checkbox|radio|file|submit|image|reset|button)$/;
getter(HTMLInputElement,'type',function(){ var t=(this.getAttribute('type')||'').toLowerCase(); return KINDS.test(t)?t:'text'; },function(v){ this.setAttribute('type',v); });
(function(){
  var d=Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,'value');
  function range(e,v){ var lo=parseFloat(e.getAttribute('min')), hi=parseFloat(e.getAttribute('max')), n=parseFloat(v); if(isNaN(lo)) lo=0; if(isNaN(hi)) hi=100; if(isNaN(n)) n=hi<lo?lo:(lo+hi)/2; return String(Math.max(lo,Math.min(Math.max(lo,hi),n))); }
  getter(HTMLInputElement,'value',function(){ var v=d.get.call(this), t=this.type; if(t==='range') return range(this,v); if(t==='number'&&v&&isNaN(+v)) return ''; if(t==='checkbox'||t==='radio'||t==='file') return t==='file'?'':v; return v; },
    function(v){ if(this.type==='range') v=range(this,v===null?'':v); if(this.type==='file'){ if(v!==''&&v!==null) throw no('set value','HTMLInputElement','This input element accepts a filename, which may only be programmatically set to the empty string.','InvalidStateError'); return; } d.set.call(this,v===null?'':String(v)); });
  var v0=Object.getOwnPropertyDescriptor(HTMLTextAreaElement.prototype,'value');
  getter(HTMLTextAreaElement,'value',function(){ var v=v0.get.call(this); return v.indexOf('\r')<0?v:v.replace(/\r\n?/g,'\n'); },function(v){ v0.set.call(this,v===null?'':String(v).replace(/\r\n?/g,'\n')); });
  getter(HTMLTextAreaElement,'defaultValue',function(){ return this.textContent; },function(v){ this.textContent=v; });
  getter(HTMLTextAreaElement,'textLength',function(){ return this.value.length; });
  var val=Object.getOwnPropertyDescriptor(Control.prototype,'validity').get;
  getter(HTMLInputElement,'validity',function(){ var r=val.call(this), s=parseFloat(this.getAttribute('step')), b=parseFloat(this.getAttribute('min')), v=this.value, q; if(/^(number|range)$/.test(this.type)&&v&&this.getAttribute('step')!=='any'){ if(!(s>0)) s=1; if(isNaN(b)) b=parseFloat(this.getAttribute('value'))||0; q=(+v-b)/s; r.stepMismatch=Math.abs(q-Math.round(q))>1e-7*Math.max(1,Math.abs(q)); if(r.stepMismatch) r.valid=false; } return r; });
})();
getter(Control,'labels',function(){ var e=this; if(e.type==='hidden') return null; return kept(e,'l',function(){ return live2(LiveNodeList,function(){ return byTag(W(ROOT),'label').filter(function(l){ return l.control===e; }); }); }); });
var LABELED='button,input:not([type="hidden"]),meter,output,progress,select,textarea';
getter(HTMLLabelElement,'control',function(){ var f=this.getAttribute('for'), e; if(f===null) return this.querySelector(LABELED); e=doc.getElementById(f); return e&&e.matches(LABELED)?e:null; });
getter(HTMLLabelElement,'form',function(){ var c=this.control; return c&&c.form||null; });
getter(TAGS.output,'type',function(){ return 'output'; }); getter(TAGS.fieldset,'type',function(){ return 'fieldset'; }); getter(TAGS.fieldset,'elements',function(){ var f=this; return kept(f,'e',function(){ return live2(HTMLFormControlsCollection,function(){ return byTag(f,'input,select,textarea,button,fieldset,output,object'); }); }); });
[TAGS.output,TAGS.fieldset,TAGS.object].forEach(function(C){ getter(C,'form',Object.getOwnPropertyDescriptor(Control.prototype,'form').get); patch(C,{ checkValidity(){ return true; }, reportValidity(){ return true; }, setCustomValidity(){}, get willValidate(){ return false; }, get validationMessage(){ return ''; } }); });
function oneOf(C,k,a,l,none,bad){ getter(C,k,function(){ var v=this.getAttribute(a); if(v===null) return none; v=v.toLowerCase(); return l.indexOf(v)<0?bad:v; },function(v){ this.setAttribute(a,v); }); }
var ENC='application/x-www-form-urlencoded', ENCS=[ENC,'multipart/form-data','text/plain'];
oneOf(HTMLFormElement,'method','method',['get','post','dialog'],'get','get'); ['enctype','encoding'].forEach(function(k){ oneOf(HTMLFormElement,k,'enctype',ENCS,ENC,ENC); }); oneOf(HTMLFormElement,'autocomplete','autocomplete',['on','off'],'on','on');
oneOf(HTMLButtonElement,'type','type',['submit','reset','button'],'submit','submit'); [HTMLButtonElement,HTMLInputElement].forEach(function(C){ oneOf(C,'formMethod','formmethod',['get','post','dialog'],'','get'); getter(C,'formAction',function(){ var v=this.getAttribute('formaction'); return v?abs(v,this):doc.URL; },function(v){ this.setAttribute('formaction',v); }); });
getter(HTMLFormElement,'action',function(){ var v=this.getAttribute('action'); return v?abs(v,this):doc.URL; },function(v){ this.setAttribute('action',v); });

/* ---- lists. In a list of one the engine knows which option is chosen; where several can be chosen the attribute tells it */
var optSel=Object.getOwnPropertyDescriptor(HTMLOptionElement.prototype,'selected');
getter(HTMLOptionElement,'selected',function(){ var s=this.closest('select'); return s&&!s.multiple?s.selectedIndex===this.index:this.hasAttribute('selected'); },
  function(v){ var s=this.closest('select'); if(!s||s.multiple) this.toggleAttribute('selected',!!v); else if(v) s.selectedIndex=this.index; else if(s.selectedIndex===this.index) s.selectedIndex=Math.max(0,byTag(s,'option').findIndex(function(o){ return !o.disabled; })); });
getter(HTMLOptionElement,'label',function(){ var l=this.getAttribute('label'); return l?l:this.text; },function(v){ this.setAttribute('label',v); });
(function(){
  var d=Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype,'value'), i=Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype,'selectedIndex'), all=function(s){ return byTag(s,'option'); };
  getter(HTMLSelectElement,'selectedIndex',function(){ return this.multiple?all(this).findIndex(function(o){ return o.hasAttribute('selected'); }):i.get.call(this); },function(v){ v=v|0; if(this.multiple) all(this).forEach(function(o,k){ o.toggleAttribute('selected',k===v); }); else i.set.call(this,v); });
  getter(HTMLSelectElement,'value',function(){ var o=all(this)[this.selectedIndex]; return o?o.value:''; },function(v){ v=String(v); this.selectedIndex=all(this).findIndex(function(o){ return o.value===v; }); });
  reflect(HTMLSelectElement,'n:size');
})();
g.Option=function Option(t,v,ds,s){ var o=doc.createElement('option'); if(t!==undefined&&t!=='') o.textContent=String(t); if(v!==undefined) o.setAttribute('value',v); if(ds||s) o.setAttribute('selected',''); return o; }; g.Option.prototype=HTMLOptionElement.prototype;

/* ---- what a click does */
function active(){ var a=doc.activeElement; return a&&a!==doc.body?a:null; }
function off(e){ return e instanceof Element&&/^(button|input|select|textarea)$/.test(e.localName)&&D(25,e.__h,0,':disabled')>0; }
function ticks(e){ return e instanceof HTMLInputElement&&(e.type==='checkbox'||e.type==='radio'); }
/* A box is changed before its handlers run, and changed back if one of them does not want it */
function tick(e,send){
  var was=e.checked, mid=e.indeterminate, r=e.type==='radio', other=r&&!was?byTag(e.form||W(ROOT),'input').find(function(x){ return x!==e&&x.type==='radio'&&x.name===e.name&&x.form===e.form&&x.checked; }):null;
  e.checked=r||!was; if(!r&&mid) e.indeterminate=false;
  if(!send()){ if(r&&other) other.checked=true; else e.checked=was; if(mid) e.indeterminate=true; return false; }
  if(e.isConnected&&was!==(r||!was)){ var i=new Event('input',{bubbles:true,composed:true}), c=new Event('change',{bubbles:true}); i.isTrusted=c.isTrusted=true; dispatch(e,i); dispatch(e,c); }
  return true;
}
Object.defineProperty(HTMLInputElement.prototype,'indeterminate',{configurable:true,enumerable:true,get:function(){ return !!this.__mid; },set:function(v){ hide(this,{__mid:!!v}); }});
var busyLabel=false;
function labelOf(n){ var l=n.closest('label'), c=l&&l.control; if(!c||c===n||c.contains(n)) return null; for(var e=n;e&&e!==l;e=e.parentElement) if(/^(a|button|input|select|textarea)$/.test(e.localName)) return null; return off(c)?null:c; }
HTMLElement.prototype.click=function(){
  if(off(this)||this.__clicking) return; var e=this, by, c, f; hide(e,{__clicking:true});
  try{
    var go=function(){ return dispatch(e,new PointerEvent('click',{bubbles:true,cancelable:true,composed:true,view:g})); };
    if(ticks(e)){ tick(e,go); return; } if(!go()) return;
    if(!busyLabel&&(c=labelOf(e))){ busyLabel=true; try{ c.click(); }finally{ busyLabel=false; } return; }
    by=e.closest('a[href],button,input,summary'); if(!by) return;
    if(by.localName==='a'){ if(/^\s*javascript:/i.test(by.getAttribute('href'))){ c=by.getAttribute('href').replace(/^\s*javascript:/i,''); try{ c=decodeURIComponent(c); }catch(x){} st(function(){ (0,eval)(c); },0); } else if(by.target&&by.target!=='_self'&&by.target!=='_top'&&by.target!=='_parent') g.open(by.href,by.target); else g.location.href=by.href; }
    else if(by.localName==='summary'){ if(by.parentNode&&by.parentNode.localName==='details') by.parentNode.open=!by.parentNode.open; }
    else if((f=by.form)){ if(by.type==='submit'||by.type==='image') f.requestSubmit(by); else if(by.type==='reset') f.reset(); }
  }finally{ hide(e,{__clicking:false}); }
};

/* ---- sending a form */
function mayGo(f,by){ return f.noValidate||(by&&by.hasAttribute('formnovalidate'))||f.reportValidity(); }
patch(HTMLFormElement,{
  checkValidity(){ return Array.from(this.elements).filter(function(e){ return !e.checkValidity(); }).length===0; },
  reportValidity(){ var bad=Array.from(this.elements).filter(function(e){ return !e.checkValidity(); }); if(bad.length) bad[0].focus(); return !bad.length; },
  requestSubmit(by){ var f=W(this.__h); if(by!=null&&(!(by instanceof Control)||!/^(submit|image)$/.test(by.type))) throw new TypeError("Failed to execute 'requestSubmit' on 'HTMLFormElement': The specified element is not a submit button."); if(by&&by.form!==f) throw no('requestSubmit','HTMLFormElement','The specified element is not owned by this form element.','NotFoundError');
    if(!f.isConnected||!mayGo(f,by)) return; if(dispatch(f,new SubmitEvent('submit',{bubbles:true,cancelable:true,submitter:by||null}))) D(40,(by||f).__h,by?1:0); },
  reset(){ if(!dispatch(this,new Event('reset',{bubbles:true,cancelable:true}))) return; Array.from(this.elements).forEach(function(e){ if(ticks(e)) e.checked=e.defaultChecked; else if(e instanceof HTMLSelectElement) D(59,e.__h); else if(e instanceof HTMLTextAreaElement||(e instanceof HTMLInputElement&&!UNTYPED.test(e.type))) D(59,e.__h); }); }
});

/* A click or key of the person. Returns undefined if the event goes the usual way, else what __fire answers: true if all is done */
var lastBy=null;
function byHand(e){ e.isTrusted=true; return e; }
function pressed(n,t,mk){
  var c=n instanceof Element?n.closest('button,input,select,textarea'):null;
  if(c&&off(c)) return true;
  if(t!=='click') return undefined;
  var b=n instanceof Element?n.closest('button,input'):null; lastBy=b&&/^(submit|image)$/.test(b.type)?b:null;
  if(ticks(n)){ var a=active(); if(a&&a!==n) D(35,a.__h,0); tick(n,function(){ return dispatch(n,mk()); }); return true; }
  var l=n instanceof Element?labelOf(n):null; if(!l) return undefined;
  if(!dispatch(n,mk())) return true;
  if(ticks(l)){ a=active(); if(a) D(35,a.__h,0); tick(l,function(){ return dispatch(l,mk()); }); return true; }
  dispatch(l,mk()); return false;
}
function sent(f){ var by=lastBy&&lastBy.form===f?lastBy:null; lastBy=null; if(!mayGo(f,by)) return true; var e=byHand(new SubmitEvent('submit',{bubbles:true,cancelable:true,submitter:by})); return !dispatch(f,e); }

/* ---- small differences */
TAGS.__u=HTMLUnknownElement; TAGS.__r=function(a){ return Object.setPrototypeOf(a,RadioNodeList.prototype); };
/* What lies in a shadow tree is not found from outside */
(function(){
  var ok=function(top,n){ for(var p=n;p;p=p.parentNode) if(p===top) return true; return false; };
  [Element,DocumentFragment,Document].forEach(function(C){ var P=C.prototype, one=P.querySelector, all=P.querySelectorAll;
    Object.defineProperty(P,'querySelectorAll',{configurable:true,enumerable:true,writable:true,value:function querySelectorAll(s){ var a=all.call(this,s), t=this; return shadows?list(Array.from(a).filter(function(n){ return ok(t,n); })):a; }});
    Object.defineProperty(P,'querySelector',{configurable:true,enumerable:true,writable:true,value:function querySelector(s){ var n=one.call(this,s); return !shadows||!n||ok(this,n)?n:this.querySelectorAll(s)[0]||null; }}); });
})();
Document.prototype.queryCommandState=Document.prototype.queryCommandEnabled=Document.prototype.queryCommandIndeterm=function(){ return false; }; Document.prototype.queryCommandValue=function(){ return ''; };
/* Korean letters come before Latin ones in Korean */
order=(function(f){ return function(a,b,o){ if(/^ko/.test(g.navigator.language||'')){ for(var i=0,n=Math.min(a.length,b.length);i<n&&a[i]===b[i];) i++; if(i<n){ var h=/[\u1100-\u11ff\u3131-\u318e\uac00-\ud7a3]/, x=h.test(a[i]), y=h.test(b[i]); if(x!==y&&/\p{L}/u.test(x?b[i]:a[i])) return x?-1:1; } } return f(a,b,o); }; })(order);
patch(Text,{ get wholeText(){ var a=this, s=''; while(a.previousSibling instanceof Text) a=a.previousSibling; for(;a instanceof Text;a=a.nextSibling) s+=a.data; return s; } });
