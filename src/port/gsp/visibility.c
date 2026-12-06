/* Conservative cell/portal visibility. No graphics API or game state; all scratch storage belongs to a query state. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "port/gsp/nugscnpc.h"

#define PLANES_MAX 128
#define POLYGON_MAX 64
#define PORTAL_PATH_MAX 24
#define WORK_MAX 2048
#define EPSILON 0.0001f

struct NUGSCNPCVIS_s {
    const NUGSCNPC_s *owner;
    uint32_t nodes, rooms, portals, work;
    bool *node, *room, *allowed, *path, *open, *assigned;
    float eye[3];
    bool valid, active, conservative;
    uint32_t *first, *links;
};

NUGSCNPCVIS_s *NuGScnPCVisCreate(const NUGSCNPC_s *s)
{
    if (!s || !s->room_count) return NULL;
    NUGSCNPCVIS_s *v = calloc(1,sizeof(*v));
    if (!v) return NULL;
    v->owner=s;
    v->nodes=s->node_count; v->rooms=s->room_count; v->portals=s->portal_count;
    v->node=calloc((size_t)s->node_count+1,sizeof(bool)); v->assigned=calloc((size_t)s->node_count+1,sizeof(bool));
    v->room=calloc(s->room_count,sizeof(bool)); v->allowed=calloc(s->room_count,sizeof(bool));
    v->path=calloc(s->room_count,sizeof(bool)); v->open=calloc((size_t)s->portal_count+1,sizeof(bool));
    v->first=calloc((size_t)s->room_count+1,sizeof(uint32_t));
    v->links=calloc((size_t)s->portal_count*2+1,sizeof(uint32_t));
    if (!v->node || !v->assigned || !v->room || !v->allowed || !v->path || !v->open || !v->first || !v->links) {
        NuGScnPCVisFree(v);
        return NULL;
    }
    for (uint32_t i=0;i<s->portal_count;i++) v->open[i]=(s->portals[i].flags & NUGSCNPC_PORTAL_OPEN)!=0;
    for (uint32_t i=0;i<s->portal_count;i++) for (int j=0;j<2;j++) v->first[s->portals[i].room[j]+1]++;
    for (uint32_t i=1;i<=s->room_count;i++) v->first[i]+=v->first[i-1];
    uint32_t cursor[NUGSCNPC_ROOMS_MAX];
    memcpy(cursor,v->first,(size_t)s->room_count*sizeof(uint32_t));
    for (uint32_t i=0;i<s->portal_count;i++) for (int j=0;j<2;j++) v->links[cursor[s->portals[i].room[j]]++]=i;
    for (uint32_t i=0;i<s->room_node_count;i++) v->assigned[s->room_nodes[i]]=true;
    for (uint32_t n=0;n<s->node_count;n++) {
        uint32_t at=n;
        for (uint32_t depth=0;at<s->node_count && depth<s->node_count;depth++) {
            if (s->nodes[at].anim!=NUGSCNPC_NONE || (s->nodes[at].flags & NUGSCNPC_NODE_SKY)) {
                v->assigned[n]=false;
                break;
            }
            at=s->nodes[at].parent;
        }
    }
    return v;
}

void NuGScnPCVisFree(NUGSCNPCVIS_s *v)
{
    if (!v) return;
    free(v->node); free(v->assigned); free(v->room); free(v->allowed);
    free(v->path); free(v->open); free(v->first); free(v->links); free(v);
}

bool NuGScnPCPortalOpen(const NUGSCNPC_s *s, NUGSCNPCVIS_s *v, uint32_t portal, bool open)
{
    if (!s || !v || v->owner!=s || portal>=s->portal_count || portal>=v->portals) return false;
    if (v->open[portal]!=open) { v->open[portal]=open; v->valid=false; }
    return true;
}

static float distance_to(const float plane[4], const float p[3])
{
    return plane[0]*p[0]+plane[1]*p[1]+plane[2]*p[2]+plane[3];
}

/* -1 on scratch overflow: never interpret an incomplete polygon as invisible. */
static int clip_polygon(float polygon[POLYGON_MAX][3], int count, const float plane[4])
{
    float out[POLYGON_MAX][3];
    int n=0;
    for (int i=0;i<count;i++) {
        const float *a=polygon[i], *b=polygon[(i+1)%count];
        float da=distance_to(plane,a), db=distance_to(plane,b);
        bool ia=da>=-EPSILON, ib=db>=-EPSILON;
        if (ia) {
            if (n==POLYGON_MAX) return -1;
            memcpy(out[n++],a,3*sizeof(float));
        }
        if (ia!=ib) {
            if (n==POLYGON_MAX) return -1;
            float t=da/(da-db);
            t=fmaxf(0.0f,fminf(1.0f,t));
            for (int j=0;j<3;j++) out[n][j]=a[j]+t*(b[j]-a[j]);
            n++;
        }
    }
    memcpy(polygon,out,(size_t)n*3*sizeof(float));
    return n;
}

static void walk(const NUGSCNPC_s *s,NUGSCNPCVIS_s *v,uint32_t room,
                 const float planes[PLANES_MAX][4],int count,int depth)
{
    if (++v->work>WORK_MAX || depth>=PORTAL_PATH_MAX) { v->conservative=true; return; }
    v->room[room]=true;
    v->path[room]=true;
    for (uint32_t link=v->first[room];link<v->first[room+1] && !v->conservative;link++) {
        if (++v->work>WORK_MAX) { v->conservative=true; break; }
        uint32_t p=v->links[link];
        const NUGSCNPCPORTAL_s *portal=&s->portals[p];
        if (!v->open[p] || (portal->room[0]!=room && portal->room[1]!=room)) continue;
        uint32_t other=portal->room[0]==room ? portal->room[1] : portal->room[0];
        if (v->path[other] || !v->allowed[other]) continue;
        float polygon[POLYGON_MAX][3];
        int n=(int)portal->points;
        memcpy(polygon,s->portal_points+portal->first_point,(size_t)n*3*sizeof(float));
        for (int c=0;c<count && n>0;c++) n=clip_polygon(polygon,n,planes[c]);
        if (n<0 || count+n+1>PLANES_MAX) { v->conservative=true; break; }
        if (n<3) continue;
        float next[PLANES_MAX][4],centre[3]={0};
        memcpy(next,planes,(size_t)count*4*sizeof(float));
        int nc=count;
        for (int i=0;i<n;i++) for (int j=0;j<3;j++) centre[j]+=polygon[i][j]/n;
        for (int i=0;i<n;i++) {
            float a[3],b[3];
            for (int j=0;j<3;j++) { a[j]=polygon[i][j]-v->eye[j]; b[j]=polygon[(i+1)%n][j]-v->eye[j]; }
            float normal[3]={a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
            float length=sqrtf(normal[0]*normal[0]+normal[1]*normal[1]+normal[2]*normal[2]);
            if (!isfinite(length)) { v->conservative=true; break; }
            if (length<1e-6f) continue; /* eye on a portal edge: keep the larger cone */
            float *plane=next[nc++];
            for (int j=0;j<3;j++) plane[j]=normal[j]/length;
            plane[3]=-(plane[0]*v->eye[0]+plane[1]*v->eye[1]+plane[2]*v->eye[2]);
            if (distance_to(plane,centre)<0) for (int j=0;j<4;j++) plane[j]=-plane[j];
        }
        if (v->conservative) break;
        float side=distance_to(portal->plane,v->eye);
        if (fabsf(side)>EPSILON) {
            float sign=side>0 ? -1.0f : 1.0f;
            for (int j=0;j<4;j++) next[nc][j]=portal->plane[j]*sign;
            nc++;
        }
        walk(s,v,other,next,nc,depth+1);
    }
    v->path[room]=false;
}

bool NuGScnPCVisAt(const NUGSCNPC_s *s,NUGSCNPCVIS_s *v,const float eye[3])
{
    if (!s || !v || v->owner!=s) return false;
    if (v->valid && !memcmp(v->eye,eye,sizeof(v->eye))) return v->active;
    memcpy(v->eye,eye,sizeof(v->eye)); v->valid=true; v->active=false; v->conservative=false; v->work=0;
    memset(v->node,1,(size_t)s->node_count*sizeof(bool));
    memset(v->room,0,(size_t)s->room_count*sizeof(bool));
    memset(v->path,0,(size_t)s->room_count*sizeof(bool));
    memset(v->allowed,s->has_pvs ? 0 : 1,(size_t)s->room_count*sizeof(bool));
    if (!isfinite(eye[0]) || !isfinite(eye[1]) || !isfinite(eye[2])) return false;
    for (uint32_t r=0;r<s->room_count;r++) {
        const float *box=s->rooms[r].box;
        bool in=true;
        for (int j=0;j<3;j++) in &= eye[j]>=box[j]-EPSILON && eye[j]<=box[j+3]+EPSILON;
        if (!in) continue;
        v->active=true; v->room[r]=true;
        if (s->has_pvs) {
            const NUGSCNPCPVS_s *p=&s->pvs[r];
            for (uint32_t j=0;j<p->count;j++) v->allowed[s->pvs_rooms[p->first+j]]=true;
        }
    }
    if (!v->active) return false; /* outside all cells: draw normally */
    if (s->has_portals) {
        bool start[NUGSCNPC_ROOMS_MAX];
        memcpy(start,v->room,(size_t)s->room_count*sizeof(bool));
        float planes[PLANES_MAX][4]={{0}};
        for (uint32_t r=0;r<s->room_count && !v->conservative;r++) if (start[r]) walk(s,v,r,planes,0,0);
        if (v->conservative) memcpy(v->room,v->allowed,(size_t)s->room_count*sizeof(bool));
    } else memcpy(v->room,v->allowed,(size_t)s->room_count*sizeof(bool));
    for (uint32_t n=0;n<s->node_count;n++) if (v->assigned[n]) v->node[n]=false;
    for (uint32_t r=0;r<s->room_count;r++) if (v->room[r]) {
        const NUGSCNPCROOM_s *room=&s->rooms[r];
        for (uint32_t j=0;j<room->nodes;j++) v->node[s->room_nodes[room->first_node+j]]=true;
    }
    return true;
}

bool NuGScnPCVisNode(const NUGSCNPCVIS_s *v,uint32_t node)
{
    return !v || node>=v->nodes || v->node[node];
}

bool NuGScnPCVisConservative(const NUGSCNPCVIS_s *v) { return v && v->conservative; }
