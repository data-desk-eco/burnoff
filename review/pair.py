import sys,os,csv,json,glob,math,io,urllib.request as u
from concurrent.futures import ThreadPoolExecutor
import numpy as np,pyproj
from PIL import Image,ImageDraw
d=sys.argv[1].rstrip('/');v=next(csv.DictReader(open(d+'/views.csv')))
n,e,x0,y0=v['name'],v['crs'],float(v['x0']),float(v['ytop'])
f,r,E=d+'/esri.jpg',2.5,20037508.34
if not os.path.exists(f):
  z=math.ceil(math.log2(156543*math.cos(math.radians(float(v['lat'])))/r))
  X,Y=np.meshgrid(x0+np.arange(int(v['w'])*4)*r+r/2,
                  y0-np.arange(int(v['h'])*4)*r-r/2)
  T=pyproj.Transformer.from_crs(e,3857,always_xy=True).transform
  s=2**z*128/E;mx,my=T(X,Y);px,py=(mx+E)*s,(E-my)*s
  i,j=int(px.min())//256,int(py.min())//256
  m=np.zeros(((int(py.max())//256-j+1)*256,(int(px.max())//256-i+1)*256,3),
    'uint8')
  def get(t):
    a,b=t;q=f'https://server.arcgisonline.com/ArcGIS/rest/services/'\
      f'World_Imagery/MapServer/tile/{z}/{b}/{a}'
    try:m[(b-j)*256:,(a-i)*256:][:256,:256]=Image.open(io.BytesIO(
      u.urlopen(q,timeout=60).read())).convert('RGB')
    except Exception:pass
  with ThreadPoolExecutor(8) as p:list(p.map(get,[(a,b)
    for a in range(i,i+m.shape[1]//256) for b in range(j,j+m.shape[0]//256)]))
  Image.fromarray(m[py.astype(int)-j*256,px.astype(int)-i*256]).save(f,
    quality=90)
im=Image.open(f).convert('RGB');k=im.width/int(v['w'])/10
T=pyproj.Transformer.from_crs(4326,e,always_xy=True).transform
o=Image.new('RGBA',im.size);g=ImageDraw.Draw(o)
p=d+'/plants.geojson'
for q in json.load(open(p))['features'] if os.path.exists(p) else []:
  c=q['geometry']['coordinates']
  for P in c if q['geometry']['type']=='MultiPolygon' else [c]:
    for h,R in enumerate(P):
      xy=[((x-x0)*k,(y0-y)*k) for x,y in(T(*a[:2]) for a in R)]
      g.polygon(xy,fill=(0,255,255,90*(h<1)))
      g.line(xy+xy[:1],fill=(0,255,255),width=4)
a=Image.alpha_composite(im.convert('RGBA'),o).convert('RGB')
L={r['name']:r['note'] for c in glob.glob(os.path.dirname(
  os.path.abspath(__file__))+'/*.csv') for r in csv.DictReader(open(c))}
w=im.width;b=Image.new('RGB',(2*w+12,im.height+60),'#101c27')
b.paste(im,(0,60));b.paste(a,(w+12,60))
ImageDraw.Draw(b).text((16,14),L.get(n,n),font_size=34,fill='white')
b.thumbnail((2400,2400));b.save(sys.argv[2] if sys.argv[2:] else
  d+'/pair.jpg',quality=85)
