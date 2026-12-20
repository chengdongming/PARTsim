"""Rebuild the final tables from the original AB archive. Do not modify that archive."""
import argparse, csv, shutil, subprocess, sys, tempfile, zipfile
from pathlib import Path
from statistics import mean

ROOT = Path(__file__).resolve().parent
if not __debug__:
    raise SystemExit('Run without -O to retain validation checks.')
parser = argparse.ArgumentParser()
parser.add_argument('data', type=Path, help='original ZIP or extracted directory containing E1, E2 and E3')
parser.add_argument('output', type=Path, help='new directory')
parser.add_argument('--simulation', type=Path, help='E3 directory after run_all.sh, instead of archived simulation CSVs')
args = parser.parse_args()
data, out = args.data.resolve(), args.output.resolve()
archive = zipfile.ZipFile(data) if data.is_file() else None
def copy(rel,dst):
    dst.parent.mkdir(exist_ok=True,parents=True)
    if archive:
        with archive.open(rel) as a,dst.open('wb') as b: shutil.copyfileobj(a,b)
    else: shutil.copyfile(data/rel,dst)
def read(path):
    with path.open(encoding='utf-8-sig',newline='') as f:return list(csv.DictReader(f))
def csvrows(path):
    with path.open(encoding='utf-8-sig',newline='') as f:return list(csv.reader(f))
def run(*a):
    subprocess.run([sys.executable,*map(str,a)],check=True)
def save(name,rows):
    with (out/name).open('w',encoding='utf-8-sig',newline='') as f:csv.writer(f).writerows(rows)
def emit(i,rows):
    name=f'表{i:02}.csv'
    ref=csvrows(work/name)
    rows=[[str(v) for v in r] for r in rows]
    save(name,[ref[0],*rows])
    if args.simulation is None and rows!=ref[1:]:
        for j,(x,y) in enumerate(zip(rows,ref[1:]),1):
            if x!=y:raise ValueError((name,j,x,y))
        raise ValueError(name+' row count mismatch')
    print(name,'OK' if not args.simulation else 'computed')
out.mkdir(parents=True,exist_ok=False)
with tempfile.TemporaryDirectory() as tmp:
    work=Path(tmp)
    for i in range(1,10):
        n=f'表{i:02}.csv'
        copy('Tables/'+n,work/n)
    for f in ('E1/reproduce.py','E2/recalc.py','E2/timecheck.py','E3/summary.py'):
        shutil.copyfile(ROOT/f,work/Path(f).name)
    f='Experiment_1A_3V3_R01-R05'
    copy('E1/1A/raw/'+f+'.csv',work/(f+'.csv'))
    for n in ('Experiment_1BD_3V3_R01-R05.csv','serial.csv'):copy('E1/1BD/'+n,work/n)
    for n in ('987.csv','789.csv','987_serial.txt','789_serial.txt','raw/HV3E2Time_serial.txt'):copy('E2/'+n,work/n)
    for n in ['results/triple.csv','result/cases.csv','result/limit.csv','result/host.csv']:
        dest=work/('triple.csv' if 'triple' in n else n)
        dest.parent.mkdir(exist_ok=True,parents=True)
        if args.simulation:shutil.copyfile(args.simulation/n,dest)
        else:copy('E3/'+('' if 'triple' in n else 'ABcheck/')+n,dest)
    run(ROOT/'E1/analyze.py',work/(f+'.csv'),'3.3')
    for name in ('reproduce','timecheck','recalc','summary'):run(work/(name+'.py'))
    A=read(work/(f+'_summary.csv'))
    names=['双核空闲','仅 CPU0 持续计算','仅 CPU1 持续计算','双核持续计算','浅睡眠','深睡眠']
    emit(1,[[names[i],format(float(r['mean_mA'])*(1000 if i==5 else 1),'.3f')+(' μA' if i==5 else ' mA'),format(float(r['mean_J_60s'])*(1000 if i==5 else 1),'.3f')+(' mJ' if i==5 else ' J')] for i,r in enumerate(A)])
    B=read(work/'windows.csv')
    def stage(mode,j,col):return mean(float(r[col]) for r in B if r['mode']==mode and int(r['stage'])==j)
    emit(2,[[names[i].replace('持续',''),*[f'{stage("B",i+1,k):.3f}' for k in ['mA','total_J','dynamic_J']]] for i in range(4)])
    emit(3,[[label,*[f'{sum(stage("D",j,k) for j in js):.3f}' for k in ['duration_s','total_J','dynamic_J']]] for label,js in [('单核分次执行合计',[2,3]),('双核并行执行',[4])]])
    timing=read(work/'10_time_summary.csv')
    pairs=read(work/'pairs.csv')
    labels=['A　跨核','B　抢占','C　AB 决策']
    t4=[];t5=[]
    for label,code,count,idx in zip(labels,'DBC',[192000,384000,60000000],[5,2,3]):
        row=timing[idx]
        assert row['组']==code and (code!='D' or row['指标']=='实际迁移·完成')
        t4.append([label,format(float(row['对照_us']),'.3f'),format(float(row['处理_us']),'.3f'),format(float(row['差_us']),'+.3f')])
        r=[j for j in pairs if j['组']==code]
        assert [int(v['轮']) for v in r]==[1,2,3,4,5]
        a,b=[mean(float(v[k+'mA']) for v in r)*198000000/count for k in ('对照','处理')]
        t5.append([label,f'{a:,.2f}',f'{b:,.2f}',f'{b-a:+.2f}'])
    emit(4,t4);emit(5,t5)
    t=read(work/'triple.csv')
    assert len({r['case'] for r in t})==len(t)==864
    t6=[]
    for pct in ('80','100','120',None):
        a=[r for r in t if pct is None or r['pct']==pct]
        total=lambda k:sum(int(r[k]) for r in a)
        t6.append([pct+'%' if pct else '合并',*[round(100*total(k)/total('jobs')) for k in ('mig','priority','energy')],format(total('miss')/total('jobs'),'.2%'),f'{sum(r["miss"]=="0" for r in a)} / {len(a)}'])
    emit(6,t6)
    cost=read(work/'E3B.csv')
    emit(7,[[label,format(float(r['平均次数']),'.0f' if i==2 else '.2f'),format(float(r['时间差us']),'.2f'),format(float(r['能量差uJ']),'.3f')] for i,(label,r) in enumerate(zip(['跨核迁移','任务抢占','AB 决策'],cost))])
    shutil.copyfile(work/'E3B.csv',out/'表07与迁移减少量.csv')
    t8=[]
    def counts(label,pct,a):
        x,y,z=[sum(int(r[k]) for r in a) for k in ('mig','aff','rebind')]
        return [label,pct,f'{x:,}',f'{y:,}',f'{1-y/x:.2%}',f'{z:,}',f'{1-z/x:.2%}']
    for M,N,label in [(2,6,'双核六任务'),(2,10,'双核十任务'),(4,10,'四核十任务')]:
        for pct in (80,100,120):
            a=[r for r in t if (int(r['M']),int(r['N']),int(r['pct']))==(M,N,pct)]
            assert len(a)==96
            t8.append(counts(label,str(pct)+'%',a))
    emit(8,t8+[counts('合计','',t)])
    g=read(work/'result/summary.csv')[0]
    assert g['group']=='all'
    emit(9,[[label,format(int(g[k]),','),format(float(g[mode+'_saved_pct']),'.2f')+'%' if mode!='original' else '基准',format(float(g[mode+'_host_us']),'.2f'),format(int(g['miss']),',')] for label,k,mode in [('原版 AB','original','original'),('方案一　逐项检查','fast_checks','fast'),('方案二　跳过末项','limit_checks','limit')]])
    for n in ['comparison.csv','10_time_summary.csv','pairs.csv','result/summary.csv']:
        shutil.copyfile(work/n,out/Path(n).name)
    # External references in the appendix come from the archive, not the board.
    aa=csvrows(work/'表01.csv')[1:]
    for name in ('表A1.csv','表A2.csv','表A2_论文六种配置.csv'):copy('Tables/'+name,work/name)
    one=csvrows(work/'表A1.csv')
    for r,s in zip(one[1:],aa):r[-1]=s[1]
    two=csvrows(work/'表A2.csv')
    ref=csvrows(work/'表A2_论文六种配置.csv')[1:]
    for j in range(3,6):
        series=[float(r[j]) for r in ref]
        two[1][j-2]='～'.join(f'{v:.1f}' for v in sorted(set((min(series),max(series)))))
    power=[3.3*float(r['mean_mA']) for r in A[:4]]
    for r,w in zip(two[2:],power[1:]):r[1:]=[format(v,'.2f') for v in (power[0],w,w-power[0])]
    for name,rows in [('表A1.csv',one),('表A2.csv',two)]:
        assert rows==csvrows(work/name)
        save(name,rows)
        print(name,'OK')
if archive: archive.close()
