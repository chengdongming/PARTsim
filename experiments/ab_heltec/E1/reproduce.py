import csv, numpy as np
from pathlib import Path
root=Path(__file__).resolve().parent
a=np.loadtxt(next(root.glob('Experiment_1BD*.csv')),delimiter=',',skiprows=1,usecols=0)
assert len(a)==4775495 and np.isfinite(a).all()
x=a[:len(a)//10*10].reshape(-1,10).mean(1)
z=np.where(np.diff(np.r_[0,(x<20)*1,0]))[0].reshape(-1,2)*10
z=z[(z[:,0]>15000)&(np.diff(z).flatten()>1300)&(np.diff(z).flatten()<1700)]
assert len(z)==40
with open(root/'serial.csv') as f:
 logs=[{k:int(v) if k not in ['mode','hash'] else v for k,v in l.items()} for l in csv.DictReader(f)]
assert len(logs)==80
def hashval(c,n):
 v=12345+c; p=1664525;q=1013904223
 while n:
  if n&1:v=(v*p+q)%2**32
  p,q=p*p%2**32,q*(p+1)%2**32;n>>=1
 return '%08X'%v
rows=[];met=[];sens=[]
for i,(s,t) in enumerate(z):
 ls=logs[2*i:2*i+2];h=ls[0];b=i<20;j=i%4;r=i//4%5+1
 for c,l in enumerate(ls):
  assert (l['mode'],l['seq'],l['stage'],l['core'],l['round'])==('B' if b else 'D',i+1,j+1,c,r)
  assert not (l['flags'] or l['denied'] or l['gaps_ge1500'])
  assert l['decisions']==90000*b and l['samples']==l['worker']+l['idle']
  if j&(1<<c):
   assert hashval(c,l['batches']*6000)==l['hash']
   if not b:assert l['batches']==400000
  else:assert l['batches']==0
 t=t-15+np.where(a[t-15:t+15]>20)[0][0]
 k=t+round(h['marker_to_start_us']/1000)
 err=0
 if j:
  v=a[k-100:k+93000]
  active=np.convolve((v>48).astype(int),np.ones(21,dtype=int),'same')>=11
  p,q=next((p,q) for p,q in np.where(np.diff(np.r_[0,active.astype(int),0]))[0].reshape(-1,2) if q-p>60000)
  err=(q-p)-h['duration_us']/1000
  assert abs(err)<10 and abs(p-100)<10
  k+=p-100
 if b or not j:k+=15000;dur=60.
 else:dur=h['duration_us']/1e6
 length=round(dur*1000)
 I=a[k:k+length].mean()
 if not j:base=I;start=len(rows)
 e=I*dur*.0033;d=(I-base)*dur*.0033
 n=[l['mid60' if b else 'batches'] for l in ls]
 rows.append([h['mode'],r,j+1,k/1000,(k+length)/1000,dur,I,I*3.3,e,d,*n,err,a[s+100:t-100].mean()])
 if j==3:
  _,u,v,w=rows[start:]
  pred=u[9]+v[9];matched=u[9]*n[0]/u[10]+v[9]*n[1]/v[11]
  met.append([h['mode'],r,pred,d,100*(1-d/pred),matched,100*(1-d/matched),100*(1-sum(n)/(u[10]+v[11])) if b else '',(u[5]+v[5])/dur if not b else '',100*(1-e/(u[8]+v[8])) if not b else ''])
def save(name,header,values):
 with open(root/name,'w',encoding='utf-8-sig',newline='') as f:
  w=csv.writer(f);w.writerow(header.split(','));w.writerows(values)
save('windows.csv','mode,round,stage,start_s,end_excl_s,duration_s,mA,mW,total_J,dynamic_J,batches0,batches1,edge_minus_board_ms,marker_mA',rows)
save('comparison.csv','mode,round,sum_single_dynamic_J,dual_dynamic_J,below_sum_pct,matched_dynamic_J,below_matched_pct,throughput_loss_pct,speedup,total_saving_pct',met)
summary=[]
for i in range(8):
 g=np.array([z[5:10] for z in rows[(i//4)*20+i%4:i//4*20+20:4]])
 summary.append(['BD'[i//4]+str(i%4+1),*g.mean(0),*g.std(0,ddof=1)])
save('summary.csv','stage,s_mean,mA_mean,mW_mean,total_J_mean,dynamic_J_mean,s_sd,mA_sd,mW_sd,total_J_sd,dynamic_J_sd',summary)
for row in summary:print(row[0],np.round(row[1:6],6))
for group in [met[:5],met[5:]]:
 for col in [4,6,7,8,9]:
  v=[r[col] for r in group]
  if v[0]!='':print(col,np.round(v,5),np.mean(v),np.std(v,ddof=1))
print('edge max ms',max(abs(r[12]) for r in rows))
