# Writes tls_roots.h: public root certificates that the browser trusts.
# usage: python tls_roots_make.py list1.pem list2.pem   (needs the package "cryptography")
# Only roots that are in both lists are used, so that one wrong list cannot add any.
# The lists are public: the CA list of Mozilla as shipped by a Linux system and by the package certifi.
import os, re, sys, warnings
warnings.simplefilter("ignore")
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, rsa

def load(path):
    text = open(path, encoding="utf-8", errors="replace").read()
    certs = [x509.load_pem_x509_certificate(m.encode()) for m in re.findall(r"-----BEGIN CERTIFICATE-----.*?-----END CERTIFICATE-----", text, re.S)]
    return {c.fingerprint(hashes.SHA256()): c for c in certs}

def body(der):          # content of a DER element
    k = der[1]
    return der[2:] if k < 128 else der[2 + (k & 127):]

a, b = load(sys.argv[1]), load(sys.argv[2])
out, skipped = [], []
for fp in sorted(a.keys() & b.keys(), key=lambda f: a[f].subject.rfc4514_string()):
    c = a[fp]
    key = c.public_key()
    names = c.subject.get_attributes_for_oid(x509.NameOID.COMMON_NAME) or c.subject.get_attributes_for_oid(x509.NameOID.ORGANIZATIONAL_UNIT_NAME)
    name = names[0].value.encode("ascii", "ignore").decode()[:60].replace('"', "").replace("\\", "")
    if not (isinstance(key, rsa.RSAPublicKey) and key.key_size in (2048, 3072, 4096) or isinstance(key, ec.EllipticCurvePublicKey) and key.curve.name in ("secp256r1", "secp384r1")):
        skipped.append(name)
        continue
    out.append((name, body(c.subject.public_bytes()), body(key.public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)), int(c.not_valid_after_utc.timestamp()), fp.hex()))
with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "tls_roots.h"), "w", newline="") as f:
    f.write("/* Made by tls_roots_make.py: %d public root certificates (name and key only). */\n" % len(out))
    f.write("typedef struct { const char* name; const tls_u8* der; unsigned short subjectLen, spkiLen; tls_u64 notAfter; } TLS_ROOT;\n")
    for i, (name, sub, key, end, fp) in enumerate(out):
        f.write("/* %s  SHA-256 %s */\nstatic const tls_u8 g_root%d[] = {" % (name, fp, i))
        d = sub + key
        for k in range(0, len(d), 40):
            f.write("\n" + ",".join(str(x) for x in d[k:k + 40]) + ",")
        f.write("};\n")
    f.write("#define TLS_ROOT_COUNT %d\nstatic const TLS_ROOT g_tlsRoot[TLS_ROOT_COUNT] = {\n" % len(out))
    for i, (name, sub, key, end, fp) in enumerate(out):
        f.write('{"%s", g_root%d, %d, %d, %dULL},\n' % (name, i, len(sub), len(key), end))
    f.write("};\n")
print(len(out), "roots; left out:", skipped)
