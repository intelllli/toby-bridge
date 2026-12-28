# Police pixel « Toby Sans 98 » : contours carrés tirés de la grille 13 px de ms_sans_serif.ttf (projet Wine, LGPL 2.1+)
import sys
from fontTools.ttLib import TTFont
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen
SRC='/usr/share/wine/fonts/ms_sans_serif.ttf'; U=100; EM=13*U
t=TTFont(SRC); cm=t.getBestCmap(); names=t.getGlyphOrder()
i=[s.bitmapSizeTable.ppemY for s in t['EBLC'].strikes].index(13)
data=t['EBDT'].strikeData[i]; loc=t['EBLC'].strikes[i]
metrics={}
for st in loc.indexSubTables:
    for n in st.names:
        m=getattr(st,'metrics',None)
        if m: metrics[n]=m
keep={c:g for c,g in cm.items() if (0x20<=c<0x250 or 0x2010<=c<=0x20ac or c in (0x2122,0x2190,0x2191,0x2192,0x2193,0x25a0,0x25cf)) and g in data}
def grid(n):
    g=data[n]; m=getattr(g,'metrics',None) or metrics.get(n); g.metrics=m
    h,w=m.height,m.width; bx=getattr(m,'BearingX',getattr(m,'horiBearingX',0)); by=getattr(m,'BearingY',getattr(m,'horiBearingY',0)); ad=getattr(m,'Advance',getattr(m,'horiAdvance',0))
    rows=[]
    for y in range(h):
        r=g.getRow(y,bitDepth=1,metrics=m) if w else b''
        rows.append([(r[x>>3]>>(7-(x&7)))&1 for x in range(w)])
    return rows,bx,by,ad
def build(bold,out):
    order=['.notdef']+sorted(set(keep.values())); gl={};hm={}
    for n in order:
        pen=TTGlyphPen(None); ad=6
        if n!='.notdef':
            rows,bx,by,ad=grid(n)
            for y,r in enumerate(rows):
                if bold: r=[1 if (x<len(r) and r[x]) or (x and r[x-1]) else 0 for x in range(len(r)+1)]
                x=0
                while x<len(r):
                    if r[x]:
                        e=x
                        while e<len(r) and r[e]: e+=1
                        X0,X1,Y1=(bx+x)*U,(bx+e)*U,(by-y)*U; Y0=Y1-U
                        pen.moveTo((X0,Y0));pen.lineTo((X0,Y1));pen.lineTo((X1,Y1));pen.lineTo((X1,Y0));pen.closePath(); x=e
                    else: x+=1
            if bold: ad+=1
        gl[n]=pen.glyph(); hm[n]=(ad*U,0)
    fb=FontBuilder(EM,isTTF=True); fb.setupGlyphOrder(order); fb.setupCharacterMap(keep); fb.setupGlyf(gl)
    fb.setupHorizontalMetrics({n:(a,gl[n].xMin if hasattr(gl[n],'xMin') and gl[n].numberOfContours else 0) for n,(a,_) in hm.items()})
    fb.setupHorizontalHeader(ascent=11*U,descent=-2*U)
    fb.setupNameTable({'familyName':'Toby Sans 98','styleName':'Bold' if bold else 'Regular','psName':'TobySans98-'+('Bold' if bold else 'Regular'),'fullName':'Toby Sans 98'+(' Bold' if bold else ''),'copyright':'Dérivée de ms_sans_serif.ttf, projet Wine, LGPL 2.1 ou ultérieure','licenseDescription':'LGPL-2.1-or-later'})
    fb.setupOS2(sTypoAscender=11*U,sTypoDescender=-2*U,usWinAscent=11*U,usWinDescent=2*U,usWeightClass=700 if bold else 400); fb.setupPost()
    fb.font.flavor='woff2' if out.endswith('woff2') else None; fb.save(out); print(out,len(order))
import os
T=os.path.dirname(os.path.abspath(__file__))+'/../ios/LoopCtrlApp/Toby/Resources/'
if os.path.isdir(T): build(False,T+'toby98.ttf'); build(True,T+'toby98-bold.ttf')
build(False,'../src/ui/fonts/toby98.woff2'); build(True,'../src/ui/fonts/toby98-bold.woff2')
