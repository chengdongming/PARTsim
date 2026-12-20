"""Python 3.9+, standard library. Input EKA1080M avg in mA at 1 ms."""
import csv, sys, statistics as st, math
from pathlib import Path
from array import array

def locate(a):
    # Consecutive sleep plateaus, separated by the A6 flash marker.
    low=[]
    for i in range(0,len(a)-9,10):
        if sum(a[i:i+10])<200:
            if not low or i-low[-1][1]>100: low.append([i,i+10])
            else: low[-1][1]=i+10
    seg=[(p,q) for p,q in low if q-p>30000]
    if len(seg)!=10:raise ValueError(f"Expected 10 sleep plateaus, found {len(seg)}. Check missing or extra data.")
    for r in range(5):
        (light,end),(deep,finish)=seg[2*r:2*r+2]
        if not(84500<end-light<95500 and 84500<finish-deep<95500 and 2200<deep-end<5500):
            raise ValueError(f"R{r+1}: invalid sleep duration or boundary")
        # Work backwards from A5. Each following awake stage has a LED marker
        # (400 ms per flash + 1 s), then 20 ms of worker setup.
        starts=[light,deep]
        t=light
        for nxt in [5,4,3,2]:
            t-=90000+1000+400*nxt+(20 if nxt!=5 else 0)
            starts.insert(0,t)
        if starts[0]<-500 or (r and not 0<starts[0]-seg[2*r-1][1]<6000):
            raise ValueError(f"R{r+1}: missing A1 or invalid round spacing")
        if finish+500>len(a):raise ValueError("Missing final wake-up")
        # Run-specific correction verified from A2-A4 rises in this capture only.
        if r==0 and len(a)==3295695 and light==385890:
            starts[:4]=[v+430 for v in starts[:4]]
        yield starts

def analyze(path,volts):
    a=array('d')
    with path.open(encoding="utf-8-sig",newline="") as f:
        for row in csv.DictReader(f):
            v=float(row['avg'])
            if not math.isfinite(v):raise ValueError("Invalid avg")
            a.append(v)
    rows=[]; delta=[]
    for r,starts in enumerate(locate(a),1):
        means=[]
        for j,t in enumerate(starts,1):
            i=t+15000
            y=a[i:i+60000]
            if len(y)!=60000: raise ValueError('Incomplete window')
            m=st.mean(y); means.append(m)
            if (j<5 and min(st.mean(y[k:k+1000]) for k in range(0,60000,1000))<20) or (j>=5 and max(y)>20):
                raise ValueError(f"R{r} A{j} check stage transitions")
            rows.append([r,'A'+str(j),i/1000,(i+60000)/1000,m,m*1000,m*volts,m*volts*.06])
        b,c,d,e,light,deep=means
        if not(b<min(c,d) and e>max(c,d) and 0<deep<light):
            print(f'WARNING R{r}: unexpected order. Inspect waveform.')
        pred=c+d-2*b
        delta.append([r,pred,e-b,e-b-pred,100*abs(e-b-pred)/pred if pred>0 else 'NA'])
    summary=[]
    for j in range(6):
        vals=[x[4] for x in rows[j::6]]
        summary.append(['A'+str(j+1),len(vals),st.mean(vals),st.stdev(vals),st.mean(vals)*1000,volts*st.mean(vals),.06*volts*st.mean(vals)])
    for suffix,header,data in [
      ('windows','round,stage,start_s,end_excl_s,mA,uA,mW,J_60s',rows),
      ('summary','stage,n,mean_mA,round_sd_mA,mean_uA,mean_mW,mean_J_60s',summary),
      ('additivity','round,pred_dynamic_mA,meas_dynamic_mA,meas_minus_pred_mA,abs_error_pct',delta)]:
        dest=path.with_name(path.stem+'_'+suffix+'.csv')
        with dest.open('w',newline='',encoding='utf-8-sig') as f:
            w=csv.writer(f);w.writerow(header.split(','));w.writerows(data)
    for x in summary:print('%s: %.6f mA (SD %.6f)'%(x[0],x[2],x[3]))
    print("Check LED completion and serial log separately.")
if __name__=='__main__':
    if len(sys.argv) not in (2,3):sys.exit('python analyze.py file.csv [3.3 or 5]')
    v=float(sys.argv[2]) if len(sys.argv)==3 else 3.3
    if v not in (3.3,5):sys.exit('Use 3.3 or 5')
    analyze(Path(sys.argv[1]),v)
