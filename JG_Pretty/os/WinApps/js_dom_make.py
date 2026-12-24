# Writes js_dom.h (a C string) from js_dom.js and js_dom2.js, which goes in at the line /*@js_dom2.js*/
import os
here = os.path.dirname(os.path.abspath(__file__))
def read(name): return open(os.path.join(here, name), encoding="utf-8", newline="").read().replace("\r\n", "\n")
src = read("js_dom.js").replace("/*@js_dom2.js*/", read("js_dom2.js"))
out = ["/* Made from js_dom.js by js_dom_make.py - change that file, not this one. */", "static const char kDomBootstrap[] ="]
for line in src.rstrip("\n").split("\n"):
    out.append('"' + line.replace("\\", "\\\\").replace('"', '\\"').replace("??", '?""?') + '\\n"')
open(os.path.join(here, "js_dom.h"), "w", encoding="utf-8", newline="").write("\n".join(out) + ";\n")
