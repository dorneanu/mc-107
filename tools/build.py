#!/usr/bin/env python3
"""Reproducible build for the MC-101 TOOLS mod -> build/tools.pat.
Regenerates the manifest from the freshly linked ELF (code blob, .bss fill,
screen-table descriptor pointing at g_tools_desc) and runs the SDK mkpatch.
Entry points are pinned first in the cave, so the hook bl + handler are stable."""
import json, os, struct, subprocess, sys
from pathlib import Path

HERE = Path(__file__).resolve().parent          # <repo>/tools
BUILD = HERE/"build"
MKPATCH = HERE.parent/"sdk"/"mkpatch.py"         # the repo's clean-room MC1P compiler
# Clean-room reference image (the decrypted v1.82 App1_Main) is NOT in this repo; supply it
# via MC101_FW_REF, or place it at the default path below. See README.
REF = Path(os.environ.get("MC101_FW_REF",
           str(Path.home()/"mc101-firmware"/"v182"/"extracts"/"App1_Main_decrypted.bin")))
GCC="arm-none-eabi-gcc"; LD="arm-none-eabi-ld"; NM="arm-none-eabi-nm"; OBJCOPY="arm-none-eabi-objcopy"
CFLAGS="-mcpu=cortex-m7 -mthumb -ffreestanding -fno-builtin -fno-common -Os -ffunction-sections -fdata-sections -Wall".split()
SRCS=["tools_mc101.c","tools_ui.c","euclid.c"]          # tools_mc101 first => entry sections first
CAVE=0x60FD0000

# fixed vendor-verified constants from the working v0.24 build:
DESC_ADDR=0x60FC2A90; DESC_CRC=0xECBB4B55; DESC_TAIL=(0x0000FF0D,0x00000000,0x00000007)
NULL_ADDR=0x60FC2AA0
HOOK_ADDR=0x6001DE66; HOOK_CRC=0x8B476765; HOOK_PATCH="b2f3dbd0"  # b.w -> tools_event_hook @0x60FD0020
# HOOK_CRC verifies the 4 bytes at 0x6001DE66 BEFORE our write = mc-107's own hook (loaded first).
# Updated for the upstream drum build: mc-107 nav moved, hook bytes a8f34bd0 (crc 0x8B476765).
# Old pre-drum mc-107 was 0xB18CA27E -> this tools build REQUIRES the matching (new) mc107-0.pat.
ENTRY_HANDLER=0x60FD0000; ENTRY_HOOK=0x60FD0020

def run(c): 
    r=subprocess.run(c,cwd=HERE,capture_output=True,text=True)
    if r.returncode: sys.exit(f"FAILED: {' '.join(map(str,c))}\n{r.stderr}")
    return r.stdout

BUILD.mkdir(parents=True, exist_ok=True)   # gitignored; create it on a fresh checkout
objs=[]
for s in SRCS:
    o=str(BUILD/(Path(s).stem+".o")); run([GCC,*CFLAGS,"-c",f"src/{s}","-o",o]); objs.append(o)
run([LD,"-T",str(HERE/"tools.ld"),"-o",str(BUILD/"tools.elf"),*objs])
run([OBJCOPY,"-O","binary",str(BUILD/"tools.elf"),str(BUILD/"tools.bin")])

syms={}
for ln in run([NM,str(BUILD/"tools.elf")]).splitlines():
    p=ln.split()
    if len(p)==3: syms[p[2]]=int(p[0],16)
assert syms["tools_screen_event"]==ENTRY_HANDLER, f"handler moved: {syms['tools_screen_event']:#x}"
assert syms["tools_event_hook"]==ENTRY_HOOK,     f"hook moved: {syms['tools_event_hook']:#x}"
gdesc=syms["g_tools_desc"]; sbss=syms["__sbss"]; ebss=syms["__ebss"]
blob=bytearray((BUILD/"tools.bin").read_bytes())
# g_tools_desc[0] = screen handler (thumb bit set). Source leaves it 0; the build fills it
# so the screen-table entry for 0x69 resolves to tools_screen_event. (Was the missing step.)
blob[gdesc-CAVE:gdesc-CAVE+4]=struct.pack("<I", ENTRY_HANDLER|1)
blob=bytes(blob)
desc=struct.pack("<I",gdesc)+struct.pack("<III",*DESC_TAIL)

manifest={"records":[
    {"op":"write_raw","addr":hex(CAVE),"data":blob.hex()},
    {"op":"fill","dst":hex(sbss),"byte":0,"len":ebss-sbss},
    {"op":"write","addr":hex(DESC_ADDR),"expected_crc32":hex(DESC_CRC),"patch":desc.hex()},
    {"op":"write_raw","addr":hex(NULL_ADDR),"data":"00"*16},
    {"op":"write","addr":hex(HOOK_ADDR),"expected_crc32":hex(HOOK_CRC),"patch":HOOK_PATCH},
    # (LED detour removed: fw_set_led entry patch needs the LIVE CRC + LIVE prologue, read via the
    #  on-device debugger, not App1_Main_decrypted which doesn't byte-match the firmware.)
]}
(BUILD/"tools_manifest.json").write_text(json.dumps(manifest,indent=2))
run([sys.executable,str(MKPATCH),str(BUILD/"tools_manifest.json"),"-o",str(BUILD/"tools.pat"),
     "--ref",str(REF)])
print(f"OK  blob={len(blob)}B  bss={ebss-sbss}B  g_tools_desc={gdesc:#x}")
print(f"    tools.pat = {(BUILD/'tools.pat').stat().st_size} bytes")
