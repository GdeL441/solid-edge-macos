#!/usr/bin/env python3
"""Renames the shader variable "sampler" in Mesa's libgallium_wgl.dll.

Mesa (Zink) names an internal texture variable "sampler". MoltenVK translates the shader
to Metal and keeps the name – in Metal, however, "sampler" is a type:
    texture2d<float> sampler [[id(0)]];  sampler samplerSmplr [[id(1)]];   → compile error
The pipeline is then missing, vkQueueSubmit crashes, and the entire window stays black.
The string appears only once in the DLL; it is replaced with the same-length string "smplr_0".

Usage: python3 -I patch-mesa-sampler-name.py <libgallium_wgl.dll> <output.dll>
"""
import re
import sys

src, dst = sys.argv[1], sys.argv[2]
data = bytearray(open(src, "rb").read())
treffer = [m.start() for m in re.finditer(rb"(?<=\x00)sampler\x00", data)]
if len(treffer) != 1:
    sys.exit(f"Expected exactly one 'sampler' string, found: {len(treffer)}")
data[treffer[0]:treffer[0] + 7] = b"smplr_0"
open(dst, "wb").write(data)
print(f"patched at {hex(treffer[0])}: {dst}")
