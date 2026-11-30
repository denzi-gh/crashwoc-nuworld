#pragma once
#include "port/gcutpc/nugcutpc.h"

struct NUGCUTSCENE_s;
struct NUGCUTCHAR_s;
struct NUGCUTRIGID_s;
struct NUHGOBJ_s;
struct nuanimdata2_s;
struct numtx_s;

struct csc_s;
struct NUGCUTSCENE_s *nw_intro_shot_definition(char **name);
struct NUGCUTSCENE_s *nw_csp_load_intro_shot(const char *path, struct csc_s *models);
void nw_csp_release_intro_shots(void);

struct NUGCUTSCENE_s *nw_logos_definition(char **name);
void nw_logos_close(void);
void nw_logos_release_clip(void);
bool nw_logos_camera(struct NUGCUTSCENE_s *def, int index, float time, struct numtx_s *out);
bool nw_logos_body(struct NUGCUTCHAR_s *desc, float time, NUGCUTPCCHARPOSE_s *pose);
bool nw_logos_rigid(struct NUGCUTRIGID_s *desc, float time, struct numtx_s *out);
bool nw_logos_palette(struct NUGCUTCHAR_s *character, float time, struct numtx_s *out);
bool nw_logos_locator(struct NUGCUTSCENE_s *def, unsigned index, float time, NUGCUTPCLOCATORPOSE_s *pose);
struct instNUGCUTSCENE_s;
bool nw_logos_update_camera(struct instNUGCUTSCENE_s *scene, float time);
bool nw_logos_owns(const struct NUGCUTSCENE_s *def);
bool nw_logos_render(struct instNUGCUTSCENE_s *scene, struct NUGCUTCHAR_s *c, float time);
char *nw_logos_beside(bool *loop);
struct NUGCUTSCENE_s *nw_logos_beside_definition(const char *cut);
