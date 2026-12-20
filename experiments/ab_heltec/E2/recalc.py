"""Validate timing pairs before converting the energy windows to per-event costs."""
import csv
import os
import statistics as st
from pathlib import Path

import numpy as np


def timing():
    lines=Path('raw/HV3E2Time_serial.txt').read_text().splitlines()
    assert lines[:4]==['RUNNING,HV3E2Time','STATUS,0x22','BEGIN_E2_TIME,v1,HV3E2Time,CPU_MHz=240,unit=us','AB_INPUT,3B81A369,AB_OUTPUT,13B5BB45']
    assert lines[-1]=='END_E2_TIME,PASS,A=20,B=10,C=50,D=20' and len(lines)==109
    pairs=[];summary=[]
    def record(g,label,i,n,x,y):
     pairs.append([g,label,i,n,x,y,x/n,y/n,(y-x)/n])
    for g,count in zip('ABCD',[10,10,50,10]):
     rows=[r for r in csv.reader(lines) if r[0]==g and r[1].isdigit()]
     assert [int(r[1]) for r in rows]==[i for i in range(1,count+1) for _ in range(2 if g in 'AD' else 1)]
     for i in range(1,count+1):
      a=[r for r in rows if int(r[1])==i]
      if g=='A':
       assert [r[2:4] for r in a]==[['0','64'],['1','64']]
       for j,l in [(4,'直接迁移·续跑'),(6,'直接迁移·完成')]:
        record(g,l,i,128,*[sum(int(r[k]) for r in a) for k in (j,j+1)])
      elif g=='D':
       for h,r in enumerate(a):
        assert r[2]==['D_STAY','D_MOVE'][h] and list(map(int,r[3:11]))==[[32,0,0,32,0,0,32,63],[0,32,32,0,0,0,31,63]][h]
       for j,l in [(11,'实际迁移·续跑'),(12,'实际迁移·完成')]:record(g,l,i,64,*[int(r[j]) for r in a])
      else:
       n,x,y=map(int,a[0][2:]);assert n==(128 if g=='B' else 2000)
       record(g,'抢占·双作业完成' if g=='B' else 'AB 决策',i,n,x,y)
    for l in dict.fromkeys(r[1] for r in pairs):
     a=[r for r in pairs if r[1]==l];z=[r[-1] for r in a]
     summary.append([a[0][0],l,len(a),a[0][3],*[st.mean(r[k] for r in a) for k in (6,7,8)],st.stdev(z),min(z),max(z)])
     print(summary[-1])
    for name,head,body in [('09_time_pairs','组 指标 配对 每侧次数 对照累计_us 处理累计_us 对照均值_us 处理均值_us 差_us',pairs),('10_time_summary','组 指标 对数 每对每侧次数 对照_us 处理_us 差_us 配对差SD_us 差最小_us 差最大_us',summary)]:
     with open(name+'.csv','w',encoding='utf-8-sig',newline='') as f:
      w=csv.writer(f);w.writerow(head.split());w.writerows([[round(v,10) if isinstance(v,float) else v for v in r] for r in body])


def energy():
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


if __name__ == "__main__":
    os.chdir(Path(__file__).resolve().parent)
    timing()
    energy()
