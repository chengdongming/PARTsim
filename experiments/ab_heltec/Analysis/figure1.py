import matplotlib as mpl
mpl.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.patches import Rectangle
from matplotlib.font_manager import FontProperties
from fontTools.ttLib import TTFont
import tempfile,os
workspace=tempfile.TemporaryDirectory()
ttf=os.path.join(workspace.name,"sc.otf")
TTFont('/usr/share/fonts/opentype/noto/NotoSerifCJK-Regular.ttc',fontNumber=2).save(ttf)
font=FontProperties(fname=ttf)
mpl.rcParams.update({'pdf.fonttype':42,'mathtext.fontset':'stix','hatch.linewidth':.35})
fig=plt.figure(figsize=(16.35/2.54,7.23828/2.54))
ax=fig.add_axes([0,0,1,1]);ax.set(xlim=(0,1000),ylim=(0,443));ax.axis('off')
def txt(x,y,s,size=10,align='center'):
 ax.text(x,y,s,ha=align,va='center',fontproperties=font,fontsize=size)
def ln(x,y,u,v,l=.6,style='-'):
 ax.plot([x,u],[y,v],color='k',lw=l,ls=style)
for base,move in [(0,True),(511,False)]:
 x=base+105;w=118
 for i,s in enumerate(['时隙','可用能量','核 0','核 1']):txt(x-14,[411,359,289,207][i],s,9.65,'right')
 for k,(budget,a,b) in enumerate([(7,1,2),(4,1,0),(5,2 if move else 3,3 if move else 2)]):
  u=x+w*k
  txt(u+w/2,411,'$%d$'%(k+1),11.5);txt(u+w/2,359,'$%d$'%budget,11.5)
  for y,n in [(289,a),(207,b)]:
   if n:
    ax.add_patch(Rectangle((u,y-33),w,66,fc=['white','#c2d8ed','#f4bf87','#bfdfcf'][n],ec='k',lw=.65))
    txt(u+w/2,y+2,r'$\tau_{%d}$'%n,15)
   else:txt(u+w/2,y,'空闲',9)
 for k in range(4):
  u=x+k*w
  ln(u,341,u,327,.4,'--');ln(u,252,u,244,.4,'--')
 ln(x,384,x+3*w,384,.45)
 for y in [256,174]:
  ax.annotate('',(x+3*w+23,y),(x-4,y),arrowprops=dict(arrowstyle='->',lw=.65,color='black',shrinkA=0,shrinkB=0))
 txt(base+249,131,r'(a) 跨核恢复，$\tau_2$ 迁移 1 次' if move else r'(b) 原核恢复，$\tau_2$ 未迁移',10.3)
txt(500,74,r'优先级从高到低为 $\tau_1$、$\tau_2$、$\tau_3$，每时隙分别消耗 4、3、2 个能量单位。',9.7)
txt(500,26,r'时隙 2 中，$\tau_1$ 用完可用能量并完成，$\tau_2$ 暂停。时隙 3 中，$\tau_2$ 恢复执行，$\tau_3$ 到达并执行。',9.7)
name='AB_跨核与原核恢复调度图_彩色版'
fig.savefig(name+'.png',dpi=500);fig.savefig(name+'.pdf')
