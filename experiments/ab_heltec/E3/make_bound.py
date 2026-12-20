from pathlib import Path
p=Path('librtsim/scheduler/gpfp_asap_block_scheduler.cpp')
s=p.read_text()
s='''#include <algorithm>
#include <cstdio>
// Simulation experiment. One fixed task model per task, one simulation/process.
namespace { thread_local std::size_t cmpAB=0, trialAB=0, hitAB=0, skipAB=0, callsAB=0; }
'''+s
i=s.index('        std::vector<AbsRTTask *> selected =\n            selectASAPBlockPrefix')
j=s.index('        if (_trace_logger',i)
s=s[:i]+'''        cmpAB=0;
        std::vector<AbsRTTask *> selected;
        const auto k=std::min(processor_count,active_jobs.size());
        if(k==0) ++skipAB;
        else {
            bool reuse=false;
            if(k>=2 && _selection_frozen && _selection_tick+1==current_time &&
               _dispatch_selection_order.size()==k &&
               std::equal(_dispatch_selection_order.begin(),_dispatch_selection_order.end(),active_jobs.begin())){
                ++trialAB;
                ++cmpAB;
                // Fixed positive costs on the 10 nJ input grid; same 1 nJ tolerance.
                // Rejecting all k together rules out job k; test only the first k-1.
                reuse=true;
                if(available_energy+1e-9 >= _selected_energy){
                    ++hitAB;
                    selected=_dispatch_selection_order;
                    reserved_energy=_selected_energy;
                }else{
                    ++callsAB;
                    selected=selectASAPBlockPrefix(active_jobs,k-1,available_energy,
                                                   reserved_energy,stopped_by_energy);
                    stopped_by_energy=true;
                }
            }
            if(!reuse){
                ++callsAB;
                selected=selectASAPBlockPrefix(active_jobs,processor_count,available_energy,
                                               reserved_energy,stopped_by_energy);
            }
        }
        if(current_time==700) std::fprintf(stderr,"\\nABSTATS %zu %zu %zu %zu\\n",skipAB,trialAB,hitAB,callsAB);

'''+s[j:]
s=s.replace('selected.size() + static_cast<std::size_t>(stopped_by_energy));','cmpAB);').replace('            if (available_energy - reserved_energy <','            ++cmpAB;\n            if (available_energy - reserved_energy <')
assert s.count('++cmpAB')==2
Path('build/limit.cxx').write_text(s)
