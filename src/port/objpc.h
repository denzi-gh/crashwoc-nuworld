#ifndef NUWORLD_OBJPC_H
#define NUWORLD_OBJPC_H

#include <stdbool.h>

struct numtx_s;
struct edobject_s;
struct nugscn_s;
struct nuvec_s;

typedef bool (*NwObjPCEffectObserver)(int object, bool sound, int resource, int count,
                                    const struct nuvec_s *position);

bool nw_objpc_begin(const char *obj);
void nw_objpc_reset(void);
void nw_objpc_apply(int record, const char *name, struct edobject_s *retail);
float nw_objpc_contact_hold(int record);
void nw_objpc_note_platform(int record);
int nw_objpc_record(void);
bool nw_objpc_configured(int record);
bool nw_objpc_pose(int record, float frame, struct numtx_s *pose);
void nw_objpc_effect_observer(NwObjPCEffectObserver observer);
bool nw_objpc_dispatch_effect(int object, bool sound, int resource, int count, const struct nuvec_s *position);
bool nw_objpc_load_native(const char *obj, struct nugscn_s *scene);
void nw_objpc_native_reset(void);
bool nw_objpc_native_configured(int record);
void nw_objpc_native_contact(int platform);
void nw_objpc_native_update(float dt);

#endif
