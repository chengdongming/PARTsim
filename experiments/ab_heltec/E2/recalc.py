import numpy as np, csv, os, hashlib
from pathlib import Path
os.chdir(Path(__file__).resolve().parent)
def save(f,h,r):
 with open(f+'.csv','w',encoding='utf-8-sig',newline='') as a:
  w=csv.writer(a);w.writerow(h.split());w.writerows(r)
def read(f):return list(csv.reader(open(f,encoding='utf-8-sig')))
names='SAME CROSS BASE PREEMPT CACHE AB D_STAY D_MOVE'.split()
V=3.3
st=[];data={};pairs=[];summary=[];routes=[]
for src,lo,hi,header in [('987',1,22,'E2_P22,first=1,saved=22/22,step=0'),('789',23,40,'E2_FIX,first=23,saved=18/18,step=0')]:
 f=Path(src+'_serial.txt');e={};d={}
 if f.exists():
  s=f.read_text(encoding='utf-8-sig')
  assert header in s and 'END_LOG' in s and 'E2_FAIL' not in s and 'INVALID_ROW' not in s
  for r in read(f):
   if len(r)>2 and r[0] in ['E','D'] and r[1].isdigit():
    a=e if r[0]=='E' else d;seq=int(r[1]);assert seq not in a;a[seq]=r
  assert sorted(e)==list(range(lo,hi+1)) and sorted(d)==[i for i in e if (i-1)%8>=6]
 else:raise ValueError('missing log')
 a=np.loadtxt(src+'.csv',skiprows=1,delimiter=',');assert np.isfinite(a).all() and a.shape[1]==3
 a=a[:,0];b=np.flatnonzero(np.diff(np.r_[False,a<20,False])).reshape(-1,2)
 b=b[np.diff(b).ravel()>1000];assert len(b)==hi-lo+1
 print(src,len(a),len(b),np.diff(b).min(),np.diff(b).max(),np.diff(b[:,1]).min(),np.diff(b[:,1]).max())
 for n,(start,j) in enumerate(b,lo):
  i=n-1;t=i//8+1;k=i%8^((t-1)%2);m=names[k];N=[384000,384000,60000000,192000][k//2]
  off=17001;checks=['待核']*4
  if e:
   r=e[n];assert r[3]==m and int(r[2])==t
   delay,left,right,dur,events,late,mid,peak,lag=map(int,r[4:])
   assert right-left==60000000 and events==N and late==mid==0 and peak<20000 and abs(dur-90000000)<1000
   off=round((delay+left)/1000);checks=[late,mid,peak,lag]
   if k>=6:
    v=list(map(int,d[n][3:]));assert d[n][2]==m and v[:8]==([96000,0,0,96000] if k==6 else [0,96000,96000,0])+[0,0,96000,N]
    routes.append([n,m,*v])
  p=j+off;q=p+60000;y=a[p:q];assert len(y)==60000 and y.min()>20 and j+92000<=len(a)
  I=y.mean();dev=max(abs(a[p+h:q+h].mean()-I) for h in range(-5,6))
  st.append([n,t,m,src,j-start,j,p,q,I,I*V*.06,N,*checks,dev])
  data[t,k]=n,I,N,src,dev
save('stages','序号 轮 工况 文件 标记行数 唤醒行 起行含 末行不含 均值mA 60秒能量J 操作数 超时 窗内超时 峰值us 延迟us 平移5行最大偏差mA',st)
save('routes','序号 工况 n00 n01 n10 n11 目标错 段内变化 段间变化 links gap_us finish_us',routes)
cost=[]
for g,k in zip('ABCD',range(0,8,2)):
 x=[];z=[]
 for t in range(1,6):
  i,a,N,f,u=data[t,k];j,b,N2,f2,v=data[t,k+1];assert N==N2 and f==f2
  c=(b-a)*V*60*1e6/N
  pairs.append([g,t,f,i,j,a,b,b-a,c,(u+v)*V*60*1e6/N]);x.append(c);z.append(b-a)
 cost.append(np.mean(x));print(g,np.round(x,3),np.mean(x),np.mean(z),np.std(x,ddof=1))
 for src in ['987','789','合并']:
  r=np.array([p[7:] for p in pairs if p[0]==g and (src=='合并' or p[2]==src)])
  summary.append([g,src,len(r),*r.mean(0)[:2],r[:,1].std(ddof=1),r[:,1].min(),r[:,1].max(),r[:,2].max()])
save('pairs','组 轮 文件 对照序号 处理序号 对照mA 处理mA 差mA 单次差nJ 平移5行误差界nJ',pairs)
save('summary','组 文件 轮数 电流差mA 单次差nJ 轮间标准差nJ 最小值nJ 最大值nJ 平移5行误差界nJ',summary)
r=[u for u in csv.DictReader(open('triple.csv',encoding='utf-8-sig')) if u['M']=='2' and u['N']=='6'];assert len(r)==288
a,b,c,d=cost
T=[float(u[6]) for u in read('10_time_summary.csv')[1:]]
res=[]
for tag,field,unit,us in [('迁移D','mig',d,T[5]),('优先级抢占','priority',b,T[2]),('逐时隙决策','all',c,T[3]),('同刻重绑减少D','delta',d,T[5])]:
 n=np.mean([701 if field=='all' else int(u[field]) for u in r])
 res.append([tag,n,n*us,n*unit/1000 if unit is not None else '未估算']);print(tag,*res[-1][2:])
save('E3B','情景 平均次数 时间差us 能量差uJ',res)
