from pathlib import Path
s=Path('librtsim/scheduler/gpfp_asap_block_scheduler.cpp').read_text()
a=s.index('        std::vector<AbsRTTask *> selected =\n            selectASAPBlockPrefix')
b=s.index('        if (_trace_logger',a)
orig=s[a:b]
def extract(f):
 x=Path(f).read_text()
 x=x[x.index('        std::vector<AbsRTTask *> selected;\n        const auto k='):x.index('        if(current_time==700)')]
 for y in ['++skipAB','++hitAB','++trialAB','++callsAB','++cmpAB']:x=x.replace(y,'(void)0')
 return x
alt=[orig,extract('build/fast.cxx'),extract('build/limit.cxx')]
code='''
        static thread_local long long ns[3]={};
        auto cpuTime=[](){timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);return t.tv_sec*1000000000LL+t.tv_nsec;};
        for(int order=0; order<3; ++order){
            int alg=(int(current_time)+order)%3;
            auto startCPU=cpuTime();
            switch(alg){
'''
for j,x in enumerate(alt):
 code+=f'case {j}: for(int repeat=0;repeat<64;repeat++){{ double reserved_energy=0; bool stopped_by_energy=false;\n'+x+'''
            asm volatile("" : : "g"(selected.data()),"g"(selected.size()),"m"(reserved_energy),"m"(stopped_by_energy) : "memory");
            } break;
'''
code+='''
            }
            ns[alg]+=cpuTime()-startCPU;
        }
        if(current_time==700) std::fprintf(stderr,"\\nCPUNS %lld %lld %lld\\n",ns[0],ns[1],ns[2]);
'''
Path('build/cpubench.cxx').write_text('#include <ctime>\n#include <cstdio>\n#include <algorithm>\n'+s[:a]+code+s[a:])
