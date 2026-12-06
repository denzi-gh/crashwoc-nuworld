#include "port/gsp/nugscnpc.h"
#include <math.h>

uint32_t NuGScnPCSelectProbes(const NUGSCNPCPROBE_s *probes,uint32_t count,const float box[6],uint32_t selected[2])
{
    uint32_t found=0;
    double distance[2]={0};
    selected[0]=selected[1]=NUGSCNPC_NONE;
    if (!probes) return 0;
    for (int j=0;j<3;j++) if (!isfinite(box[j]) || !isfinite(box[j+3]) || box[j]>box[j+3]) return 0;
    for (uint32_t i=0;i<count;i++) {
        const NUGSCNPCPROBE_s *p=&probes[i];
        if (!(p->strength>0)) continue;
        bool overlap=true;double d=0;
        for (int j=0;j<3;j++) {
            overlap &= box[j+3]>=p->box[j] && box[j]<=p->box[j+3];
            double delta=((double)box[j]+box[j+3])*0.5-p->position[j];d+=delta*delta;
        }
        if (!overlap) continue;
        uint32_t at=0;
        while (at<found && (probes[selected[at]].priority>p->priority ||
               (probes[selected[at]].priority==p->priority && distance[at]<=d))) at++;
        if (at>=2) continue;
        if (at==0 && found) { selected[1]=selected[0];distance[1]=distance[0]; }
        selected[at]=i;distance[at]=d;
        if (found<2) found++;
    }
    return found;
}
