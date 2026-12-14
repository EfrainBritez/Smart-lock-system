# Genera sprites.h. Uso (dentro de la carpeta del sketch): python gen_sprites.py
import math
def chk(name,rows,w):
    for i,r in enumerate(rows): assert len(r)==w,(name,i,len(r),r)
    return rows
S={}
S["CAM"]=(16,chk("CAM",[
"................",
".....KKKKK......",
"....KGGGGGK.....",
".KKKKKKKKKKKKKK.",
".KLLLLLLLLLLRRK.",
".KLLKKKKKKLLLLK.",
".KLKBBBBBBKLLLK.",
".KLKBWBBBBKLLLK.",
".KLKBBBBBBKLLLK.",
".KLLKKKKKKLLLLK.",
".KGGGGGGGGGGGGK.",
".KKKKKKKKKKKKKK."],16),
{"K":(10,12,24),"G":(110,120,140),"L":(180,190,205),"B":(40,110,230),"W":(255,255,255),"R":(255,60,60)})
S["SPY"]=(16,chk("SPY",[
"................",
".....KKKKKK.....",
"....KDDDDDDK....",
"....KDDDDDDK....",
"..KKKKKKKKKKKK..",
".KDDDDDDDDDDDDK.",
"..KKKKKKKKKKKK..",
"....KSSSSSSK....",
"...KSSSSSSSSK...",
"...KKKKKKKKKK...",
"...KKWKKKKWKK...",
"...KSSKKKKSSK...",
"...KSSSKKSSSK...",
"....KSSSSSSK....",
".....KKKKKK.....",
"................"],16),
{"K":(14,8,12),"D":(120,40,50),"S":(235,190,150),"W":(255,255,255)})
S["HAPPY"]=(16,chk("HAPPY",[
".....KKKKKK.....",
"...KKYYYYYYKK...",
"..KYYYYYYYYYYK..",
".KYYYYYYYYYYYYK.",
".KYYKKYYYYKKYYK.",
"KYYYKKYYYYKKYYYK",
"KYYYYYYYYYYYYYYK",
"KYYYYYYYYYYYYYYK",
"KYRRYYYYYYYYRRYK",
"KYYYKYYYYYYKYYYK",
".KYYYKKKKKKYYYK.",
".KYYYYKKKKYYYYK.",
"..KYYYYYYYYYYK..",
"...KKYYYYYYKK...",
".....KKKKKK.....",
"................"],16),
{"K":(30,20,10),"Y":(255,214,64),"R":(255,130,110)})
S["CHECK"]=(10,chk("CHECK",[
"..KKKKKK..",
".KGGGGGGK.",
"KGGGGGGWGK",
"KGGGGGWWGK",
"KGWGGWWGGK",
"KGWWWWGGGK",
"KGGWWGGGGK",
"KGGGGGGGGK",
".KGGGGGGK.",
"..KKKKKK.."],10),
{"K":(6,40,20),"G":(60,210,100),"W":(255,255,255)})
S["SPARK"]=(5,chk("SPARK",[
"..W..",
".WYW.",
"WYYYW",
".WYW.",
"..W.."],5),{"W":(255,255,255),"Y":(255,240,150)})
S["QMARK"]=(7,chk("QMARK",[
".WWWWW.",
"WW...WW",
".....WW",
"....WW.",
"...WW..",
"...WW..",
".......",
"...WW..",
"...WW.."],7),{"W":(255,255,255)})
# silueta punteada (procedural) 14x16
W,H=14,16
mask=[[0]*W for _ in range(H)]
for y in range(H):
    for x in range(W):
        cx=x+.5-W/2
        if y<=9:    ok=(cx/4.8)**2+((y+.5-4.8)/4.9)**2<=1.0      # cabeza
        elif y<=11: ok=abs(cx)<=1.6                                 # cuello
        else:       ok=abs(cx)<=(W/2-(1.6 if y==12 else 0.6 if y==13 else 0))  # hombros
        mask[y][x]=1 if ok else 0
rows=[]
for y in range(H):
    r=""
    for x in range(W):
        edge = mask[y][x] and (x in(0,W-1) or y in(0,H-1) or not all(0<=y+dy<H and 0<=x+dx<W and mask[y+dy][x+dx] for dx,dy in((1,0),(-1,0),(0,1),(0,-1))))
        r+= "O" if edge and (x+y)%2==0 else ("F" if mask[y][x] and not edge else ".")
    rows.append(r)
S["GHOST"]=(W,chk("GHOST",rows,W),{"O":(120,140,165),"F":(30,40,54)})
out=["// GENERADO por gen_sprites.py - no editar a mano.","// Cada sprite: 1 byte por pixel, 0 = transparente, 1..n = indice en su paleta (RGB565).","#pragma once","#include <stdint.h>",""]
def rgb565(c): r,g,b=c; return ((r&0xF8)<<8)|((g&0xFC)<<3)|(b>>3)
for name,(w,rows,pal) in S.items():
    keys=list(pal); h=len(rows)
    out.append(f"#define SPR_{name}_W {w}\n#define SPR_{name}_H {h}")
    out.append(f"static const uint16_t SPR_{name}_PAL[] = {{0x0000, "+", ".join(f"0x{rgb565(pal[k]):04X}" for k in keys)+"};")
    out.append(f"static const uint8_t SPR_{name}[{w*h}] = {{")
    for r in rows: out.append("  "+",".join(str(0 if c=='.' else keys.index(c)+1) for c in r)+",")
    out.append("};\n")
open("sprites.h","w").write("\n".join(out)); print("ok",{k:(v[0],len(v[1])) for k,v in S.items()})
