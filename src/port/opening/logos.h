#pragma once
#include "port/gcutpc/nugcutpc.h"

/* The opening's titles and intro on the NXG CUT shots of port/cutpc (the descriptor, the registry and what the cut
   runtime asks for are there). */
struct NUGCUTSCENE_s;
struct NUGCUTPCCONFIG_s;
struct NUGCUTPCSCENE_s;
struct instNUGCUTSCENE_s;
struct csc_s;

/* The NXG CUT beside a .cut. */
void nw_logos_nxg_path(const char *cut, char *path, size_t size);
struct NUGCUTSCENE_s *nw_intro_shot_definition(char **name);
struct NUGCUTSCENE_s *nw_logos_definition(char **name);
/* The titles' clock in the PC player: started with StartCutMovie, updated before their instances update
   (gameplay/gcutscn.c). */
bool nw_logos_start_movie(void);
void nw_logos_seek(float time);
void nw_logos_before_update(struct instNUGCUTSCENE_s *scene, int paused);
void nw_logos_after_update(struct instNUGCUTSCENE_s *scene);
void nw_logos_close(void);
void nw_logos_release_clip(void);
char *nw_logos_beside(bool *loop);
/* LoadCutMovie(0) is loading the titles: the native title takes their first load (its shots from MOVIES.TXT). */
void nw_logos_title_loading(bool on);
/* The skip line of the title's TXT (skip on|off [to FRAME] [hint SECONDS]); false when the title is not played from
   a TXT that has one. to and hint are NAN when the line leaves them out. */
bool nw_logos_skip(bool *on, float *to, float *hint);
struct NUGCUTSCENE_s *nw_logos_beside_definition(const char *cut);

/* The intro's station clip while scene is that shot and the main one, with its frame signal and TXT; else NULL
   (port/cutpc's unlisted source while the intro plays). */
const NUGCUTPCSCENE_s *nw_nxg_intro_station(const struct instNUGCUTSCENE_s *scene, float **frame,
                                            const struct NUGCUTPCCONFIG_s **config);
