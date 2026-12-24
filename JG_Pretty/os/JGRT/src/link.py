# Makes jgrt.def, links jgrt.dll and lists the functions of HUB.exe / Front.exe (and their DLLs) that nobody offers.
import subprocess,sys,re,os,struct
J=os.environ['J']; os.chdir(os.environ['OUT'])
def imports(path):
    b=open(path,'rb').read(); u=lambda f,o:struct.unpack_from('<'+f,b,o)[0]
    pe=u('I',60); n=u('H',pe+6); so=pe+24+u('H',pe+20)
    sec=[(u('I',so+40*i+12),max(u('I',so+40*i+8),u('I',so+40*i+16)),u('I',so+40*i+20)) for i in range(n)]
    off=lambda r:next(r-v+p for v,s,p in sec if v<=r<v+s)
    st=lambda o:b[o:b.index(b'\0',o)].decode('latin1')
    r={}; d=off(u('I',pe+24+120))
    while u('I',d+12):
        t=off(u('I',d) or u('I',d+16)); l=r.setdefault(st(off(u('I',d+12))),[])
        while u('Q',t):
            v=u('Q',t); l.append('#%d'%(v&0xffff) if v>>63 else st(off(v)+2)); t+=8
        d+=20
    return r
D=J+'/../../../HUB/bin/release/'; have_dll={f.lower():f for f in os.listdir(D) if f.lower().endswith('.dll')}
def need():
    todo=['HUB.exe','Front.exe'];seen=set();ext={}
    while todo:
        f=todo.pop()
        if f.lower() in seen: continue
        seen.add(f.lower())
        for k,v in imports(D+f).items():
            if k.lower()=='jgrt.dll': continue
            if k.lower() in have_dll: todo.append(have_dll[k.lower()])
            else: ext.setdefault(k.lower(),set()).update(v)
    return ext
objs=[o+'.o' for o in open(J+'/src/stl.lst').read().split()]+['inst.o','eh.o','crt.o','win.o','ppl.o']
def nm(f,opt): return subprocess.run(['llvm-nm',opt,'-j']+f,capture_output=True,text=True).stdout.split()
names=lambda l:{x for x in l if not x.endswith(':')}
defd=names(nm(objs,'--defined-only'))
und={x for x in names(nm(objs,'--undefined-only')) if x not in defd}
kern=set()
for u in und:
    kern.add(u[6:] if u.startswith('__imp_') else u)
kern={k for k in kern if k not in defd and '?' not in k and not k.startswith('__C_spec')}
mine=names(nm(['crt.o','win.o','eh.o'],'--extern-only')) & defd
c={x for x in mine if re.match(r'^[A-Za-z_]\w*$',x) and not x.startswith('jg_') and not x.startswith('__jg') and not x.startswith('__xc') and not x.startswith('__real') and not x.startswith('__xmm')}
drop={'_fltused','__isa_available','__security_cookie','__chkstk','memchr_'}
ali={x[3:]:x for x in mine if x.startswith('jg_') and x[3:] in 'socket closesocket shutdown bind listen connect accept recv send sendto recvfrom ioctlsocket setsockopt getsockopt getsockname getpeername select htons htonl inet_ntoa'.split()}
ali.update({'_set_new_handler':'jg_set_new_handler','ntohs':'jg_htons','ntohl':'jg_htonl'})
ext=need(); want=set().union(*ext.values())
K=J+'/../Kernel/64bit/source/WIN32/'
have=set(re.findall(r'\{\s*"([\w?@$]+)"\s*,',''.join(open(K+f).read() for f in ('Win32API.c','Win32GUI.c','Win32DirectX.c'))))
out=['LIBRARY jgrt.dll','EXPORTS']+[f' {x}' for x in sorted(c-drop)]+[f' {a}={b}' for a,b in sorted(ali.items())]
streams=[x for x in defd if re.match(r'\?w?(cout|cerr|clog|cin)@std@@3',x)]
out+=[f' {x} DATA' for x in sorted(streams)]
open(J+'/src/jgrt.def','w').write('\n'.join(out)+'\n')
open('k.def','w').write('LIBRARY jgkernel.dll\nEXPORTS\n'+'\n'.join(' '+k for k in sorted(kern))+'\n')
subprocess.run(['llvm-dlltool','-m','i386:x86-64','-d','k.def','-l','k.lib'],check=True)
r=subprocess.run(['lld-link','/dll','/nologo','/nodefaultlib','/entry:jg_main','/out:jgrt.dll','/def:'+J+'/src/jgrt.def','/opt:ref','/ignore:4217,4286','/debug:none','/implib:jgrt.lib','/map:jgrt.map']+objs+['k.lib'],capture_output=True,text=True)
print((r.stdout+r.stderr)[:4000])
allx=defd|c|set(ali)
print('kernel functions used:',len(kern),'not in the kernel yet:',sorted(k for k in kern if k not in have))
print('still wanted:',sorted(w for w in want if w not in allx and w not in have and not w.startswith('#')))
