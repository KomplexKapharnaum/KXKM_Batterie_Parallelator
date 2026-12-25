"""BMU closing-policy study. Quasi-static model: OCV source + series R per channel,
common bus, constant-current load (I>0 discharge) or charger (I<0).
Rb = share of R upstream of the INA237 VBUS tap (battery + cable), rest downstream."""
import numpy as np
VMIN,VMAX,IREV,IERR,DV,DELAY,NSW,CONF,TC=24.,30.,10.,14.,1.,10.,5,3,.2   # repo values
KB=.85                                                                    # hypothesis
def split(E,R,on,I):
    """KCL: sum((E-Vb)/R)=I"""
    i=np.zeros(len(E))
    if on.any():
        g=1/R[on]; vb=((E[on]*g).sum()-I)/g.sum(); i[on]=(E[on]-vb)*g
    else: vb=np.nan
    return i,vb
def group(E,ok,pol,W):
    """indices closed first when everything is open"""
    c=np.flatnonzero(ok)
    if not len(c): return c
    if pol=='index':                    # pairwise window seeded by lowest index
        s=[]
        for k in c:
            if all(abs(E[k]-E[j])<=W for j in s): s.append(k)
        return np.array(s)
    if pol=='high': return c[E[c]>=E[c].max()-W]
    if pol=='low':  return c[E[c]<=E[c].min()+W]
    best=max(((((E[c]<=E[a]+1e-9)&(E[c]>=E[a]-W)).sum(),E[a],a) for a in c))
    return c[(E[c]<=best[1]+1e-9)&(E[c]>=best[1]-W)]
def sim(E,R,I,pol,W=DV,T=70.,trace=None,busref=False):
    """pol: 'one' = current firmware (sequential, one closure per cycle, lowest index)."""
    n=len(E);on=np.zeros(n,bool);err=on.copy();lock=on.copy();sw=np.zeros(n,int)
    cut=np.full(n,-99.);imb=np.zeros(n,int);pk=np.zeros(n)
    def meas():
        i,vb=split(E,R,on,I); return i,E-i*R*KB,vb
    def check(k,i,v,fleet,t):
        if abs(i[k])>IERR: err[k]=True;on[k]=False;cut[k]=t;return
        if not on[k]: return
        if abs(i[k])>IREV or not VMIN<=v[k]<=VMAX: on[k]=False;cut[k]=t;imb[k]=0;return
        if fleet-v[k]>DV:
            imb[k]+=1
            if imb[k]>=CONF: on[k]=False;cut[k]=t;imb[k]=0
        else: imb[k]=0
    def ready(k,v,t,ref):
        if err[k] or lock[k] or on[k] or t-cut[k]<=DELAY or not VMIN<=v[k]<=VMAX: return False
        return all(abs(v[k]-x)<=W for x in ref)
    def close(k):
        if sw[k]>=NSW: lock[k]=True; return False
        on[k]=True; sw[k]+=1; return True
    quiet=0
    for c in range(int(T/TC)):
        t=c*TC; before=(on.copy(),err.copy(),lock.copy())
        i,v,_=meas(); fleet=v[on].max() if on.any() else 0
        if pol=='one':
            used=False
            for k in range(n):
                i,v,_=meas(); check(k,i,v,fleet,t)
                i,v,_=meas()
                if not used and ready(k,v,t,v[on]) : used=close(k)
                pk=np.maximum(pk,abs(meas()[0]))
        else:
            for k in range(n): check(k,i,v,fleet,t)      # one snapshot for all
            i,v,vb=meas()
            if on.any():
                ref=[vb] if busref else v[on]
                new=[k for k in range(n) if ready(k,v,t,ref)]
            else:
                ok=np.array([ready(k,v,t,[]) for k in range(n)]); new=group(v,ok,pol,W)
            for k in new: close(k)
        i,_,_=meas(); pk=np.maximum(pk,abs(i))
        if trace is not None and c<trace: print(f"  c{c:<2} t={t:4.1f}s I=["+' '.join(f'{x:6.1f}' for x in i)+"] ERR="+''.join('x' if e else '.' for e in err))
        same=all((a==b).all() for a,b in zip(before,(on,err,lock)))
        quiet=quiet+1 if same else 0
        if quiet>DELAY/TC+2: break
    return dict(pk=pk,err=err,lock=lock,on=on,i=split(E,R,on,I)[0])
P=[('un/cycle, indice (actuel)','one',DV,False),('bloc, indice','index',DV,False),('bloc, plus nombreux','num',DV,False),
   ('bloc, plus haut','high',DV,False),('bloc, plus bas','low',DV,False),('bloc nombreux W=0,5V ref bus','num',.5,True)]
if __name__=='__main__':
    print('CONTROLE: E=27/26 R=50/50mOhm I=0 -> attendu +10/-10 A, Vbus 26.5');print(' ',split(np.array([27.,26.]),np.array([.05,.05]),np.ones(2,bool),0.))
    print('CONTROLE: idem I=20 -> attendu 20/0 A, Vbus 26.0');print(' ',split(np.array([27.,26.]),np.array([.05,.05]),np.ones(2,bool),20.))
    print('CONTROLE connu mauvais: 4 bat 27V 50mOhm I=20A, un/cycle -> 4 ERROR attendus');r=sim(np.full(4,27.),np.full(4,.05),20.,'one');print('  ERROR',r['err'].sum(),' bloc:',sim(np.full(4,27.),np.full(4,.05),20.,'num')['err'].sum())
    print('\n3a courant (A) d egalisation, 2 batteries, I=0');print(' R mOhm | '+' '.join(f'{d:5.2f}V' for d in(.25,.5,1,1.5,2,3))+' | dVmax10 dVmax14 | N=16 (1 contre 15): I a 1V, dVmax10, dVmax14')
    for r in(20,30,40,50,60,80,100,150,200):
        x=r/1000;f=16/15
        print(f'  {r:4d}  | '+' '.join(f'{d/2/x:6.1f}' for d in(.25,.5,1,1.5,2,3))+f' | {20*x:5.2f}  {28*x:5.2f}  | {1/x/f:5.1f} {10*x*f:5.2f} {14*x*f:5.2f}')
    print('\n3b traces: 8 bat, R=60mOhm sauf indices; E=[26.0 27.2 27.0 27.1 26.9 27.0 27.3 28.4]')
    E=np.array([26.0,27.2,27.0,27.1,26.9,27.0,27.3,28.4]);R=np.array([60,55,65,60,70,60,50,60])/1000
    for I in(12.,30.,-30.,0.):
        for nme,p,W,b in P:
            print(f' I={I:+.0f}A {nme}');r=sim(E,R,I,p,W,trace=(9 if p=='one' else 3),busref=b)
            print(f"   => pic/voie {np.round(r['pk'],1)} >10A:{(r['pk']>10).sum()} >14A:{(r['pk']>14).sum()} ERROR:{r['err'].sum()} LOCKED:{r['lock'].sum()} fermees:{r['on'].sum()}")
    rng=np.random.default_rng(1);D=40
    print(f'\n3b Monte-Carlo: {D} tirages/point, E=26.5+U(0,ecart), R=Rm*U(0.8,1.2); cellules = % parc entier verrouille / nb moyen voies >10A / >14A')
    for sel,lab in((lambda s:s<=.5,'ecart 0 et 0,5 V'),(lambda s:s>=1,'ecart 1, 2 et 3 V')):
        print(' ',lab,'(R moyen 30,60,100 mOhm regroupes)')
        for N in(4,8,16):
            for I in(-40.,-20.,0.,12.,20.,40.,80.):
                a={k:[] for k in range(len(P))}
                for s in(0.,.5,1.,2.,3.):
                    if not sel(s): continue
                    for rm in(.03,.06,.1):
                        for _ in range(D):
                            E=26.5+s*rng.random(N);R=rm*rng.uniform(.8,1.2,N)
                            for k,(_,p,W,b) in enumerate(P):
                                q=sim(E,R,I,p,W,busref=b);a[k].append(((q['err']|q['lock']).all(),(q['pk']>10).sum(),(q['pk']>14).sum()))
                print(f'  N={N:2d} I={I:+4.0f} | '+' | '.join('{:3.0f}% {:4.1f} {:4.1f}'.format(100*m[0],m[1],m[2]) for m in(np.mean(a[k],0) for k in a)))
    print('\n3b effet de Rm a I=0 et I=20A, N=8, ecart 1 V: voies >10 / >14 A par politique')
    for rm in(.02,.03,.05,.08,.1,.2):
        for I in(0.,20.):
            a=[[] for _ in P]
            for _ in range(200):
                E=26.5+rng.random(8);R=rm*rng.uniform(.8,1.2,8)
                for k,(_,p,W,b) in enumerate(P): q=sim(E,R,I,p,W,busref=b);a[k].append(((q['pk']>10).sum(),(q['pk']>14).sum()))
            print(f'  Rm={rm*1e3:4.0f} I={I:3.0f} | '+' | '.join('{:4.1f} {:4.1f}'.format(*np.mean(x,0)) for x in a))
    print('\n3c I_bus max (A) sans voie >10 A : mediane (5e centile), 4000 tirages, Rm=60 mOhm')
    def imax(E,R):
        vb=(E-10*R).max(-1,keepdims=True);i=(E-vb)/R;return np.where(i.min(-1)<-10,np.nan,i.sum(-1))
    for rm in(.03,.06,.1):
      for d in(0,.2,.5):
        for s in(0.,.25,.5,1.):
            o=[]
            for N in(2,4,8,16):
                x=imax(26.5+s*rng.random((4000,N)),rm*rng.uniform(1-d,1+d,(4000,N)));bad=np.isnan(x).mean();x=np.nan_to_num(x,nan=0.)
                o.append(f'{np.median(x):6.1f} ({np.percentile(x,5):6.1f}) {100*bad:3.0f}%')
            print(f'  Rm={rm*1e3:3.0f} R+-{d*100:2.0f}% dE<={s:4.2f}V | '+' | '.join(o))
    print('  pire cas analytique dE=0 : 10*(1+(N-1)(1-d)/(1+d))');[print(f'   d={d}',[round(10*(1+(N-1)*(1-d)/(1+d)),1) for N in(2,4,8,16)]) for d in(.2,.5)]
    print('\n3d convergence: 8 bat, groupes 4 a 26.0 V et 4 a 28.0 V, Rm=60 mOhm, 18 Ah, pente 0.3 V/Ah (HYPOTHESES)')
    for I in(20.,-20.):
        for first in('high','low'):
            for crit in('V mesuree 1V','bus 0.5V'):
                E=np.r_[np.full(4,26.),np.full(4,28.)]+.02*np.arange(8);R=np.full(8,.06);on=E>27 if first=='high' else E<27;tj=None;ij=0;end='5 h'
                for k in range(1800):
                    i,vb=split(E,R,on,I);v=E-i*R*KB
                    if v[on].min()<VMIN: end=f'stop V<24 a {k/6:.0f} min';break
                    if v[on].max()>VMAX: end=f'stop V>30 a {k/6:.0f} min';break
                    if not on.all():
                        new=[j for j in np.flatnonzero(~on) if (abs(v[j]-v[on])<=1).all()] if crit[0]=='V' else [j for j in np.flatnonzero(~on) if abs(v[j]-vb)<=.5]
                        if new:
                            on[new]=True;tj=tj if tj is not None else k/6;ij=max(ij,abs(split(E,R,on,I)[0]).max())
                    E=E-split(E,R,on,I)[0]*(10/3600)*.3
                print(f'  I={I:+.0f} {first:4} critere {crit:12}: reunion {"jamais" if tj is None else f"{tj:.0f} min"}, |I| max a la jonction {ij:.1f} A, {end}, fermees {on.sum()}, ecart final {np.ptp(E):.2f} V')
    print('\nTransitoire fermeture voie par voie dans un meme cycle, 12.7 ms/voie, 16 voies: duree avec I/n > seuil')
    for I in(20,40,80): print(f'  I={I}: >14A {12.7*sum(I/n>14 for n in range(1,17)):.0f} ms, >10A {12.7*sum(I/n>10 for n in range(1,17)):.0f} ms, 1re voie {I} A')
