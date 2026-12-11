#!/usr/bin/env python3
"""Generate synthetic input, run the real C++ compositor, verify pixels and render demo assets."""
import argparse
import math
import os
from pathlib import Path
import subprocess
import tempfile
from PIL import Image, ImageDraw, ImageFont

W, H, N, FPS = 360, 240, 64, 16
ROOT = Path(__file__).resolve().parents[1]

def font(size, bold=False):
    name = 'DejaVuSans-Bold.ttf' if bold else 'DejaVuSans.ttf'
    try:
        return ImageFont.truetype(name, size)
    except OSError:
        return ImageFont.load_default()

def scene():
    im = Image.new('RGB', (W, H), '#d7c6ae'); d = ImageDraw.Draw(im)
    for y in range(168):
        c = (222-y//7, 213-y//7, 195-y//8)
        d.line((0,y,W,y), fill=c)
    d.rectangle((0,168,W,H),fill='#9d755b'); d.rectangle((0,163,W,169),fill='#f1e5d1')
    for x in range(-150,510,42):
        d.line((180+(x-180)*.45,169,x,240), fill='#795944',width=1)
    for y in [183,204,232]: d.line((0,y,W,y),fill='#89634d')
    # Window, mountains, and fine mullions make the reconstructed pattern obvious.
    d.rounded_rectangle((24,23,151,143),radius=3,fill='#806951')
    d.rectangle((29,28,146,138),fill='#b9dbe6')
    d.ellipse((111,37,129,55),fill='#fff0c2')
    d.polygon([(29,106),(59,59),(90,104),(113,76),(146,111),(146,138),(29,138)],fill='#7495a0')
    d.polygon([(29,122),(72,91),(111,118),(146,97),(146,138),(29,138)],fill='#496e81')
    d.line((87,28,87,138),fill='#f8ead5',width=4); d.line((29,82,146,82),fill='#f8ead5',width=4)
    d.rectangle((200,99,337,106),fill='#7c5039')
    d.rectangle((212,106,218,162),fill='#7c5039'); d.rectangle((321,106,327,162),fill='#7c5039')
    for x,h,c in [(208,31,'#af5b47'),(221,42,'#527c9b'),(234,35,'#d7a353'),(246,28,'#895d78'),(257,45,'#53747b')]:
        d.rectangle((x,98-h,x+10,98), fill=c); d.line((x+2,91,x+8,91),fill='#eddfc9')
    d.ellipse((292,54,324,85),fill='#c88a5d'); d.rectangle((300,81,315,98),fill='#c88a5d')
    d.rounded_rectangle((179,17,261,53),radius=3,fill='#f2e5d3',outline='#9d8064',width=2)
    d.text((191,28),'STUDIO',font=font(13,True),fill='#6d5448')
    d.ellipse((112,201,253,224),fill='#af9580'); d.ellipse((125,203,240,221),outline='#cdb09a',width=2)
    return im

def foreground(bg, i):
    im = bg.copy()
    if i == 0: return im
    # A moving green fabric panel on a visible amber rod, no person or camera footage.
    x = int(172 + 85*math.sin(2*math.pi*(i-1)/(N-1)))
    y = 52 + int(5*math.sin(i*.22)); half=49
    d = ImageDraw.Draw(im)
    for u in range(-half,half+1):
        fold = math.sin(u*.23 + i*.12); bottom = y+126+int(5*math.sin(u*.13+i*.17))
        d.line((x+u,y+3,x+u,bottom),fill=(int(13+5*fold),int(159+45*fold),int(31+9*fold)))
    d.rounded_rectangle((x-half-9,y-4,x+half+9,y+4), radius=4, fill='#d89b55',outline='#734e34',width=1)
    d.ellipse((x-5,y-10,x+5,y),fill='#d89b55',outline='#734e34')
    return im

def card(a,b,idx):
    out=Image.new('RGB',(760,320),'#14202c'); d=ImageDraw.Draw(out)
    d.text((16,8),'INVISIBLE CLOTH',font=font(17,True),fill='#f2f5f7')
    d.text((744,11),'CPU CHROMA KEY  /  SYNTHETIC DEMO',font=font(11,True),fill='#9bb2c3',anchor='ra')
    for x,im,label in [(16,a,'01  INPUT / GREEN FABRIC'),(384,b,'02  C++ COMPOSITE')]:
        d.text((x,36),label,font=font(12,True),fill='#a8c9d9')
        out.paste(im,(x,55)); d.rectangle((x-1,54,x+W,55+H),outline='#506779')
    d.text((16,302),'Clean plate captured first  •  Matching pixels replaced with background',font=font(11),fill='#b4c6d1')
    d.text((744,302),f'{idx:02d}/{N-1:02d}',font=font(11),fill='#b4c6d1',anchor='ra')
    return out

def main():
    p=argparse.ArgumentParser(); p.add_argument('--binary',type=Path,default=ROOT/'build/invisible_cloth'); p.add_argument('--out',type=Path,default=ROOT/'docs'); args=p.parse_args()
    args.out.mkdir(parents=True,exist_ok=True)
    bg=scene(); inputs=[foreground(bg,i) for i in range(N)]
    with tempfile.TemporaryDirectory() as tmp:
        inp=Path(tmp)/'input.rgb'; out=Path(tmp)/'output.rgb'; exact=Path(tmp)/'exact.rgb'
        inp.write_bytes(b''.join(im.tobytes() for im in inputs))
        cmd=[str(args.binary.resolve()),'--input-rgb',str(inp),'--width',str(W),'--height',str(H),'--fps',str(FPS),'--first-frame-background','--no-display','--frames',str(N)]
        env=dict(os.environ); env.setdefault('OMP_NUM_THREADS','4')
        subprocess.run(cmd+['--output-rgb',str(out),'--temporal','0.12','--feather','1'],check=True,env=env)
        subprocess.run(cmd+['--output-rgb',str(exact),'--temporal','0','--feather','0'],check=True,env=env)
        raw=out.read_bytes(); ref=exact.read_bytes(); size=W*H*3
        assert len(raw)==len(ref)==size*N, 'Incorrect number of output bytes'
        bgbytes=bg.tobytes(); assert ref[:size]==bgbytes
        # All deliberately green fabric pixels must exactly match the background;
        # every other pixel (including the moving rod) must remain unchanged.
        checked=0
        for i,im in enumerate(inputs):
            pix=im.tobytes(); expected=bytearray(pix)
            for j in range(0,size,3):
                r,g,b=pix[j:j+3]
                if g>2*max(r,b): expected[j:j+3]=bgbytes[j:j+3]; checked+=1
            assert ref[i*size:(i+1)*size]==expected, f'Pixel regression at frame {i}'
        print(f'PASS: exact composite across {N} frames ({checked:,} keyed pixels).')
        cards=[card(inputs[i],Image.frombytes('RGB',(W,H),raw[i*size:(i+1)*size]),i) for i in range(1,N)]
        cards[12].save(args.out/'demo.png',optimize=True)
        # Shared adaptive palette keeps the GIF compact and colors consistent.
        palette=cards[12].quantize(colors=128)
        frames=[im.quantize(palette=palette,dither=Image.Dither.NONE) for im in cards]
        frames[0].save(args.out/'demo.gif',save_all=True,append_images=frames[1:],duration=round(1000/FPS),loop=0,optimize=True,disposal=1)
        print('Saved',args.out/'demo.png','and',args.out/'demo.gif')
if __name__=='__main__': main()
