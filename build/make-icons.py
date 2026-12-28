# Icônes pixel originales façon années 90. Toby est réduit depuis son icône d'origine, palette et contour durs.
from PIL import Image, ImageDraw
import os,sys
O=os.path.join(os.path.dirname(__file__),'../src/ui/img/'); SRC=sys.argv[1]
K=(0,0,0,255);W=(255,255,255,255);G=(192,192,192,255);D=(128,128,128,255);Y=(255,255,0,255);N=(0,0,128,255);T=(0,128,128,255);R=(255,0,0,255);B=(0,0,255,255);L=(0,255,255,255);OL=(128,128,0,255);GR=(0,128,0,255);LG=(0,255,0,255);C=(0,0,0,0)
PAL=[(255,204,128),(230,166,97),(204,136,82),(153,94,64),(255,239,214),(255,255,255),(82,52,44),(64,136,122),(240,200,112),(224,152,130),(128,72,48)]
def near(p): return min(PAL,key=lambda q:sum((a-b)**2 for a,b in zip(p[:3],q)))
def toby(size,head):
    im=Image.open(SRC).convert('RGBA'); px=im.load()
    # fond blanc et ombre au sol → transparent
    ImageDraw.floodfill(im,(5,5),(0,0,0,0),thresh=60); 
    d=im.load()
    for y in range(870,1024):
        for x in range(1024):
            if d[x,y][3] and max(d[x,y][:3])-min(d[x,y][:3])<14: d[x,y]=(0,0,0,0)
    box=(150,95,874,620) if head else (150,95,874,900)
    im=im.crop(box); s=(size-2)/max(im.size); im=im.resize((round(im.width*s),round(im.height*s)),Image.BOX)
    out=Image.new('RGBA',(size,size),C); q=Image.new('RGBA',im.size,C)
    for y in range(im.height):
        for x in range(im.width):
            p=im.getpixel((x,y))
            if p[3]>120: q.putpixel((x,y),near(p)+(255,))
    ox,oy=(size-q.width)//2,(size-q.height)//2; out.paste(q,(ox,oy))
    e=out.copy()
    for y in range(size):
        for x in range(size):
            if out.getpixel((x,y))[3]==0 and any(0<=x+i<size and 0<=y+j<size and out.getpixel((x+i,y+j))[3] for i,j in((1,0),(-1,0),(0,1),(0,-1))): e.putpixel((x,y),(64,32,24,255))
    return e
def eyes(im,pts,big):
    d=ImageDraw.Draw(im)
    for x,y in pts:
        if big: d.rectangle((x,y,x+1,y+2),fill=(48,24,24,255)); im.putpixel((x,y),W)
        else: im.putpixel((x,y),(32,16,16,255)); im.putpixel((x,y+1),(32,16,16,255))
    return im
t32=toby(32,False); t16=toby(16,True); h32=toby(32,True); t48=toby(48,False)
# 16 px : dessiné à la main, une réduction ne serait pas lisible
FACE=["................","....oooooooo....",".ooottttttttooo.","obbotttcctttobbo","obbotttcctttobbo","obbotktcctktobbo","obbotktcctktobbo","obbottccccttobbo","obboccnnnnccobbo",".oooccnnnnccooo.","...occcnnccco...","...ocnccccnco...","....ocnnnnco....",".....oggggo.....","......oyyo......","................"]
COL={'.':C,'o':(64,32,24,255),'t':(230,166,97,255),'b':(153,94,64,255),'c':(255,239,214,255),'k':K,'n':(82,52,44,255),'g':T,'y':(255,204,64,255)}
t16=Image.new('RGBA',(16,16),C)
for y,r in enumerate(FACE):
    for x,c in enumerate(r): t16.putpixel((x,y),COL[c])
for n,i in(('toby-32',t32),('toby-16',t16),('tray-16',t16),('tray-32',h32),('toby-48',t48)): i.save(O+n+'.png')
def off(i):
    j=i.convert('LA').convert('RGBA'); s=i.width; d=ImageDraw.Draw(j); u=s//2
    d.rectangle((s-u,s-u,s-1,s-1),fill=R,outline=K); w=u//8; a=s-u+u//4; b=s-u//4-1; d.rectangle((a,a,a+w,b),fill=W); d.rectangle((b-w,a,b,b),fill=W); return j
off(t16).save(O+'tray-off-16.png'); off(h32).save(O+'tray-off-32.png')
t32.resize((256,256),Image.NEAREST).save(O+'icon-256.png')
t32.resize((256,256),Image.NEAREST).save(os.path.join(os.path.dirname(__file__),'icon.ico'),sizes=[(16,16),(32,32),(48,48),(256,256)],append_images=[t16,t32,t48])
def new(): i=Image.new('RGBA',(32,32),C); return i,ImageDraw.Draw(i)
i,d=new(); d.polygon([(15,2),(16,2),(30,28),(29,30),(2,30),(1,28)],fill=Y,outline=K); d.line([(30,29),(29,30),(3,30)],fill=OL); d.rectangle((14,10,17,20),fill=K); d.point([(14,20),(17,20),(14,10),(17,10)],fill=Y); d.rectangle((14,23,17,26),fill=K); i.save(O+'warn.png')
i,d=new(); d.ellipse((2,2,29,29),fill=B,outline=K); d.polygon([(7,6),(14,4),(17,8),(13,12),(14,17),(9,19),(5,14),(4,11)],fill=LG); d.polygon([(19,13),(26,10),(28,15),(25,23),(20,26),(18,20)],fill=LG); d.arc((2,2,29,29),200,280,fill=L); d.line([(8,6),(11,4)],fill=W); i.save(O+'web.png')
i,d=new(); d.rectangle((3,3,28,22),fill=G,outline=K); d.line([(4,21),(4,4),(27,4)],fill=W); d.line([(27,5),(27,21),(5,21)],fill=D); d.rectangle((6,6,25,18),fill=T,outline=K); d.rectangle((9,9,17,14),fill=G,outline=K); d.rectangle((9,9,17,10),fill=N); d.rectangle((12,23,19,25),fill=G,outline=K); d.rectangle((7,26,24,29),fill=G,outline=K); d.line([(9,28),(14,28)],fill=GR); i.save(O+'pc.png')
i,d=new(); d.ellipse((3,8,16,21),fill=Y,outline=K); d.ellipse((7,12,11,16),fill=C,outline=K); d.rectangle((16,13,29,16),fill=Y,outline=K); d.rectangle((22,16,24,20),fill=Y,outline=K); d.rectangle((26,16,28,21),fill=Y,outline=K); d.line([(17,14),(28,14)],fill=W); i.save(O+'key.png')
i,d=new(); d.rectangle((4,4,27,27),fill=G,outline=K); d.line([(5,26),(5,5),(26,5)],fill=W); d.line([(26,6),(26,26),(6,26)],fill=D); d.rectangle((10,10,13,21),fill=K); d.rectangle((18,10,21,21),fill=K); i.save(O+'pause.png')
i,d=new(); d.rectangle((4,4,27,27),fill=G,outline=K); d.line([(5,26),(5,5),(26,5)],fill=W); d.line([(26,6),(26,26),(6,26)],fill=D); d.polygon([(12,9),(12,22),(21,15.5)],fill=GR,outline=K); i.save(O+'play.png')
i,d=new(); d.rectangle((6,2,22,29),fill=OL,outline=K); d.rectangle((8,4,20,29),fill=K); d.polygon([(8,4),(17,7),(17,31),(8,29)],fill=Y,outline=K); d.point((15,18),fill=K); d.line([(20,16),(29,16)],fill=R,width=2); d.polygon([(26,12),(30,16),(26,20)],fill=R); i.save(O+'exit.png')
i,d=new(); d.arc((5,5,26,26),20,300,fill=GR,width=4); d.polygon([(19,3),(29,8),(20,13)],fill=GR,outline=K); i.save(O+'restart.png')
i,d=new(); d.rectangle((5,3,26,29),fill=W,outline=K); d.rectangle((5,3,26,7),fill=N,outline=K); [d.line([(8,y),(23 if y%4 else 19,y)],fill=D) for y in range(11,28,3)]; i.save(O+'log.png')
t32.resize((1024,1024),Image.NEAREST).save(os.path.join(os.path.dirname(__file__),'icon.icns'))
# Bandeaux de l'installeur (BMP 164x314 et 150x57)
bg=Image.new('RGB',(164,314)); px=bg.load()
for y in range(314):
    for x in range(164): v=y/313; px[x,y]=(0,int(128*(1-v)),int(128*(1-v)+100*v))
big=t48.resize((144,144),Image.NEAREST); bg.paste(big,(10,120),big); d=ImageDraw.Draw(bg)
for k in range(12): d.rectangle((k*14,300,k*14+6,306),fill=[(255,0,0),(255,255,0),(0,255,0),(0,255,255)][k%4])
bg.save(os.path.join(os.path.dirname(__file__),'installerSidebar.bmp')); bg.save(os.path.join(os.path.dirname(__file__),'uninstallerSidebar.bmp'))
hd=Image.new('RGB',(150,57),(255,255,255)); hd.paste(t48,(96,5),t48); hd.save(os.path.join(os.path.dirname(__file__),'installerHeader.bmp'))
s=Image.new('RGBA',(32*6*5+10,220),(192,192,192,255))
for n,f in enumerate(['toby-48','toby-32','tray-32','toby-16','tray-off-32','warn','web','pc','key','pause','play','exit','restart','log']):
    m=Image.open(O+f+'.png'); m=m.resize((m.width*3,m.height*3),Image.NEAREST); s.paste(m,(5+(n%8)*110 if f!='toby-48' else 5,5+(n//8)*110),m)
s.save('/tmp/icons.png')
