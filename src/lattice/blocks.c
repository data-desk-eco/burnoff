#define _XOPEN_SOURCE 700
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define P(n,d) (getenv(n)?atof(getenv(n)):(d))
#define N(t,n) ((t*)calloc((n)+1,sizeof(t)))
#define FOR(i,n) for(int i=0;i<(int)(n);i++)
#define MIN(a,b) ((a)<(b)?(a):(b))
#define MAX(a,b) ((a)>(b)?(a):(b))
typedef float F;typedef unsigned char B;
typedef struct{int x0,y0,x1,y1,n,th,grid;double cx,cy,st;}R;
typedef struct{int kind,id,plant,th,lit;double ha;char*g;}Ft;
static int W,H,w,h,crs,nf;static double X0,Y0;static char dir[400];
static Ft*ft;

static F*rd(const char*n){
  char p[512];snprintf(p,512,"%s/%s.f32",dir,n);FILE*f=fopen(p,"rb");
  if(!f)return 0;
  F*a=N(F,W*H);if(fread(a,4,W*H,f)!=(size_t)W*H)free(a),a=0;
  fclose(f);return a;}
static void wr(const char*n,F*a){
  char p[512];snprintf(p,512,"%s/%s.f32",dir,n);FILE*f=fopen(p,"wb");
  fwrite(a,4,W*H,f);fclose(f);}
static F nz(F x,F lo,F hi){x=(x-lo)/(hi-lo);return x<0?0:x>1?1:x;}

static void gauss(F*a,int w,int h,double s,int o){
  int r=4*s+.5;F k[2][2*r+1],t=0,*b=N(F,(size_t)w*h),*p=N(F,w+2*r);
  for(int i=-r;i<=r;i++)t+=k[0][i+r]=exp(-i*i/(2*s*s));
  for(int i=-r;i<=r;i++)k[0][i+r]/=t,k[1][i+r]=-i/(s*s)*k[0][i+r];
  FOR(y,h){
    F*q=a+(size_t)y*w,*d=b+(size_t)y*w,*c=k[o==1];
    FOR(x,w+2*r){int j=x-r;p[x]=q[j<0?MIN(-j-1,w-1):j>=w?MAX(2*w-j-1,0):j];}
    FOR(x,w){F v=0;FOR(i,2*r+1)v+=c[i]*p[x+i];d[x]=v;}}
  FOR(y,h){
    F*d=a+(size_t)y*w;memset(d,0,4*w);
    FOR(i,2*r+1){
      int j=y+i-r;j=j<0?MIN(-j-1,h-1):j>=h?MAX(2*h-j-1,0):j;
      F*q=b+(size_t)j*w,c=k[o==2][i];FOR(x,w)d[x]+=c*q[x];}}
  free(b);free(p);}

static void tap(int i,int n,int c,int*q,F*k){
  double s=(i+.5)/4-.5,f=floor(s),u=s-f;
  FOR(j,4)q[j]=MIN(MAX((int)f-1+j,0),n-1);
  if(c)k[0]=(-u*u*u+2*u*u-u)/2,k[1]=(3*u*u*u-5*u*u+2)/2,
    k[2]=(-3*u*u*u+4*u*u+u)/2,k[3]=(u*u*u-u*u)/2;
  else k[0]=k[3]=0,k[1]=1-u,k[2]=u;}
static F*up(F*a,int c){
  F*t=N(F,(size_t)w*H),*o=N(F,(size_t)w*h),k[4];int q[4];
  FOR(x,w){tap(x,W,c,q,k);FOR(y,H){
    F*p=a+y*W;t[(size_t)y*w+x]=k[0]*p[q[0]]+k[1]*p[q[1]]+k[2]*p[q[2]]
      +k[3]*p[q[3]];}}
  FOR(y,h){tap(y,H,c,q,k);F*d=o+(size_t)y*w;FOR(j,4){
    F*p=t+(size_t)q[j]*w,e=k[j];FOR(x,w)d[x]+=e*p[x];}}
  free(t);return o;}

static void dil(B*m,int w,int h,int r,int e){
  B*g=N(B,(size_t)w*h);int hw[r+1];
  FOR(i,r+1)hw[i]=sqrt(r*r-i*i);
  FOR(y,h)FOR(x,w){size_t i=(size_t)y*w+x;
    g[i]=m[i]!=e?0:y?MIN(g[i-w]+1,r+1):r+1;}
  for(int y=h-2;y>=0;y--)FOR(x,w){size_t i=(size_t)y*w+x;
    g[i]=MIN(g[i],g[i+w]+1);}
  FOR(y,h){B*q=g+(size_t)y*w,*o=m+(size_t)y*w;FOR(x,w){
    int a=MAX(x-r,0),b=MIN(x+r,w-1),v=0;
    for(int j=a;j<=b&&!v;j++)v=q[j]<=hw[abs(j-x)];
    o[x]=v!=e;}}
  free(g);}

static int lab(B*m,int*l,int w,int h,int c8){
  size_t nn=(size_t)w*h;int n=0,*st=N(int,nn);memset(l,0,nn*sizeof*l);
  for(size_t i=0;i<nn;i++)if(m[i]&&!l[i]){
    int sp=0;st[sp++]=i;l[i]=++n;
    while(sp){
      int p=st[--sp],x=p%w,y=p/w;
      for(int dy=-1;dy<2;dy++)for(int dx=-1;dx<2;dx++){
        int X=x+dx,Y=y+dy,q=Y*w+X;
        if((c8||!dx||!dy)&&X>=0&&Y>=0&&X<w&&Y<h&&m[q]&&!l[q])
          l[q]=n,st[sp++]=q;}}}
  free(st);return n;}

static R*props(int*l,int k){
  R*r=N(R,k);FOR(i,k)r[i].x0=w,r[i].y0=h;
  FOR(y,h)FOR(x,w){int j=l[(size_t)y*w+x];if(j--){
    R*p=r+j;p->n++;p->cx+=x;p->cy+=y;p->x0=MIN(p->x0,x);p->y0=MIN(p->y0,y);
    p->x1=MAX(p->x1,x+1);p->y1=MAX(p->y1,y+1);}}
  FOR(i,k)r[i].cx/=r[i].n,r[i].cy/=r[i].n;
  return r;}

static int cmp(const void*a,const void*b){
  const int*p=a,*q=b;return p[0]!=q[0]?p[0]-q[0]:p[1]-q[1];}
static int cmpf(const void*a,const void*b){
  return(*(F*)a>*(F*)b)-(*(F*)a<*(F*)b);}
static double hull(int(*p)[2],int n){
  qsort(p,n,sizeof*p,cmp);int(*q)[2]=malloc(sizeof(int[2])*(2*n+2)),m=0;
  FOR(s,2){int b=m;
    for(int i=s?n-1:0;s?i>=0:i<n;i+=s?-1:1){
      while(m>b+1&&(long)(q[m-1][0]-q[m-2][0])*(p[i][1]-q[m-2][1])-
        (long)(q[m-1][1]-q[m-2][1])*(p[i][0]-q[m-2][0])<=0)m--;
      q[m][0]=p[i][0];q[m++][1]=p[i][1];}
    m--;}
  double a=0;
  FOR(i,m){int j=(i+1)%m;a+=(double)q[i][0]*q[j][1]-(double)q[j][0]*q[i][1];}
  free(q);return fabs(a)/2;}

static int peak(double*g,double*st){
  double s[90],m=0,t=0;int b=0;
  FOR(i,90){s[i]=0;for(int j=-8;j<9;j++)
    s[i]+=g[(i+j+90)%90]*exp(-j*j/8.);}
  FOR(i,90){t+=s[i];if(s[i]>m)m=s[i],b=i;}
  *st=m/MAX(t/90,1e-9);return b;}

static int root(int *pa,int a){
  while(pa[a]!=a)a=pa[a]=pa[pa[a]];
  return a;}

static void join(int *pa,int a,int b){
  a=root(pa,a);b=root(pa,b);
  pa[MAX(a,b)]=MIN(a,b);}

static int angles(R *rg,int k,int *owner,int *lit,B *bn,F *wt){
  int n=W*H,*queue=N(int,n),*pa=N(int,k+1),*seen=N(int,n+1);
  B *dist=N(B,n);
  int tail=0,strong=0;
  FOR(i,k+1)pa[i]=i;
  FOR(i,n)if(owner[i]){
    queue[tail++]=i;
    if(lit&&lit[i]){
      int *a=seen+lit[i];
      if(*a)join(pa,*a,owner[i]);
      else *a=owner[i];}}
  for(int p=0;p<tail;p++){
    int i=queue[p],x=i%W;
    int adj[]={x?i-1:-1,x+1<W?i+1:-1,i-W,i+W};
    FOR(j,4){
      int a=adj[j];
      if(a<0||a>=n)continue;
      if(!owner[a]){
        if(dist[i]==15)continue;
        owner[a]=owner[i];dist[a]=dist[i]+1;queue[tail++]=a;}
      else if(owner[i]!=owner[a]&&dist[i]+dist[a]<30)
        join(pa,owner[i],owner[a]);}}
  double (*hist)[90]=calloc(k+1,sizeof *hist);
  FOR(p,tail){
    int i=queue[p];hist[root(pa,owner[i])][bn[i]]+=wt[i];}
  FOR(r,k){
    R *p=rg+r;
    int a=root(pa,r+1);
    double st;
    int th=peak(hist[a],&st);
    p->grid=p->th;
    int local=p->n>=15*1600&&p->st>=1.3;
    strong+=local;
    int delta=abs(p->th-th);
    if(st>=1.3&&(!local||MIN(delta,90-delta)<=3))p->grid=th;}
  free(hist);free(queue);free(pa);free(seen);free(dist);
  return strong;}

static void ll(double E,double No,double*lo,double*la){
  double f=1/298.257223563,n=f/(2-f),
    A=6378137/(1+n)*(1+n*n/4+n*n*n*n/64)*.9996,
    b[]={n/2-2*n*n/3+37*n*n*n/96,n*n/48+n*n*n/15,17*n*n*n/480},
    d[]={2*n-2*n*n/3-2*n*n*n,7*n*n/3-8*n*n*n/5,56*n*n*n/15},
    x=(No-(crs/100==327)*1e7)/A,y=(E-5e5)/A,X=x,Y=y;
  FOR(j,3)X-=b[j]*sin(2*(j+1)*x)*cosh(2*(j+1)*y),
    Y-=b[j]*cos(2*(j+1)*x)*sinh(2*(j+1)*y);
  double c=asin(sin(X)/cosh(Y)),p=c;
  FOR(j,3)p+=d[j]*sin(2*(j+1)*c);
  *la=p*180/M_PI;*lo=crs%100*6-183+atan2(sinh(Y),cos(X))*180/M_PI;}

static int big(B*G,int R_,int C,int*o){
  int hh[C+1],st[2*C+2],best=0;memset(hh,0,sizeof hh);
  FOR(r,R_){
    int sp=0;FOR(c,C)hh[c]=G[r*C+c]?hh[c]+1:0;
    FOR(c,C+1){
      int cur=c<C?hh[c]:0,s=c;
      while(sp&&st[2*sp-1]>=cur){
        int s0=st[2*--sp],q=st[2*sp+1],a=q*(c-s0);
        if(a>best)best=a,o[0]=r-q+1,o[1]=s0,o[2]=r+1,o[3]=c;
        s=s0;}
      st[2*sp]=s;st[2*sp+++1]=cur;}}
  return best;}

typedef struct{double c,s,ua,vb,x0,y0,cell;}G_;
static void pt(FILE*o,G_*g,double U,double V,int sep){
  double a=U+g->ua,b=V+g->vb,lo,la,
    x=g->cell*(a*g->c-b*g->s)+g->x0,y=g->cell*(a*g->s+b*g->c)+g->y0;
  ll(X0+(x+.5)*2.5,Y0-(y+.5)*2.5,&lo,&la);
  fprintf(o,"%s[%.7f,%.7f]",sep?",":"",lo,la);}
static char*trace(B*m,int nu,int nv,G_*g){
  int vw=nv+1,dU[]={1,0,-1,0},dV[]={0,1,0,-1},nr=0,np=0;
  B*E=N(B,(nu+1)*vw*4);int*ps=N(int,(nu+1)*vw*4+4),*rs=N(int,(nu+1)*vw*2);
  #define IN(u,v) ((u)>=0&&(v)>=0&&(u)<nu&&(v)<nv&&m[(u)*nv+(v)])
  FOR(u,nu)FOR(v,nv)if(m[u*nv+v]){
    if(!IN(u,v-1))E[(u*vw+v)*4]=1;
    if(!IN(u+1,v))E[((u+1)*vw+v)*4+1]=1;
    if(!IN(u,v+1))E[((u+1)*vw+v+1)*4+2]=1;
    if(!IN(u-1,v))E[(u*vw+v+1)*4+3]=1;}
  int out=0;
  FOR(e,(nu+1)*vw*4)if(E[e]){
    int p=e/4,d=e%4;double a=0;rs[nr]=np;
    for(;;){
      int q=p+dU[d]*vw+dV[d],nd=-1;
      a+=(double)(p/vw)*(q%vw)-(double)(q/vw)*(p%vw);
      E[p*4+d]=p*4+d==e;p=q;
      FOR(t,3){int c=(d+3+t)%4;if(nd<0&&E[p*4+c])nd=c;}
      if(nd!=d)ps[np++]=p;
      d=nd;if(p*4+d==e)break;}
    E[e]=0;
    if(a>0)out=nr;
    nr++;}
  rs[nr]=np;char*buf;size_t len;FILE*o=open_memstream(&buf,&len);
  FOR(i,nr){
    int r=i?i==out?0:i:out,a=rs[r],b=rs[r+1];
    fprintf(o,"%s[",i?",":"");
    for(int j=b-1;j>=a;j--)pt(o,g,ps[j]/vw,ps[j]%vw,j<b-1);
    pt(o,g,ps[b-1]/vw,ps[b-1]%vw,1);fputc(']',o);}
  fclose(o);free(E);free(ps);free(rs);return buf;}

static void add(int kind,int id,int plant,int th,double ha,int lit,char*g){
  ft=realloc(ft,(nf+1)*sizeof*ft);
  ft[nf++]=(Ft){kind,id,plant,th,lit,ha,g};}

static int gate(B*G){
  char p[512],ln[999];int r=P("GD",2000)/10,w=W+2*r,h=H+2*r;
  snprintf(p,512,"%s/seeds.csv",dir);FILE*f=fopen(p,"r");
  if(!f||!fgets(ln,999,f))return f?fclose(f),0:0;
  B*m=N(B,(size_t)w*h);
  while(fgets(ln,999,f)){
    char*c=strrchr(ln,',');if(!c)continue;*c=0;
    char*d=strrchr(ln,',');if(!d)continue;
    int x=atof(d+1)+r+.5,y=atof(c+1)+r+.5;
    if(x>=0&&x<w&&y>=0&&y<h)m[(size_t)y*w+x]=1;}
  fclose(f);dil(m,w,h,r,0);
  FOR(y,H)FOR(x,W)G[y*W+x]=m[(size_t)(y+r)*w+x+r];
  free(m);return 1;}

int main(int c,char**v){
  clock_t t0=clock();char ln[999],nm[99];
  FILE*f=fopen(getenv("CSV")?getenv("CSV"):"views.csv","r");
  if(c<2||!f)return fprintf(stderr,"blocks NAME, with views.csv\n"),1;
  while(fgets(ln,999,f))if(sscanf(ln,"%98[^,],EPSG:%d,%lf,%lf,%d,%d",nm,&crs,
    &X0,&Y0,&W,&H)==6&&!strcmp(nm,v[1]))break;else crs=0;
  fclose(f);if(!crs)return fprintf(stderr,"no view %s\n",v[1]),1;
  snprintf(dir,400,"%s/%s",getenv("VIEWS")?getenv("VIEWS"):"views",nm);
  double CUT=P("CUT",.48),LO=P("LO",.45),HI=P("HI",.8),NDVI=P("NDVI",.4),
    AMIN=P("AMIN",.5),SMIN=P("SMIN",.5),PMIN=P("PMIN",.5),SOL=P("SOL",.35),
    LIT=P("LIT",.2),GS=P("GS",.75),
    SDK=P("SDK",1.45),FR=P("FR",.5),
    YARD=P("YARD",.5),HOLE=P("HOLE",.3),CELL=P("CELL",50)/2.5,
    GAP=P("GAP",50),LK=P("LK",4);
  int BW=P("BW",1),BA=P("BA",2),BG=P("BG",4),RE=P("RE",10),
    CL=P("CL",5),OP=P("OP",6),n=W*H;
  const char*FIELD=getenv("FIELD")?getenv("FIELD"):"b08";
  F*vv=rd("vv"),*vh=rd("vh"),*sd=rd("sd"),*nd=rd("ndvi"),*wa=rd("water"),
    *li=rd("lights"),*fd=rd(FIELD),*ys=N(F,n),*pr=N(F,n),*lf=N(F,n);
  if(!vv||!vh||!sd)return fprintf(stderr,"%s: no radar\n",dir),1;
  if(!nd)nd=N(F,n);
  int nb=0;
  FOR(i,n){
    F a=fmin(nz(vv[i],-20,2),nz(vh[i],-27,-5));
    ys[i]=a==a?a:0;lf[i]=!(wa&&wa[i]>.5);nd[i]=nd[i]==nd[i]?nd[i]:0;
    if(lf[i]&&sd[i]==sd[i])pr[nb++]=sd[i];}
  qsort(pr,nb,4,cmpf);
  double sv=nb?SDK*pr[nb/2]:9;
  F *av=rd("lvv"),*ah=rd("lvh"),*as=rd("lsd");
  F*yb=N(F,n),*yd=N(F,n);
  FOR(i,n){
    yb[i]=ys[i]>HI&&lf[i];yd[i]=yb[i]&&sd[i]>=sv;ys[i]*=sd[i]<sv;
    if(av&&ah&&as&&as[i]<sv&&av[i]>vv[i]&&ah[i]>vh[i]&&sd[i]>=sv)
      ys[i]=fmin(nz(av[i],-20,2),nz(ah[i],-27,-5)),yd[i]=0;}
  gauss(yb,W,H,25,0);gauss(yd,W,H,25,0);
  FOR(i,n)yd[i]/=fmax(yb[i],1e-3);
  free(yb);
  free(av);free(ah);free(as);
  gauss(ys,W,H,.9,0);wr("score",ys);
  FOR(i,n)pr[i]=ys[i]>CUT&&lf[i];
  gauss(pr,W,H,10,0);
  static const double cx[]={.01,.035,.075,.15,.25,.375,.525,.7,.9005},
    pb[]={.05,.21,.24,.31,.47,.64,.73,.92,1};
  FOR(i,n){
    double x=pr[i],y=x<=cx[0]?pb[0]:1;
    FOR(j,8)if(x>cx[j]&&x<=cx[j+1])
      y=pb[j]+(pb[j+1]-pb[j])*(x-cx[j])/(cx[j+1]-cx[j]);
    pr[i]=y*lf[i];}
  wr("prob",pr);
  int*Lt=0;
  if(li){
    B*m=N(B,n);Lt=N(int,n);FOR(i,n)li[i]=li[i]==li[i]?li[i]:0;
    gauss(li,W,H,6,0);nb=0;F*o=N(F,n);
    FOR(i,n)if(lf[i])o[nb++]=li[i];
    qsort(o,nb,4,cmpf);
    double md=nb?o[nb/2]:0,q=0;
    FOR(i,nb/2)q+=(o[i]-md)*(o[i]-md);
    free(o);
    if(LK>0)LIT=md+LK*sqrt(q/MAX(nb/2,1));
    FOR(i,n)m[i]=li[i]>LIT&&lf[i];
    dil(m,W,H,3,0);dil(m,W,H,3,1);
    int k=lab(m,Lt,W,H,0),*s=N(int,k+1);
    FOR(i,n)s[Lt[i]]++;
    FOR(i,n)if(s[Lt[i]]<300)Lt[i]=0;
    free(m);free(s);}
  w=4*W;h=4*H;size_t nn=(size_t)w*h;
  F*Y=up(ys,1),*t,*Pz=up(pr,0);B*M=N(B,nn),*K=N(B,nn);int*l=N(int,nn),k;
  gauss(nd,W,H,1,0);t=up(nd,0);
  FOR(i,nn)M[i]=t[i]<=NDVI&&Y[i]>LO;
  free(t);t=up(lf,0);
  k=lab(M,l,w,h,0);
  B*ok=N(B,k+1);
  FOR(i,nn)if(M[i]&&Y[i]>HI)ok[l[i]]=1;
  FOR(i,nn)M[i]=M[i]&&ok[l[i]]&&t[i]>.5,K[i]=M[i]&&Y[i]>HI;
  free(t);free(ok);
  if(RE){dil(K,w,h,RE,0);FOR(i,nn)M[i]&=K[i];}
  dil(M,w,h,CL,0);dil(M,w,h,CL,1);
  FOR(i,nn)K[i]=!M[i];
  k=lab(K,l,w,h,0);int*sz=N(int,k+1);
  FOR(i,nn)sz[l[i]]++;
  FOR(i,nn)if(K[i]&&sz[l[i]]<HOLE*1600)M[i]=1;
  free(sz);memcpy(K,M,nn);dil(K,w,h,OP,1);dil(K,w,h,OP,0);
  k=lab(M,l,w,h,1);ok=N(B,k+1);
  FOR(i,nn)if(K[i])ok[l[i]]=1;
  FOR(i,nn)M[i]=M[i]&&ok[l[i]];
  free(ok);dil(M,w,h,2,1);dil(M,w,h,2,0);k=lab(M,l,w,h,1);
  R*rg=props(l,k);F*ms=N(F,k),*mp=N(F,k);ok=N(B,k+1);double why[7]={0};F*yf=N(F,k);
  B*G=N(B,n),*gz=N(B,k+1);int GT=P("GATE",1);
  if(GT&&!gate(G))return fprintf(stderr,"%s: missing seeds.csv\n",dir),1;
  int(**hp)[2]=calloc(k+1,sizeof*hp);
  FOR(i,k){hp[i]=malloc(sizeof(int[2])*4*(rg[i].y1-rg[i].y0));
    FOR(j,rg[i].y1-rg[i].y0)hp[i][4*j][0]=w,hp[i][4*j+2][0]=0;}
  FOR(y,h)FOR(x,w){size_t i=(size_t)y*w+x;int j=l[i];if(j--){
    ms[j]=fmax(ms[j],Y[i]);mp[j]=fmax(mp[j],Pz[i]);
    gz[j]|=G[(y/4)*W+x/4];yf[j]+=yd[(y/4)*W+x/4];
    int(*p)[2]=hp[j]+4*(y-rg[j].y0);
    p[0][0]=p[1][0]=MIN(p[0][0],x);p[2][0]=p[3][0]=MAX(p[2][0],x+1);
    p[0][1]=p[2][1]=y;p[1][1]=p[3][1]=y+1;}}
  FOR(i,k){
    double ha=rg[i].n/1600.;
    int r=ha<AMIN?1:mp[i]<PMIN?2:ms[i]<SMIN?3:
      rg[i].n/hull(hp[i],4*(rg[i].y1-rg[i].y0))<SOL?4:GT&&!gz[i]?5:yf[i]>YARD*rg[i].n?6:0;
    why[r]+=ha;ok[i+1]=!r;free(hp[i]);}
  free(hp);free(rg);free(ms);free(mp);free(Pz);free(G);free(gz);free(yf);free(yd);
  F*g=N(F,nn);FOR(i,nn)g[i]=ok[l[i]];
  free(ok);gauss(g,w,h,2,0);
  FOR(i,nn)M[i]=g[i]>.5;
  free(g);k=lab(M,l,w,h,1);rg=props(l,k);
  B*bn=N(B,n);F*wt=N(F,n);int*lt_=N(int,n);
  FOR(y,H)FOR(x,W)lf[y*W+x]=lt_[y*W+x]=l[(size_t)(4*y+2)*w+4*x+2];
  if(getenv("DBG"))wr("areas",lf);
  B*gap=N(B,n);
  int missing=0;
  FOR(i,n)missing+=gap[i]=!fd||!isfinite(fd[i]);
  if(missing)dil(gap,W,H,ceil(4*GS),0);
  FOR(pass,2){
    if((!pass&&!fd)||(pass&&!missing))continue;
    F*dy=pass?ys:fd;
    FOR(i,n)lf[i]=dy[i]=isfinite(dy[i])?dy[i]:0;
    gauss(lf,W,H,GS,1);gauss(dy,W,H,GS,2);
    FOR(i,n)if(gap[i]==pass){
      double a=fmod(atan2(dy[i],lf[i])*180/M_PI+360,90);
      bn[i]=(int)(a+.5)%90;wt[i]=hypot(lf[i],dy[i]);}}
  free(gap);

  FOR(r,k){
    R*p=rg+r;int x0=MAX(p->x0/4-20,0),y0=MAX(p->y0/4-20,0),
      x1=MIN(p->x1/4+20,W),y1=MIN(p->y1/4+20,H),cw=x1-x0,ch=y1-y0;
    short*d=N(short,cw*ch);double hh[90]={0};
    FOR(y,ch)FOR(x,cw){int i=y*cw+x,a=lt_[(y+y0)*W+x+x0]==r+1?0:999;
      if(x)a=MIN(a,d[i-1]+1);
      if(y)a=MIN(a,d[i-cw]+1);
      d[i]=a;}
    for(int y=ch-1;y>=0;y--)for(int x=cw-1;x>=0;x--){int i=y*cw+x,a=d[i];
      if(x<cw-1)a=MIN(a,d[i+1]+1);
      if(y<ch-1)a=MIN(a,d[i+cw]+1);
      d[i]=a;int j=(y+y0)*W+x+x0;
      if(a<=15)hh[bn[j]]+=wt[j];
    }
    free(d);p->th=peak(hh,&p->st);}
  int ns=angles(rg,k,lt_,Lt,bn,wt);
  free(lt_);free(bn);free(wt);
  int*lc=N(int,n+1),*bz=N(int,n),nid=0,nrect=0,ncut=0,nrr=0;
  snprintf(ln,999,"%s/grid.csv",dir);
  FILE *grid=fopen(ln,"w");
  if(!grid)return perror(ln),1;
  fprintf(grid,"body,u,v,east,north,angle,step\n");
  double hab=0;
  FOR(r,k){
    R*p=rg+r;int th=p->grid,pad=2*CELL;
    if(getenv("DBG"))printf("%s,%d,%.0f,%.0f,%.1f,%d,%.2f,%d\n",nm,r,p->cx,
      p->cy,p->n/1600.,p->th,p->st,th);
    int x0=MAX(p->x0-pad,0),y0=MAX(p->y0-pad,0),x1=MIN(p->x1+pad,w),
      y1=MIN(p->y1+pad,h),cw=x1-x0,ch=y1-y0;
    double a=th*M_PI/180,cs=cos(a),sn=sin(a),e[4]={0,(cw-1)*cs,(ch-1)*sn,
      (cw-1)*cs+(ch-1)*sn},q[4]={0,-(cw-1)*sn,(ch-1)*cs,(ch-1)*cs-(cw-1)*sn},
      am=0,aM=0,bm=0,bM=0,best=1e300,du=0,dv=0;
    FOR(i,4)am=fmin(am,e[i]),aM=fmax(aM,e[i]),bm=fmin(bm,q[i]),
      bM=fmax(bM,q[i]);
    int ua=floor(am/CELL),vb=floor(bm/CELL),nu=floor(aM/CELL)-ua+2,
      nv=floor(bM/CELL)-vb+2,nc=nu*nv,bi=0;
    int*cn=N(int,nc),*cm=N(int,nc),*bid=N(int,nc);
    double*sx=N(double,nc),*sy=N(double,nc);
    FOR(o,17){
      int oo=o<16?o:bi;du=(oo/4)/4.;dv=(oo%4)/4.;
      memset(cn,0,nc*sizeof*cn);memset(cm,0,nc*sizeof*cm);
      FOR(y,ch)FOR(x,cw){
        int u=(int)floor((x*cs+y*sn)/CELL+du)-ua,
          z=(int)floor((y*cs-x*sn)/CELL+dv)-vb,j=u*nv+z;
        cn[j]++;cm[j]+=l[(size_t)(y+y0)*w+x+x0]==r+1;
        if(o==16)sx[j]+=x,sy[j]+=y;}
      double s=0;
      FOR(j,nc)if(cn[j])s+=cm[j]*(double)(cn[j]-cm[j])/cn[j];
      if(o<16&&s<best)best=s,bi=o;}
    B*G=N(B,nc),*C=N(B,nc),*Gb=N(B,nc),*Gw=N(B,nc);
    FOR(j,nc)G[j]=cm[j]>=FR*cn[j]&&cn[j]>.5*CELL*CELL;
    memset(C,1,nc);
    #define AT(A,u,v) ((u)>=0&&(v)>=0&&(u)<nu&&(v)<nv&&A[(u)*nv+(v)])
    for(int u=-1;u<nu;u++)for(int z=-1;z<nv;z++)
      if(!AT(G,u,z)&&!AT(G,u+1,z)&&!AT(G,u,z+1)&&!AT(G,u+1,z+1))
        FOR(i,4){int U=u+i/2,V=z+i%2;
          if(U>=0&&V>=0&&U<nu&&V<nv)C[U*nv+V]=0;}
    int o[4],(*rr)[4]=0,nr=0;
    FOR(it,400){
      if(big(C,nu,nv,o)<1)break;
      int dr=o[2]-o[0],dc=o[3]-o[1],wd=MIN(dr,dc),ln=MAX(dr,dc);
      int body=wd>=BW&&wd*ln>=BA;
      if(body)rr=realloc(rr,(nr+1)*sizeof*rr),memcpy(rr[nr++],o,sizeof o);
      nrect+=body;
      for(int u=o[0];u<o[2];u++)for(int z=o[1];z<o[3];z++)
        C[u*nv+z]=0,Gb[u*nv+z]=body;}
    int*g2=N(int,nc),*T=N(int,nc),*T2=N(int,nc),ng=lab(Gb,g2,nv,nu,0),
      *gs_=N(int,ng+1),nt=0;
    FOR(j,nc)gs_[g2[j]]++;
    FOR(j,nc)Gb[j]=Gb[j]&&gs_[g2[j]]>=BG;
    ng=lab(Gb,g2,nv,nu,0);
    int*lt=N(int,nc);
    FOR(i,ng){
      int ids[64],ni=0;
      if(Lt){
        FOR(j,nc)if(g2[j]==i+1){
          int X=MIN(MAX((int)(sx[j]/cn[j]),0),cw-1)+x0,
            Yc=MIN(MAX((int)(sy[j]/cn[j]),0),ch-1)+y0;
          lc[lt[j]=Lt[Yc/4*W+X/4]]++;}
        FOR(j,nc)if(g2[j]==i+1&&lt[j]&&lc[lt[j]]>=8&&ni<64){
          int z=0;FOR(q_,ni)z|=ids[q_]==lt[j];
          if(!z)ids[ni++]=lt[j];}
        FOR(j,nc)if(g2[j]==i+1)lc[lt[j]]=0;}
      if(ni<2){FOR(j,nc)if(g2[j]==i+1)T[j]=nt+1;nt++;continue;}
      FOR(a_,ni)FOR(b_,a_)if(ids[b_]>ids[a_]){
        int z=ids[a_];ids[a_]=ids[b_];ids[b_]=z;}
      FOR(j,nc)if(g2[j]==i+1){
        T[j]=0;FOR(q_,ni)if(lt[j]==ids[q_])T[j]=nt+1+q_;}
      for(int ch_=1;ch_;){
        ch_=0;memcpy(T2,T,nc*sizeof*T);
        FOR(u,nu)FOR(z,nv){int j=u*nv+z,m=0;if(g2[j]==i+1&&!T[j]){
          if(u&&g2[j-nv]==i+1)m=MAX(m,T[j-nv]);
          if(u<nu-1&&g2[j+nv]==i+1)m=MAX(m,T[j+nv]);
          if(z&&g2[j-1]==i+1)m=MAX(m,T[j-1]);
          if(z<nv-1&&g2[j+1]==i+1)m=MAX(m,T[j+1]);
          if(m)T2[j]=m,ch_=1;}}
        memcpy(T,T2,nc*sizeof*T);}
      FOR(j,nc)if(g2[j]==i+1&&!T[j])T[j]=nt+1;
      nt+=ni;ncut+=ni-1;}
    G_ gg={cs,sn,ua-du,vb-dv,x0,y0,CELL};
    FOR(i,nt){
      FOR(j,nc)Gw[j]=T[j]==i+1;
      int nq=lab(Gw,T2,nv,nu,0);
      FOR(q_,nq){
        int m=0,lit=0;FOR(j,nc)if((C[j]=T2[j]==q_+1))m++,bid[j]=nid+1,
          lit=lit?lit:lt[j];
        nid++;hab+=m*CELL*CELL/1600;
        add(0,nid,nid,th,m*CELL*CELL/1600,lit,trace(C,nu,nv,&gg));}}
    FOR(i,nr){
      int*q_=rr[i],m=0,b=0;memset(C,0,nc);
      for(int u=q_[0];u<q_[2];u++)for(int z=q_[1];z<q_[3];z++)
        if(bid[u*nv+z])C[u*nv+z]=1,m++,b=bid[u*nv+z];
      if(m)nrr++,add(2,nrr,b,th,m*CELL*CELL/1600,b,trace(C,nu,nv,&gg));}
    free(rr);
    double step=2.5*CELL,
      east=X0+(x0+.5)*2.5+step*(gg.ua*cs-gg.vb*sn),
      north=Y0-(y0+.5)*2.5-step*(gg.ua*sn+gg.vb*cs);
    FOR(j,nc)if(bid[j])
      fprintf(grid,"%d,%d,%d,%.6f,%.6f,%d,%.3f\n",
        bid[j],j/nv,j%nv,east,north,th,step);
    FOR(y,ch)FOR(x,cw){
      int u=(int)floor((x*cs+y*sn)/CELL+du)-ua,
        z=(int)floor((y*cs-x*sn)/CELL+dv)-vb,j=bid[u*nv+z];
      if(j)bz[(y+y0)/4*W+(x+x0)/4]=j;}
    free(cn);free(cm);free(bid);free(sx);free(sy);free(G);free(C);free(Gb);
    free(Gw);free(g2);free(T);free(T2);free(gs_);free(lt);}
  if(fclose(grid))return 1;
  int*pa=N(int,nid+1),*dz_=N(int,n),g2_=GAP/5;
  FOR(i,nid+1)pa[i]=i;
  FOR(i,n)dz_[i]=bz[i]?0:9999;
  FOR(s_,2)for(int i=s_?n-1:0;s_?i>=0:i<n;i+=s_?-1:1){
    int x=i%W,y=i/W,o=s_?-1:1;
    FOR(q_,4){
      int X=x-o*(q_<3?q_-1:1),Y_=y-o*(q_<3),j=Y_*W+X;
      if(X>=0&&X<W&&Y_>=0&&Y_<H&&bz[j]){
        int d=dz_[j]+(q_==1||q_==3?2:3);
        if(d<dz_[i])dz_[i]=d,bz[i]=bz[j];
        int a=bz[i],b=bz[j];
        if(a!=b&&dz_[i]+dz_[j]+2<=g2_){
          while(pa[a]!=a)a=pa[a];
          while(pa[b]!=b)b=pa[b];
          pa[MAX(a,b)]=MIN(a,b);}}}}
  FOR(i,nf)FOR(j,i)if(!ft[i].kind&&!ft[j].kind&&ft[i].lit&&
    ft[i].lit==ft[j].lit){
    int a=ft[i].id,b=ft[j].id;
    while(pa[a]!=a)a=pa[a];
    while(pa[b]!=b)b=pa[b];
    pa[MAX(a,b)]=MIN(a,b);}
  FOR(i,nf){int a=ft[i].plant;while(pa[a]!=a)a=pa[a];ft[i].plant=a;}
  snprintf(ln,999,"%s/rects.geojson",dir);f=fopen(ln,"w");
  fprintf(f,"{\"type\":\"FeatureCollection\",\"features\":[\n");
  for(int i=0,c=0;i<nf;i++)if(ft[i].kind==2)fprintf(f,"%s{\"type\":\"Feature\","
    "\"properties\":{\"id\":%d,\"body\":%d,\"plant\":%d,\"ha\":%.2f},"
    "\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[%s]}}\n",c++?",":"",
    ft[i].id,ft[i].lit,ft[i].plant,ft[i].ha,ft[i].g);
  fprintf(f,"]}\n");fclose(f);
  snprintf(ln,999,"%s/plants.geojson",dir);
  f=fopen(getenv("OUT")?getenv("OUT"):ln,"w");
  fprintf(f,"{\"type\":\"FeatureCollection\",\"features\":[\n");
  int last=nf-1;while(last>=0&&ft[last].kind==2)last--;
  FOR(i,nf)if(ft[i].kind<2)fprintf(f,"{\"type\":\"Feature\",\"properties\":{\"kind\":\"%s\","
    "\"id\":%d,\"plant\":%d,\"ha\":%.2f,\"angle\":%d},\"geometry\":{\"type\":"
    "\"Polygon\",\"coordinates\":[%s]}}%s\n","plant",
    ft[i].id,ft[i].plant,ft[i].ha,(90-ft[i].th)%90,ft[i].g,i<last?",":"");
  fprintf(f,"]}\n");fclose(f);
  fprintf(stderr,"%s: areas %d, bodies %d from %d rectangles, %.0f ha, "
    "light cuts %d, strong angles %d, dropped ha small "
    "%.0f far %.0f weak %.0f ragged %.0f no gas %.0f yard %.0f, sd cut %.2f, %.1f s\n",nm,k,nid,
    nrect,hab,ncut,ns,why[1],why[2],why[3],why[4],why[5],why[6],sv,
    (double)(clock()-t0)/CLOCKS_PER_SEC);
  return 0;}
