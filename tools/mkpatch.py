"""Build a live-view-resized `cardv` for the VIOFO A229 Plus (front unit).

usage: mkpatch.py W H KBPS OUT STOCK_CARDV [--tb]
  W H      live/RTSP stream width x height, e.g. 1920 1080
  KBPS     live-view byterate target in kbit/s, e.g. 6000
  OUT      path to write the patched cardv to
  STOCK_CARDV  your OWN stock cardv, extracted from the firmware with NTKFWinfo
               (https://github.com/EgorKin/NTKFWinfo). This repo ships NO cardv binary.

  Patches entry 30 of the size table (the live/RTSP stream width/height/byterate) and the
  PIP compose buffer size. Optional:
  --tb  top/bottom layout in the "both" view (PipView_OnDraw_3sensor mode 12): front in the
        top half, rear (input 2, ethcam) scaled to the full width of the bottom half, instead
        of the stock rear inset in the top-left quarter. Pair with a canvas twice as tall as
        wide*9/16 -- the only size that actually works is 1280x1440 (see docs/live-view-patch.md).

  !! FIRMWARE VERSION !! Every offset below is for FRONT firmware V1.5_260813. The asserts
  check the bytes at each site against that build; on any other version they fail and NOTHING
  is written. Do not "fix" an assert by removing it -- re-derive the offsets for your build.
  See docs/live-view-patch.md.
"""
import struct,sys,hashlib
args=[a for a in sys.argv[1:] if not a.startswith('--')]
TB='--tb' in sys.argv
if len(args)<5:
    raise SystemExit(__doc__)
W,H,KBPS,OUT=int(args[0]),int(args[1]),int(args[2]),args[3]
B=bytearray(open(args[4],'rb').read())
def off(va): return va-0x10000
def enc(v):
    for rot in range(16):
        x=((v<<(2*rot))|(v>>(32-2*rot)))&0xffffffff
        if x<256: return (rot<<8)|x
    raise SystemExit('not encodable %d'%v)
E=0x920a58  # size-table entry 30 (live/RTSP stream)
e=list(struct.unpack_from('<27i',B,off(E)))
assert e[:4]==[640,360,30,307200] and e[14:17]==[30,307200,30], e[:17]
byterate=KBPS*1000//8
e[0],e[1],e[3],e[15]=W,H,byterate,byterate
struct.pack_into('<27i',B,off(E),*e)
H16=(H+15)&~15
for va,old,new in ((0x300ec,0xe3a00d0a,W),(0x300f0,0xe3a03e17,H16)):  # mov r0,#640 / mov r3,#368 in movie_vpe_pip_init
    ins=struct.unpack_from('<I',B,off(va))[0]; assert ins==old,hex(ins)
    struct.pack_into('<I',B,off(va),(ins&~0xfff)|enc(new))

# Common pool 3 (static table @0x32d40: {0,1,blk_size,blk_cnt} x N) holds the PIP compose canvases: 5 blocks of
# 0x2fc800 = 1920*1080*3/2 + 0x5200 header. A bigger canvas gets no buffer (DispPullOut -15, no live frames):
# grow the block to fit. 1920x2160: 0x5f3e00 (+15.6 MB of the ~70 MB free video memory).
POOL=0x32d68
need=(W*H*3//2+0x5200+0x1ff)&~0x1ff  # canvas allocated at H (1080p fits the stock block)
cur=struct.unpack_from('<I',B,off(POOL))[0]; assert cur==0x2fc800,hex(cur)
assert struct.unpack_from('<I',B,off(POOL)+4)[0]==5
if need>cur: struct.pack_into('<I',B,off(POOL),need)

def patch_words(va,old,new):
    assert len(old)==len(new)
    cur=[struct.unpack_from('<I',B,off(va)+4*i)[0] for i in range(len(old))]
    assert cur==old,(hex(va),[hex(x) for x in cur])
    for i,w in enumerate(new): struct.pack_into('<I',B,off(va)+4*i,w)

if TB:
    # Mode 12 front: dst rect {0,0,W,H} -> {0,0,W,H/2} (VPE scale of input 0). Flag logic folded into cmp/cmpne.
    #   ldr r2,[r0,#0x10]; vmov.i32 d17,#3; ldr r0,[r0]; ldr r3,[r2,#0x10]; ldr r1,[r2,#0x14]; vldr d16,[r2,#16]
    #   vmov.i64 d18,#0xffffffff00000000; vshl.u32 d16,d16,d18 (lane1 >>1); vadd.i32 d16,d16,d17; vbic.i32 d16,#3
    #   vmov.i32 d17,#0; vstr d17,[sp,#24]; vstr d16,[sp,#32]; cmp r3,#0; cmpne r1,#0; cmpne r0,#0; nop x3
    #   (next: bne 0x3f684 = draw front, unchanged)
    patch_words(0x3f020,
        [0xe5902010,0xf2c01013,0xe5900000,0xe5923010,0xe5921014,0xedd20b04,0xf26008a1,0xe3530000,0x13510000,
         0xf2c01010,0x13a03001,0x03a03000,0xe3500000,0x03a03000,0x12033001,0xf2c00133,0xe3530000,0xedcd1b06,0xedcd0b08],
        [0xe5902010,0xf2c01013,0xe5900000,0xe5923010,0xe5921014,0xedd20b04,0xf3c72e30,0xf36204a0,0xf26008a1,
         0xf2c00133,0xf2c01010,0xedcd1b06,0xedcd0b08,0xe3530000,0x13510000,0x13500000,0xe320f000,0xe320f000,0xe320f000])
    # Mode 12 rear (input 2): dst rect {0,0,W/2,H/2} -> {0,H/2,W,H/2} (gfx scale).
    #   mov r1,#0; add r3,sp,#24; vldr d16,[r2,#16]; vmov.i32 d18,#3; vmov.i64 d17,#0xffffffff00000000
    #   vshl.u32 d16,d16,d17; vadd.i32 d16,d16,d18; vbic.i32 d16,#3; vand d17,d16,d17 (= {0,H/2})
    #   vstr d17,[sp,#24]; vstr d16,[sp,#32]; nop   (next: bl 0x3e680 PipView_ScaleData, unchanged)
    patch_words(0x3f0cc,
        [0xe58d1010,0xe3a01000,0xe58d3014,0xe28d3018,0xeddd0b04,0xf2c02013,0xf3ff0030,0xf2c01010,0xf26008a2,
         0xf2c00133,0xedcd1b06,0xedcd0b08],
        [0xe3a01000,0xe28d3018,0xedd20b04,0xf2c02013,0xf3c71e30,0xf36104a0,0xf26008a2,0xf2c00133,0xf24011b1,
         0xedcd1b06,0xedcd0b08,0xe320f000])

# Stamp date/time at widths the firmware doesn't know (e.g. 1280). MovieStamp_UpdateData (0x36f30, helper 0x35e48)
# builds "<speed+GPS><pads><date>"; the pads come from switches over the per-path layout width @0x9ab710
# ({3840,2560,1920,640}, set by MovieStamp_Setup 0x38710). MovieStamp_AdjustStringLen (squeeze) is skipped in practice.
# Live path 4 at 1280 (default font, ~12 px/glyph): unknown/2560 layout = 135 chars, date at char 116 -> x≈1400, off
# the 1280 canvas (OSD bitmap is 1608 px, so it's drawn, just clipped). 640 layout = 95 chars, date at char 76 ->
# x≈910-1140: visible (verified 2026-12-09 by poking 0x9ab720=640 in the running app). Fix: Setup stores 640 as the
# layout width when width == W; font, template/bitmap and position keep using the real width.
#   0x387ec str r8,[r3,r4,lsl #2] -> bl 0x22de14 (zero gap between .fini and .rodata, same RWX LOAD segment):
#   mrs r12,apsr; str r8,[r3,r4,lsl #2]; cmp r8,#W; moveq r1,#640; streq r1,[r3,r4,lsl #2]; msr APSR_nzcvq,r12; bx lr
#   (flags from cmp r3,#0 @0x387d0 are kept for the bne @0x387f0; r1 and lr are dead/scratch there.)
if W not in (640,1920,2560,3840):
    CAVE=0x22de14
    assert B[off(CAVE):off(0x22de40)]==bytes(0x2c)
    patch_words(0x387ec,[0xe7838104],[0xeb000000|(((CAVE-(0x387ec+8))>>2)&0xffffff)])
    patch_words(CAVE,[0]*7,[0xe10fc000,0xe7838104,0xe3580000|enc(W),0x03a01d0a,0x07831104,0xe128f00c,0xe12fff1e])

open(OUT,'wb').write(B)
print(OUT,W,H,H16,byterate,'tb' if TB else '',hashlib.md5(B).hexdigest())
