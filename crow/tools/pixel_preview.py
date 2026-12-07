import os; CROW = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
import sys; sys.path.insert(0, os.path.join(CROW, 'tools', 'pylib'))
import numpy as np
from PIL import Image, ImageDraw
exec(open(os.path.join(CROW, 'tools', 'crow_bg.py'),encoding="utf-8").read().split("# ── background")[0])
# 8-bit palette: blacks/greys, edge blue-grey, gold, reds
PAL=np.array([[0,0,0],[18,18,22],[34,34,40],[56,56,66],[84,94,108],[120,130,145],
              [110,72,20],[170,120,30],[220,170,50],[255,220,120],
              [120,10,10],[200,20,20],[255,60,40],[255,200,120]],float)
def pixelate(im,b):
    w,h=im.size
    im2=Image.new('RGBA',(w+2*b,h+2*b)); im2.paste(im,(b,b)); im=im2; w,h=im.size
    sm=im.resize((w//b,h//b),Image.BOX)
    a=np.asarray(sm,float)
    rgb=a[...,:3]; al=a[...,3]
    d=((rgb[...,None,:]-PAL[None,None])**2).sum(-1); q=PAL[d.argmin(-1)]
    m=al>100
    ring=np.zeros_like(m)
    for dy,dx in ((1,0),(-1,0),(0,1),(0,-1)): ring|=np.roll(np.roll(m,dy,0),dx,1)
    ring&=~m
    q=np.where(ring[...,None],np.array([96,108,124],float),q)
    al=np.where(m|ring,255,0)
    out=np.dstack([q,al]).astype(np.uint8)
    return Image.fromarray(out,"RGBA").resize((w//b*b,h//b*b),Image.NEAREST)
W2,H2=320,480
yy=np.mgrid[0:H2,0:W2][0]
bg=np.zeros((H2,W2,3)); bg[:]=np.array([8,18,34])*(1-yy/H2)[...,None]
outs=[]
for lab,b in (("NOW",1),("4 PX",4),("6 PX",6),("8 PX",8)):
    c=crow if b==1 else pixelate(crow,b)
    im=Image.fromarray(np.uint8(bg)).convert("RGBA"); im.alpha_composite(c,(34-(0 if b==1 else b),112-(0 if b==1 else b)))
    im=im.convert("RGB"); ImageDraw.Draw(im).text((8,6),lab,fill=(255,255,255)); outs.append(im)
sh=Image.new("RGB",(4*330-10,480))
for i,im in enumerate(outs): sh.paste(im,(i*330,0))
sh.save(os.path.join(CROW, 'previews', 'pixel-sheet.png')); print("ok")
