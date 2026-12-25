# Writes web_drive_app.h (a C array) from web_drive_app.html with web_drive_app.js inside
import os
here = os.path.dirname(os.path.abspath(__file__))
def read(name): return open(os.path.join(here, name), encoding="utf-8", newline="").read().replace("\r\n", "\n")
data = read("web_drive_app.html").replace("/*@web_drive_app.js*/", read("web_drive_app.js")).encode("utf-8")
out = ["/* Made from web_drive_app.html and web_drive_app.js by web_drive_make.py - change those files, not this one. */", "static const char kDriveApp[] = {"]
for i in range(0, len(data), 24): out.append(",".join(str(b if b < 128 else b - 256) for b in data[i:i + 24]) + ",")
open(os.path.join(here, "web_drive_app.h"), "w", encoding="utf-8", newline="").write("\n".join(out) + "\n0};\n")
