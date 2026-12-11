"""Dependency-free integration tests for raw RGB compositing."""
import os
import pathlib
import subprocess
import sys
import tempfile

binary = sys.argv[1]
# Nonmultiple-of-tile width tests the final partial column tile.
w,h = 131,7
bg = bytes([80,100,150])*(w*h)
fg = b''.join(bytes([0,255,0] if (x+y)%5<2 else [190,70,30]) for y in range(h) for x in range(w))
with tempfile.TemporaryDirectory() as tmp:
    source=pathlib.Path(tmp)/'input.rgb'; target=pathlib.Path(tmp)/'output.rgb'
    source.write_bytes(bg+fg+fg)
    env=dict(os.environ,OMP_NUM_THREADS='2')
    cmd=[binary,'--input-rgb',str(source),'--output-rgb',str(target),'--width',str(w),'--height',str(h),'--first-frame-background','--no-display','--temporal','0','--despill','0']
    def run(extra,ok=True):
        p=subprocess.run(cmd+extra,env=env,capture_output=True)
        assert (p.returncode==0)==ok,p.stderr.decode()
    run(['--feather','0'])
    expected=b''.join(bg[i:i+3] if fg[i+1]==255 else fg[i:i+3] for i in range(0,len(fg),3))
    assert target.read_bytes()==bg+expected+expected
    # Compare tiled blur against an independent 2D reference with clamped borders.
    for r in (1,3,8):
        run(['--feather',str(r)])
        out=target.read_bytes(); assert out[:len(bg)]==bg
        assert out[len(bg):2*len(bg)]==out[2*len(bg):]
        for y in range(h):
            for x in range(w):
                total=sum((min(w-1,max(0,x+dx))+min(h-1,max(0,y+dy)))%5>=2 for dy in range(-r,r+1) for dx in range(-r,r+1))
                a=total/(2*r+1)**2; j=(y*w+x)*3
                for c in range(3):
                    want=int(a*fg[j+c]+(1-a)*bg[j+c]+0.5)
                    assert abs(out[len(bg)+j+c]-want)<=1,(r,x,y,c)
    run(['--hue','nan'],False); run(['--color','#0gff00'],False); run(['--width','131x'],False)
    source.write_bytes(bg+b'\x00'); run(['--feather','0'],False)
print('PASS: exact pixels, tiled feathering (r=1,3,8), stable temporal-off frames, malformed CLI, truncated input')
