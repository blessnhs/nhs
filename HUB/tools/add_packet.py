# -*- coding: utf-8 -*-
"""
패킷 추가 자동화 (HUB)

  add_packet FOO --req "int32 var_room; string var_text" --res "ErrorCode var_code"

한 번에 처리하는 것:
  1) Enum.proto      : ID_PKT_FOO_REQ / ID_PKT_FOO_RES 를 마지막 번호 다음으로 추가
  2) CLI.GS.proto    : message FOO_REQ (id default 자동)
  3) GS.CLI.proto    : message FOO_RES (id default 자동)
  4) HubPackets.cpp  : HUB_PACKET(FOO_REQ) { ... } 스텁
  5) 클라 PacketHandlers.cs : On<FOO_RES>(res => { ... }) 스텁 (CCApp\CCA)
  6) proto.bat 실행   : C++ / C# / Python 코드 생성

옵션
  --req  "필드; 필드"   요청 필드. "타입 이름" 또는 "repeated 타입 이름". 기본 label 은 optional
  --res  "필드; 필드"   응답 필드
  --no-res             응답 메시지 없음 (REQ 만)
  --nty                서버 → 클라 알림만 (FOO_NTY, GS.CLI.proto 에만 추가, 핸들러 없음)
  --nologin            HUB_PACKET_NOLOGIN 으로 생성 (로그인 전 허용)
  --no-gen             proto.bat 실행 안 함
  --no-client          클라(CCA) 핸들러 스텁 생성 안 함
  --client FILE        클라 PacketHandlers.cs 경로
  --dry-run            파일을 쓰지 않고 결과만 출력
  --proto DIR          PROTOCOL 폴더 (기본: <HUB>\\PROTOCOL)
"""
import argparse, difflib, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
HUB_ROOT = os.path.dirname(HERE)
DEFAULT_PROTO = os.path.join(HUB_ROOT, 'PROTOCOL')
HANDLER_FILE = os.path.join(HUB_ROOT, 'HUB', 'Server', 'HubPackets.cpp')
DEFAULT_CLIENT = os.path.normpath(os.path.join(HUB_ROOT, '..', 'CCApp', 'CCA', 'CCA', 'CCA.Maui', 'Network', 'PacketHandlers.cs'))   # 2026-12-02: Xamarin -> MAUI
CLIENT_MARKER = '// ---- add_packet: 이 줄 위에 자동 추가 ----'


class TextFile:
    """BOM / 인코딩 / 줄바꿈을 그대로 유지하며 읽고 쓴다."""
    def __init__(self, path):
        self.path = path
        raw = open(path, 'rb').read()
        self.bom = raw.startswith(b'\xef\xbb\xbf')
        body = raw[3:] if self.bom else raw
        try:
            self.enc = 'utf-8'
            text = body.decode('utf-8')
        except UnicodeDecodeError:
            self.enc = 'cp949'
            text = body.decode('cp949')
        self.nl = '\r\n' if '\r\n' in text else '\n'
        self.text = text.replace('\r\n', '\n')     # 내부 처리는 \n
        self.orig = self.text

    def changed(self):
        return self.text != self.orig

    def save(self):
        data = self.text.replace('\n', self.nl).encode(self.enc)
        if self.bom:
            data = b'\xef\xbb\xbf' + data
        open(self.path, 'wb').write(data)


def die(msg):
    print('[오류] ' + msg)
    sys.exit(1)


def parse_fields(spec):
    fields = []
    if not spec:
        return fields
    for part in re.split(r'[;,]', spec):
        tok = part.split()
        if not tok:
            continue
        if tok[0] in ('optional', 'required', 'repeated'):
            label, tok = tok[0], tok[1:]
        else:
            label = 'optional'
        if len(tok) != 2:
            die('필드 형식 오류: "%s"  (예: "int32 var_room" / "repeated int64 var_ids")' % part.strip())
        typ, name = tok
        if not re.match(r'^[A-Za-z_][A-Za-z0-9_.]*$', typ) or not re.match(r'^[A-Za-z_][A-Za-z0-9_]*$', name):
            die('필드 이름/타입 오류: "%s"' % part.strip())
        if name == 'id':
            die('"id" 는 예약된 필드입니다 (자동 생성)')
        fields.append((label, typ, name))
    return fields


def make_message(msg, pkt_id, fields, comment):
    lines = []
    if comment:
        lines.append('// ' + comment)
    lines.append('message %s' % msg)
    lines.append('{')
    lines.append('    optional PROTOCOL   id                  = 1 [default = %s];' % pkt_id)
    for i, (label, typ, name) in enumerate(fields, start=2):
        lines.append('    %-8s %-12s %-20s = %d;' % (label, typ, name, i))
    lines.append('}')
    return '\n'.join(lines) + '\n'


def add_enum(f, ids):
    m = re.search(r'enum\s+PROTOCOL\s*\{', f.text)
    if not m:
        die('Enum.proto 에서 enum PROTOCOL 을 찾지 못했습니다')
    close = f.text.find('}', m.end())
    block = f.text[m.end():close]
    for pid in ids:
        if re.search(r'\b%s\b' % pid, block):
            die('%s 가 이미 Enum.proto 에 있습니다' % pid)
    nums = [int(n) for n in re.findall(r'=\s*(\d+)\s*;', block)]
    nxt = (max(nums) + 1) if nums else 0
    assigned = []
    add = '\n'
    for pid in ids:
        add += '\t%s = %d;\n' % (pid, nxt)
        assigned.append((pid, nxt))
        nxt += 1
    # 닫는 '}' 앞 공백/줄바꿈 정리 후 삽입
    head = f.text[:close].rstrip() + '\n'
    f.text = head + add + f.text[close:]
    return assigned


def add_message(f, msg, text):
    if re.search(r'\bmessage\s+%s\b' % msg, f.text):
        die('message %s 가 이미 %s 에 있습니다' % (msg, os.path.basename(f.path)))
    f.text = f.text.rstrip() + '\n\n' + text


def main():
    ap = argparse.ArgumentParser(description='HUB 패킷 추가', formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument('name', help='패킷 이름 (예: FOO → FOO_REQ / FOO_RES)')
    ap.add_argument('--req', default='')
    ap.add_argument('--res', default='')
    ap.add_argument('--no-res', action='store_true')
    ap.add_argument('--nty', action='store_true')
    ap.add_argument('--nologin', action='store_true')
    ap.add_argument('--no-gen', action='store_true')
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--proto', default=DEFAULT_PROTO)
    ap.add_argument('--no-client', action='store_true')
    ap.add_argument('--client', default=DEFAULT_CLIENT)
    a = ap.parse_args()

    base = re.sub(r'_(REQ|RES|NTY)$', '', a.name.strip().upper())
    if not re.match(r'^[A-Z][A-Z0-9_]*$', base):
        die('패킷 이름은 영문/숫자/_ 만 가능합니다: %s' % a.name)

    proto = os.path.abspath(a.proto)
    paths = {k: os.path.join(proto, k) for k in ('Enum.proto', 'CLI.GS.proto', 'GS.CLI.proto')}
    for p in paths.values():
        if not os.path.isfile(p):
            die('파일 없음: %s  (--proto 로 PROTOCOL 폴더 지정)' % p)

    enum_f = TextFile(paths['Enum.proto'])
    cli_f = TextFile(paths['CLI.GS.proto'])
    gs_f = TextFile(paths['GS.CLI.proto'])
    files = [enum_f, cli_f, gs_f]

    req_fields = parse_fields(a.req)
    res_fields = parse_fields(a.res)

    if a.nty:
        ids = ['ID_PKT_%s_NTY' % base]
        assigned = add_enum(enum_f, ids)
        add_message(gs_f, base + '_NTY', make_message(base + '_NTY', ids[0], res_fields or req_fields, '서버 → 클라 알림'))
    else:
        ids = ['ID_PKT_%s_REQ' % base] + ([] if a.no_res else ['ID_PKT_%s_RES' % base])
        assigned = add_enum(enum_f, ids)
        add_message(cli_f, base + '_REQ', make_message(base + '_REQ', ids[0], req_fields, None))
        if not a.no_res:
            add_message(gs_f, base + '_RES', make_message(base + '_RES', ids[1], res_fields, None))

        # 핸들러 스텁
        if not os.path.isfile(HANDLER_FILE):
            die('핸들러 파일 없음: %s' % HANDLER_FILE)
        hf = TextFile(HANDLER_FILE)
        import glob
        for other in glob.glob(os.path.join(os.path.dirname(HANDLER_FILE), 'HubPackets*.cpp')):
            if re.search(r'^\s*HUB_PACKET(_NOLOGIN)?\(\s*%s_REQ\s*\)' % base, TextFile(other).text, re.M):
                die('%s 에 이미 %s_REQ 핸들러가 있습니다' % (os.path.basename(other), base))
        macro = 'HUB_PACKET_NOLOGIN' if a.nologin else 'HUB_PACKET'
        body = ['', '// %s = %d' % assigned[0], '%s(%s_REQ)' % (macro, base), '{']
        for _, _, name in req_fields:
            body.append('\t// req.%s()' % name)
        if not a.no_res:
            body.append('\t%s_RES res;' % base)
            for _, typ, name in res_fields:
                if typ == 'ErrorCode':
                    body.append('\tres.set_%s(Success);' % name.lower())
            body.append('\t// TODO')
            body.append('\tREPLY(res);')
        else:
            body.append('\t// TODO')
        body.append('}')
        hf.text = hf.text.rstrip() + '\n' + '\n'.join(body) + '\n'
        files.append(hf)

    # 클라 수신 핸들러 스텁 (RES 또는 NTY)
    recv_msg = (base + '_NTY') if a.nty else (None if a.no_res else base + '_RES')
    if recv_msg and not a.no_client:
        if not os.path.isfile(a.client):
            print('[알림] 클라 파일이 없어 건너뜀: %s' % a.client)
        else:
            cf = TextFile(a.client)
            if re.search(r'^\s*On<\s*%s\s*>' % recv_msg, cf.text, re.M):
                die('PacketHandlers.cs 에 이미 On<%s> 가 있습니다' % recv_msg)
            idx = cf.text.find(CLIENT_MARKER)
            if idx < 0:
                die('PacketHandlers.cs 에서 마커를 찾지 못했습니다: %s' % CLIENT_MARKER)
            line_start = cf.text.rfind('\n', 0, idx) + 1
            indent = cf.text[line_start:idx]
            stub = [indent + 'On<%s>(res =>' % recv_msg, indent + '{']
            for _, _, name in (res_fields if (a.nty and res_fields) or not a.nty else req_fields):
                pas = ''.join(w[:1].upper() + w[1:] for w in name.split('_'))
                stub.append(indent + '    // res.%s' % pas)
            stub += [indent + '    Device.BeginInvokeOnMainThread(() =>', indent + '    {',
                     indent + '        // TODO', indent + '    });', indent + '});', '', '']
            cf.text = cf.text[:line_start] + '\n'.join(stub) + cf.text[line_start:]
            files.append(cf)

    # ---- 출력 ----
    print('== %s' % base)
    for pid, n in assigned:
        print('  %-32s = %d' % (pid, n))
    for f in files:
        if f.changed():
            print('\n--- %s' % f.path)
            for line in difflib.ndiff(f.orig.split('\n'), f.text.split('\n')):
                if line.startswith('+ '):
                    print('  ' + line[2:])

    if a.dry_run:
        print('\n(dry-run: 파일을 쓰지 않았습니다)')
        return

    for f in files:
        if f.changed():
            f.save()
    print('\n파일 수정 완료.')

    if a.no_gen:
        print('proto.bat 는 실행하지 않았습니다 (--no-gen).')
        return
    if os.name != 'nt':
        print('Windows 가 아니라 proto.bat 를 실행하지 않았습니다. 직접 실행하세요.')
        return
    print('proto.bat 실행 중...')
    r = subprocess.run(['cmd', '/c', 'proto.bat'], cwd=proto)
    if r.returncode != 0:
        die('proto.bat 실패 (code %d). .proto 수정 내용을 확인하세요.' % r.returncode)
    print('코드 생성 완료. HUB / Front / CCA 를 다시 빌드하세요.')
    if not a.nty:
        print('클라 송신: Packet.Send(new %s_REQ { ... });' % base)


if __name__ == '__main__':
    main()
