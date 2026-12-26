# Writes js_dom.h (a C string) from js_dom.js, js_dom2.js, js_dom3.js, js_dom4.js and js_dom5.js, which go in at the lines /*@js_dom2.js*/ and so on
import os
here = os.path.dirname(os.path.abspath(__file__))
def read(name): return open(os.path.join(here, name), encoding="utf-8", newline="").read().replace("\r\n", "\n")
src = read("js_dom.js").replace("/*@js_dom2.js*/", read("js_dom2.js")).replace("/*@js_dom3.js*/", read("js_dom3.js")).replace("/*@js_dom4.js*/", read("js_dom4.js")).replace("/*@js_dom5.js*/", read("js_dom5.js"))
out = ["/* Made from js_dom.js by js_dom_make.py - change that file, not this one. */", "static const char kDomBootstrap[] ="]
for line in src.rstrip("\n").split("\n"):
    out.append('"' + line.replace("\\", "\\\\").replace('"', '\\"').replace("??", '?""?') + '\\n"')
open(os.path.join(here, "js_dom.h"), "w", encoding="utf-8", newline="").write("\n".join(out) + ";\n")
