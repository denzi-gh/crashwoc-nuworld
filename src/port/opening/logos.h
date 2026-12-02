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
struct NUGCUTPCCONFIG_s;
/* config: the shot's TXT, borrowed for as long as the shot lives; NULL to read the one beside the CSP. scene: its
   CSP as the PC player's movie read it, borrowed likewise; NULL to read the one at path. */
struct NUGCUTPCSCENE_s;
struct NUGCUTSCENE_s *nw_csp_load_intro_shot(const char *path, struct csc_s *models,
                                             const struct NUGCUTPCCONFIG_s *config,
                                             const struct NUGCUTPCSCENE_s *scene);
void nw_csp_release_intro_shots(void);

struct NUGCUTSCENE_s *nw_logos_definition(char **name);
/* The titles' clock in the PC player: started with StartCutMovie, updated before their instances update
   (gameplay/gcutscn.c). */
bool nw_logos_start_movie(void);
void nw_logos_seek(float time);
struct instNUGCUTSCENE_s;
void nw_logos_before_update(struct instNUGCUTSCENE_s *scene, int paused);
void nw_logos_after_update(struct instNUGCUTSCENE_s *scene);
void nw_logos_close(void);
void nw_logos_release_clip(void);
bool nw_logos_camera(struct NUGCUTSCENE_s *def, int index, float time, struct numtx_s *out);
bool nw_logos_body(struct NUGCUTCHAR_s *desc, float time, NUGCUTPCCHARPOSE_s *pose);
bool nw_logos_rigid(struct NUGCUTRIGID_s *desc, float time, struct numtx_s *out);
bool nw_logos_palette(struct NUGCUTCHAR_s *character, float time, struct numtx_s *out);
struct NwMorphWeights;
bool nw_logos_faces(struct NUGCUTCHAR_s *character, float time, struct NwMorphWeights *faces); /* 8 */
bool nw_logos_locator(struct NUGCUTSCENE_s *def, unsigned index, float time, NUGCUTPCLOCATORPOSE_s *pose);
struct instNUGCUTSCENE_s;
bool nw_logos_update_camera(struct instNUGCUTSCENE_s *scene, float time);
bool nw_logos_owns(const struct NUGCUTSCENE_s *def);
bool nw_logos_render(struct instNUGCUTSCENE_s *scene, struct NUGCUTCHAR_s *c, float time);
char *nw_logos_beside(bool *loop);
/* The TXT of a shot the native player loaded (NULL for another), for how it is played: rate, render group. */
struct NUGCUTPCCONFIG_s;
const struct NUGCUTPCCONFIG_s *nw_logos_shot_config(const struct NUGCUTSCENE_s *def);
/* LoadCutMovie(0) is loading the titles: the native title takes their first load (its shots from MOVIES.TXT). */
void nw_logos_title_loading(bool on);
/* The skip line of the title's TXT (skip on|off [to FRAME] [hint SECONDS]); false when the title is not played from
   a TXT that has one. to and hint are NAN when the line leaves them out. */
bool nw_logos_skip(bool *on, float *to, float *hint);
struct NUGCUTSCENE_s *nw_logos_beside_definition(const char *cut);

/* The intro's station clip while scene is that shot and the main one, with its frame signal and TXT; else NULL. */
const NUGCUTPCSCENE_s *nw_csp_intro_station(const struct instNUGCUTSCENE_s *scene, float **frame,
                                            const struct NUGCUTPCCONFIG_s **config);
/* The game camera's own lens back, and the main shot's FOV and clip planes on it. */
struct SDL_IOStream;
bool nw_csp_fidelity(const char *csp_path, struct NUGCUTSCENE_s *cut, struct csc_s *models, float step, bool palettes,
                     bool all, float tolerance, struct SDL_IOStream *out, unsigned *cameras,
                     unsigned *objects, unsigned *poses);
void nw_csp_lens_restore(void);
void nw_csp_lens_apply(const struct instNUGCUTSCENE_s *current);
float *nw_csp_events(const char *csp_path, const struct NUGCUTPCCONFIG_s *config);
void nw_csp_signals_restore(void);
void nw_csp_signals_apply(const struct instNUGCUTSCENE_s *current);
