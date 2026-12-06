"""glslangValidator stand-in for DXVK's meson build, using the NDK's glslc.
Handles: --quiet --target-env ENV --vn NAME --depfile DEP INPUT -o OUT [-gVS]."""
import os, struct, subprocess, sys, tempfile
GLSLC = os.environ.get("GLSLC") or os.path.join(os.path.dirname(os.path.abspath(__file__)), "glslc_path.txt")
if os.path.isfile(GLSLC) and GLSLC.endswith(".txt"):
    GLSLC = open(GLSLC).read().strip()
a = sys.argv[1:]; env = "vulkan1.3"; vn = dep = out = inp = None; dbg = False; i = 0
while i < len(a):
    x = a[i]
    if x == "--quiet": pass
    elif x == "--target-env": env = a[i+1]; i += 1
    elif x == "--vn": vn = a[i+1]; i += 1
    elif x == "--depfile": dep = a[i+1]; i += 1
    elif x == "-o": out = a[i+1]; i += 1
    elif x == "-gVS": dbg = True
    elif x == "-V": pass
    else: inp = x
    i += 1
fd, spv = tempfile.mkstemp(suffix=".spv"); os.close(fd)
cmd = [GLSLC, "--target-env=" + env] + (["-g"] if dbg else []) + [inp, "-o", spv]
if dep: cmd += ["-MD", "-MF", dep, "-MT", out]
r = subprocess.run(cmd)
if r.returncode: sys.exit(r.returncode)
data = open(spv, "rb").read(); os.remove(spv)
words = struct.unpack("<%dI" % (len(data) // 4), data)
with open(out, "w") as f:
    f.write("#pragma once\n#include <stdint.h>\nconst uint32_t %s[] = {\n" % vn)
    for k in range(0, len(words), 8):
        f.write("\t" + ",".join("0x%08x" % w for w in words[k:k+8]) + ",\n")
    f.write("};\n")
