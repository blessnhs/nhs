# Writes js_dom.h (a C string) from js_dom.js
import os
here = os.path.dirname(os.path.abspath(__file__))
src = open(os.path.join(here, "js_dom.js"), encoding="utf-8", newline="").read().replace("\r\n", "\n")
out = ["/* Made from js_dom.js by js_dom_make.py - change that file, not this one. */", "static const char kDomBootstrap[] ="]
for line in src.rstrip("\n").split("\n"):
    out.append('"' + line.replace("\\", "\\\\").replace('"', '\\"').replace("??", '?""?') + '\\n"')
open(os.path.join(here, "js_dom.h"), "w", encoding="utf-8", newline="").write("\n".join(out) + ";\n")
