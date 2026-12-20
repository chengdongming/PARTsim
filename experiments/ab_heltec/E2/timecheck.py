from pathlib import Path
import csv,statistics as st,os
os.chdir(Path(__file__).resolve().parent)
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
