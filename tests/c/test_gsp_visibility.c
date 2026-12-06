#include <math.h>
#include <stdio.h>
#include <string.h>
#include "port/gsp/nugscnpc.h"

static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"line %d: %s\n",__LINE__,#x); failures++; } } while (0)

static void query(void)
{
    NUGSCNPCNODE_s nodes[4]={0};
    for (int i=0;i<4;i++) { nodes[i].parent=NUGSCNPC_NONE; nodes[i].anim=NUGSCNPC_NONE; }
    NUGSCNPCROOM_s rooms[3]={
        {{-3,-3,-1,3,3,5},0,1},{{-3,-3,5,3,3,10},1,1},{{-3,-3,10,3,3,15},2,1}
    };
    uint32_t memberships[]={0,1,2};
    float points[8][3]={{-1,-1,5},{1,-1,5},{1,1,5},{-1,1,5},
                        {2.2f,-0.3f,10},{2.8f,-0.3f,10},{2.8f,0.3f,10},{2.2f,0.3f,10}};
    NUGSCNPCPORTAL_s portals[2]={
        {"first",{0,1},0,4,NUGSCNPC_PORTAL_OPEN,{0,0,1,-5}},
        {"second",{1,2},4,4,NUGSCNPC_PORTAL_OPEN,{0,0,1,-10}}
    };
    NUGSCNPC_s s={.nodes=nodes,.node_count=4,.rooms=rooms,.room_count=3,.room_nodes=memberships,
        .room_node_count=3,.portals=portals,.portal_count=2,.portal_points=points,.portal_point_count=8,.has_portals=true};
    NUGSCNPCVIS_s *v=NuGScnPCVisCreate(&s);
    CHECK(v && NuGScnPCVisAt(&s,v,(float[]){0,0,0}));
    CHECK(NuGScnPCVisNode(v,0) && NuGScnPCVisNode(v,1) && !NuGScnPCVisNode(v,2));
    CHECK(NuGScnPCVisNode(v,3)); /* unassigned */
    CHECK(NuGScnPCVisAt(&s,v,(float[]){-1.5f,0,0}) && NuGScnPCVisNode(v,2));
    CHECK(NuGScnPCPortalOpen(&s,v,0,false));
    CHECK(NuGScnPCVisAt(&s,v,(float[]){-1.5f,0,0}) && !NuGScnPCVisNode(v,1) && !NuGScnPCVisNode(v,2));
    CHECK(NuGScnPCPortalOpen(&s,v,0,true));
    CHECK(NuGScnPCVisAt(&s,v,(float[]){-1.5f,0,0}) && NuGScnPCVisNode(v,2));
    CHECK(!NuGScnPCPortalOpen(&s,v,2,false));
    CHECK(!NuGScnPCVisAt(&s,v,(float[]){100,0,0}) && NuGScnPCVisNode(v,2));
    CHECK(!NuGScnPCVisAt(&s,v,(float[]){NAN,0,0}) && NuGScnPCVisNode(v,2));
    CHECK(NuGScnPCVisAt(&s,v,(float[]){0,0,5}) && NuGScnPCVisNode(v,2));
    NuGScnPCVisFree(v);
    /* A PVS is a per-camera-cell upper bound; no portals is a valid PVS-only scene. */
    uint32_t lists[]={0,1, 0,1,2, 1,2};
    NUGSCNPCPVS_s pvs[]={{0,2},{2,3},{5,2}};
    s.has_pvs=true; s.pvs=pvs; s.pvs_rooms=lists; s.pvs_room_count=7; s.has_portals=false;
    v=NuGScnPCVisCreate(&s);
    CHECK(v && NuGScnPCVisAt(&s,v,(float[]){0,0,0}) && !NuGScnPCVisNode(v,2));
    CHECK(NuGScnPCVisAt(&s,v,(float[]){0,0,7}) && NuGScnPCVisNode(v,2));
    NuGScnPCVisFree(v);
    /* A rigid animation, its descendants and sky never inherit static-cell culling. */
    nodes[2].anim=0; nodes[1].parent=2; nodes[0].flags=NUGSCNPC_NODE_SKY;
    v=NuGScnPCVisCreate(&s);
    CHECK(v && NuGScnPCVisAt(&s,v,(float[]){0,0,0}) && NuGScnPCVisNode(v,2) && NuGScnPCVisNode(v,1));
    NuGScnPCVisFree(v);
}

static void limits(void)
{
    NUGSCNPCROOM_s rooms[32]; NUGSCNPCNODE_s nodes[32]={0};
    NUGSCNPCPORTAL_s portals[31]={0}; float points[124][3]; uint32_t members[32];
    for (int i=0;i<32;i++) {
        rooms[i]=(NUGSCNPCROOM_s){{-2,-2,(float)i,2,2,(float)i+1},(uint32_t)i,1};
        nodes[i].parent=nodes[i].anim=NUGSCNPC_NONE; members[i]=(uint32_t)i;
        if (i==31) continue;
        portals[i]=(NUGSCNPCPORTAL_s){"door",{(uint32_t)i,(uint32_t)i+1},(uint32_t)i*4,4,1,{0,0,1,-(float)i-1}};
        for (int j=0;j<4;j++) {
            points[i*4+j][0]=(j==1 || j==2) ? 1 : -1;
            points[i*4+j][1]=j>=2 ? 1 : -1;
            points[i*4+j][2]=(float)i+1;
        }
    }
    NUGSCNPC_s s={.nodes=nodes,.node_count=32,.rooms=rooms,.room_count=32,.room_nodes=members,.room_node_count=32,
        .portals=portals,.portal_count=31,.portal_points=points,.portal_point_count=124,.has_portals=true};
    NUGSCNPCVIS_s *v=NuGScnPCVisCreate(&s);
    CHECK(v && NuGScnPCVisAt(&s,v,(float[]){0,0,0.5f}) && NuGScnPCVisConservative(v));
    for (uint32_t i=0;i<32;i++) CHECK(NuGScnPCVisNode(v,i));
    NuGScnPCVisFree(v);
    s.room_count=0; CHECK(!NuGScnPCVisCreate(&s)); CHECK(NuGScnPCVisNode(NULL,0));
}

int main(void)
{
    query(); limits();
    NUGSCNPCPROBE_s probes[4]={
        {.position={0,0,0},.box={-2,-2,-2,2,2,2},.strength=1},
        {.position={1,0,0},.box={-2,-2,-2,2,2,2},.strength=1},
        {.position={1,0,0},.box={-2,-2,-2,2,2,2},.strength=1,.priority=10},
        {.position={0,0,0},.box={-2,-2,-2,2,2,2},.strength=0,.priority=20}};
    uint32_t selected[2];
    CHECK(NuGScnPCSelectProbes(probes,4,(float[]){-.1f,-.1f,-.1f,.1f,.1f,.1f},selected)==2);
    CHECK(selected[0]==2 && selected[1]==0);
    CHECK(NuGScnPCSelectProbes(probes,2,(float[]){.9f,-.1f,-.1f,1.1f,.1f,.1f},selected)==2 && selected[0]==1);
    CHECK(!NuGScnPCSelectProbes(probes,4,(float[]){3,3,3,4,4,4},selected));
    CHECK(!NuGScnPCSelectProbes(probes,4,(float[]){NAN,0,0,1,1,1},selected));
    /* A flat floor/wall on a projection boundary still uses probes with a hard influence edge. */
    CHECK(NuGScnPCSelectProbes(probes,4,(float[]){-1,-2,-1,1,-2,1},selected)==2);
    if (!failures) puts("gsp-visibility: portal cones, doors, PVS, camera boundaries, moving nodes and conservative limits passed");
    return failures ? 1 : 0;
}
