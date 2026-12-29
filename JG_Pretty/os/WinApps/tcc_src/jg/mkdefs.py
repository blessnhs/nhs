#!/usr/bin/env python3
"""mkdefs.py OUT - the .def files for tcc: only what JG OS really has, so that a missing function is a build error"""
import os, re, sys, glob
here = os.path.dirname(os.path.abspath(__file__))
osdir = os.path.join(here, '..', '..', '..')
out = sys.argv[1]
def rd(p): return open(p, 'rb').read().decode('latin-1')
kern = {'': set(), 'gui': set()}
for f in ('Win32API.c', 'Win32GUI.c'):
    kern['gui' if 'GUI' in f else ''] |= set(re.findall(r'^\s*\{\s*"(\w+)"\s*,\s*\(void\*\)', rd(osdir + '/Kernel/64bit/source/WIN32/' + f), re.M))
jgrt = set(re.findall(r'^\s*(\w+)(?:=\w+)?\s*$', rd(osdir + '/JGRT/src/jgrt.def'), re.M)) - {'EXPORTS', 'LIBRARY'}
have = kern[''] | kern['gui'] | jgrt
def names(lib):          # the names that belong to a library, from the .def of the other apps
    p = osdir + '/WinApps/%s.def' % lib
    return set(re.findall(r'^\s*(\w+)', rd(p), re.M)) - {'EXPORTS', 'LIBRARY'} if os.path.exists(p) else set()
crt = {n for n in have if (n[0].islower() or n[0] == '_') and not n.startswith('__Cxx')}
sock = {'accept','bind','closesocket','connect','getpeername','getsockname','getsockopt','htonl','htons','inet_ntoa','inet_addr','ioctlsocket','listen',
        'ntohl','ntohs','recv','recvfrom','select','send','sendto','setsockopt','shutdown','socket','gethostbyname','gethostname','getnameinfo','getaddrinfo',
        'freeaddrinfo','getservbyname','getservbyport','__WSAFDIsSet'}
sock |= {n for n in have if n.startswith('WSA') or n.startswith('JgSock')}
libs = {'msvcrt': crt - sock, 'ws2_32': sock & have}
libs['gdi32'] = names('gdi32') & have
for l in ('shell32', 'comdlg32', 'advapi32'): libs[l] = names(l) & have
used = set().union(*libs.values())
libs['user32'] = ((names('user32') | kern['gui']) & have) - used
used |= libs['user32']
libs['kernel32'] = {n for n in have if n[0].isupper()} - used
# drivers (.sys): the names that the kernel gives to a driver file
src = osdir + '/Kernel/64bit/source/'
dk = rd(src + 'DriverKernel.c')
def table(text, name): return re.search(r'\b%s\[\]\s*=\s*\{(.*?)\n\};' % name, text, re.S).group(1)
entry = r'DK_EXPORT\(\s*(\w+)\s*\)|\{\s*"(\w+)"|NT_AS\(\s*"?(\w+)|\bNT\(\s*(\w+)'
def entries(text): return {next(g for g in m.groups() if g) for m in re.finditer(entry, text)}
drv = {'jgos': entries(table(dk, 'gs_jgExports')) | entries(table(rd(src + 'DriverClass.c'), 'gs_classExports')),
       'ntoskrnl': entries(table(dk, 'gs_ntExports')) | entries(table(rd(src + 'DriverNtos.c'), 'gs_exports'))}
for l, v in drv.items():
    open('%s/%s.def' % (out, l), 'w', newline='\n').write('LIBRARY %s\n\nEXPORTS\n' % {'jgos': 'jgos.sys', 'ntoskrnl': 'ntoskrnl.exe'}[l] + ''.join(n + '\n' for n in sorted(v)))
    print(l, len(v))
for l, v in libs.items():
    open('%s/%s.def' % (out, l), 'w', newline='\n').write('LIBRARY %s.dll\n\nEXPORTS\n' % l + ''.join(n + '\n' for n in sorted(v)))
    print(l, len(v))
