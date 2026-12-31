/* Actual CUT camera and GHG skeletal animation through the cut playback service. Local assets only. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>
#include "port/cutplay.h"
#include "port/opening/internal.h"
#include "port/cutpc/cutpc.h"
#include "port/signals.h"
#include "port/subtitles.h"
#include "port/gcutpc/nugcutpc_config.h"
#include "port/nutexanm.h"
#include "game/cut.h"

extern volatile unsigned char SOUND_SPUKeyStatus[48];
void InitCutScenes(void);
void ParticleReset(void);
#include "port/game.h"
#include "nucore/nufile.h"
#include "nu3d/nuanim.h"
#include "nu3d/numtl.h"
#include "nu3d/nutex.h"
#include "shim/shim.h"
#include "vfs/vfs.h"

void NuHGobjEvalAnim2__retail(struct NUHGOBJ_s *, struct nuanimdata2_s *, float, int, struct NUJOINTANIM_s *, struct numtx_s *);
void instNuGCutCamSysUpdate__retail(struct instNUGCUTSCENE_s *, float);
void nw_mul(struct numtx_s *, const struct numtx_s *, const struct numtx_s *);
void nw_affine_inverse(struct numtx_s *, const struct numtx_s *);
extern struct numtx_s cutscenecammtx;
extern struct csc_s *CutChar;
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"line %d: %s (%s)\n",__LINE__,#x,SDL_GetError()); return 1; } } while (0)
static char cut_heap[16 << 20], model_heap[16 << 20];
typedef struct {
    struct instNUGCUTSCENE_s scene;
    struct NUHGOBJ_s *model;
    struct NUGCUTCHAR_s *character;
    bool current;
} Fixture;
static struct instNUGCUTSCENE_s *scene(void *context, const char *id)
{
    return !strcmp(id,"logos") ? &((Fixture *)context)->scene : NULL;
}
static struct instNUGCUTSCENE_s *current(void *context)
{
    Fixture *f = context; return f->current ? &f->scene : NULL;
}
static bool pose_matches(NwCutPlayback *service, Fixture *f, float seconds, float origin, float delay)
{
    struct numtx_s base[256], result[256], expected[256], held[256];
    NuHGobjEvalAnim2__retail(f->model,f->character->joint_anim,960,0,NULL,base);
    memcpy(result,base,sizeof(base)); memcpy(expected,base,sizeof(base));
    float since = (seconds-origin)-delay;
    float t = 918.0f+(since > 0 ? since*36.0f : 0);
    if (t < 951) {
        NuHGobjEvalAnim2__retail(f->model,f->character->joint_anim,t,0,NULL,held);
        struct numtx_s inv, carry;
        nw_affine_inverse(&inv,&held[0]); nw_mul(&carry,&inv,&base[0]);
        for (unsigned j = 0; j < f->model->num_joints; j++) {
            const char *name = f->model->joints[j].name;
            bool panel = name && (!strncmp(name,"The_",4) || !strncmp(name,"Wrath_",6) || !strncmp(name,"Of_",3) ||
                                 !strncmp(name,"Cortex_",7) || !strncmp(name,"Dot_",4));
            if (panel) nw_mul(&expected[j],&held[j],&carry);
        }
    }
    return nw_cutplay_apply(service,f->model,960,result) && !memcmp(result,expected,f->model->num_joints*sizeof(*result));
}
static int compare_logos_poses(void)
{
    const float frames[] = {1, 82.5f, 326.25f, 690, 918, 943.5f, 961};
    union variptr_u heap = {.charptr=cut_heap}, end = {.charptr=cut_heap+sizeof(cut_heap)};
    /* No cast while loading the reference: read the original CUT, without selecting its native companion. */
    struct csc_s *cast = CutChar;
    CutChar = NULL;
    struct NUGCUTSCENE_s *reference = NuGCutSceneLoad("levels\\b\\logos\\logosr.cut", &heap, &end);
    CutChar = cast;
    CHECK(reference && reference != CutScene[0] && !nw_cutpc_owns(reference));
    float largest = 0;
    for (unsigned i = 0; i < CutScene[0]->chardef->count; i++) {
        struct NUGCUTCHAR_s *c = &CutScene[0]->chardef->chars[i];
        struct NUHGOBJ_s *model = c->character;
        for (size_t f = 0; f < SDL_arraysize(frames); f++) {
            struct numtx_s legacy[256], native[256];
            CHECK(nw_cutpc_palette(c, frames[f], native));
            NuHGobjEvalAnim2__retail(model, reference->chardef->chars[i].joint_anim, frames[f], 0, NULL, legacy);
            for (int j = 0; j < model->num_joints; j++) {
                float a[16], b[16];
                memcpy(a, &legacy[j], sizeof(a));
                memcpy(b, &native[j], sizeof(b));
                for (int k = 0; k < 16; k++) {
                    CHECK(isfinite(a[k]) && isfinite(b[k]));
                    largest = fmaxf(largest, fabsf(a[k] - b[k]));
                }
            }
        }
    }
    printf("LOGOSR maximum joint matrix difference: %.6g\n", largest);
    CHECK(largest < .01f);
    return 0;
}

/* The intro on the PC player's clock as the game moves it each frame (SetCutMovieRate, then the shot's update), until
   shot `to` is the one drawn; false if it is not after `frames` frames. */
static bool play_to_shot(int to, int frames)
{
    for (int i = 0; i < frames && cutworldix < to; i++) {
        SetCutMovieRate();
        instNuGCutSceneUpdate(CutInst[cutworldix], 0);
    }
    return cutworldix == to;
}

/* Exercise the same title load and the same between-updates handoff as New Game. */
static int resident_intro(void)
{
    const int size = 0x1200000;
    superbuffer_ptr.charptr = nw_superbuffer_alloc(size, __FILE__, __LINE__);
    CHECK(superbuffer_ptr.charptr);
    superbuffer_end.charptr = superbuffer_ptr.charptr + size;
    NuTrigInit();
    ParticleReset();
    InitCutScenes();
    cutmovie = 0;
    CHECK(LoadCutMovie(0) && nw_intro_ready());
    if (NuFileSize("levels\\b\\logos\\logosr_nxg.cut") > 0) {
        CHECK(nw_cutpc_owns(CutScene[0]));
        if (NuFileSize("levels\\b\\logos\\logosr.cut") > 0) CHECK(compare_logos_poses() == 0);
    }
    struct nugscn_s *station = nw_op.station_scene;
    CHECK(station && nw_op.station >= 0);
    struct NUGCUTSCENE_s *title_definition = CutScene[1], *station_definition = CutScene[nw_op.station];
    if (getenv("NUWORLD_TEST_NATIVE_TITLE_SHOTS")) {
        CHECK(NuFileSize("levels\\b\\logos\\logos2r.cut") <= 0);
        CHECK(NuFileSize("levels\\b\\intro2\\stationt.cut") <= 0);
        CHECK(nw_cutpc_owns(CutScene[1]) && nw_cutpc_owns(CutScene[nw_op.station]));
        CHECK(CutInst[0]->chain == CutInst[1]);
        CHECK(CutInst[1]->flags & NUGCUTSCENE_LOOP);
        CHECK(CutInst[nw_op.station]->flags & NUGCUTSCENE_LOOP);
        struct numtx_s menu_camera, station_camera;
        CHECK(nw_cutplay_camera_sample(CutInst[1], -1, 1, &menu_camera));
        CHECK(nw_cutplay_camera_sample(CutInst[nw_op.station], -1, 1, &station_camera));
        CHECK(menu_camera._30 != station_camera._30);
    }
    NuMtxSetIdentity(&nw_op.real);
    nw_op.real._30 = 7.5f;
    nw_go.phase = NW_GO_READY;
    next_cut_movie = 1;
    char *heap_before = superbuffer_ptr.charptr;
    SOUND_SPUKeyStatus[4] = 0;
    SetCutMovieRate();
    CHECK(cutmovie == 0 && nw_intro_ready() && nw_go.phase == NW_GO_READY);
    struct nuinstance_s *target[4];
    struct numtx_s before[4];
    const char *names[] = {"station1", "lower_ring", "top_ring", "stationEarth"};
    for (int i = 0; i < 4; i++) {
        struct nuhspecial_s special;
        CHECK(NuSpecialFind(station, &special, (char *)names[i]));
        target[i] = special.special->instance;
        before[i] = target[i]->mtx;
    }
    SOUND_SPUKeyStatus[4] = 1;
    SetCutMovieRate();
    if (getenv("NUWORLD_TEST_NATIVE_TITLE_SHOTS"))
        CHECK(!nw_cutpc_owns(title_definition) && !nw_cutpc_owns(station_definition));
    CHECK(cutmovie == 1 && next_cut_movie == -1 && nw_intro.on && !nw_intro_ready());
    CHECK(world_scene[0] == station && superbuffer_ptr.charptr == heap_before);
    CHECK(CutAudio[0] == 173 && !CutInst[0]->chain); /* the PC player chains the intro's shots */
    CHECK(!CutScene[0]->rigiddef && !CutScene[0]->camdef); /* all tracks come from NXG CUT */
    instNuGCutSceneUpdate(CutInst[0], 0);
    CHECK(fabsf(cutscenecammtx._30 - 7.5f) < 0.0001f);
    for (int i = 0; i < 4; i++) CHECK(!memcmp(&before[i], &target[i]->mtx, sizeof(before[i])));
    /* the station on the player's clock: some 45 frames on, its objects have moved */
    for (int i = 0; i < 90 && CutInst[0]->time < 45; i++) {
        SetCutMovieRate();
        instNuGCutSceneUpdate(CutInst[0], 0);
    }
    CHECK(cutworldix == 0 && CutInst[0]->time >= 45);
    CHECK(memcmp(&before[1], &target[1]->mtx, sizeof(before[1])) != 0);
    CHECK(superbuffer_ptr.charptr == heap_before);
    if (getenv("NUWORLD_TEST_NXG_SIGNALS")) {
        float *value = nw_signal("test.nxg.light");
        CHECK(value);
        *value = 7;
        CHECK(nw_signal_event("test.nxg.reached", NW_EVENT_REACH, value, 30, 0));
        const float *reached = nw_signal_find("test.nxg.reached");
        /* SURF.TXT in the fixture: event test.nxg.cue 15, on the shot's own frame signal. */
        const float *cue = nw_signal_find("test.nxg.cue"), *frame = nw_signal_find("cut.surf.frame");
        CHECK(cue && frame && *frame == -1e9f && !nw_signal_happened(cue));
        cutworldix = 3;
        CutInst[3]->time = 10;
        nw_texanim_scene_cut(CutInst[3]);
        CHECK(*value == 20 && !nw_signal_happened(reached));
        CHECK(*frame == 10 && !nw_signal_happened(cue));
        CutInst[3]->time = 20;
        nw_texanim_scene_cut(CutInst[2]); /* the callback from a different shot */
        CHECK(*value == 40 && nw_signal_happened(reached));
        CHECK(*frame == 20 && nw_signal_happened(cue));
        float when = *cue;
        CutInst[3]->time = 5; /* a loop: the event has happened once */
        nw_texanim_scene_cut(CutInst[3]);
        CutInst[3]->time = 20;
        nw_texanim_scene_cut(CutInst[3]);
        CHECK(nw_signal_happened(cue) && *cue == when);
        cutworldix = 4;
        CutInst[4]->time = 50; /* another shot's frame is not this one's */
        nw_texanim_scene_cut(CutInst[4]);
        CHECK(*value == 7 && *frame == -1e9f && nw_signal_happened(cue));
        nw_signal_events_reset();
        nw_texanim_scene_cut(CutInst[4]);
        CHECK(!nw_signal_happened(cue));
        CutInst[4]->time = 0;
        /* The fixture's lens: the SURF camera gives FOV and near plane, its TXT the far plane, 321 then 654 from
           frame 15; the next shot gives none. */
        static struct nucamera_s lens_camera;
        struct nucamera_s *game_camera = pNuCam;
        pNuCam = &lens_camera;
        lens_camera.fov = 0.75f, lens_camera.nearclip = 0.15f, lens_camera.farclip = 1000;
        CutInst[3]->time = 10;
        nw_cutpc_lens_apply(CutInst[3]);
        CHECK(lens_camera.fov == 0.9f && lens_camera.nearclip == 0.25f && lens_camera.farclip == 321);
        CutInst[3]->time = 20;
        nw_cutpc_lens_apply(CutInst[3]);
        CHECK(lens_camera.fov == 0.9f && lens_camera.nearclip == 0.25f && lens_camera.farclip == 654);
        nw_cutpc_lens_apply(CutInst[4]);
        CHECK(lens_camera.fov == 0.75f && lens_camera.nearclip == 0.15f && lens_camera.farclip == 1000);
        nw_cutpc_lens_apply(CutInst[3]);
        lens_camera.farclip = 0.2f; /* no room for the planes: the game's stay */
        nw_cutpc_lens_restore();
        CHECK(lens_camera.fov == 0.75f && lens_camera.farclip == 1000);
        pNuCam = game_camera;
        /* The fixture's subtitle blocks: words from frame 12 to 18, then text 5 of the language from frame 30. */
        NwSubtitleShown shown;
        static const char lines[] = "text 5 \"Crash: Per numero\"\n";
        CHECK(nw_subtitles_read(NW_SUBTITLE_IT, lines, sizeof(lines) - 1, NULL, 0));
        cutworldix = 3;
        CutInst[3]->time = 11;
        CHECK(!nw_cutpc_subtitle(NW_SUBTITLE_IT, &shown));
        CutInst[3]->time = 15;
        CHECK(nw_cutpc_subtitle(NW_SUBTITLE_EN, &shown) && !strcmp(shown.text, "Coco: Written here"));
        CHECK(shown.block && shown.block->scale == 1.25f && shown.since == 0.1f && shown.left == 0.1f); /* 30 a second */
        CutInst[3]->time = 18;
        CHECK(!nw_cutpc_subtitle(NW_SUBTITLE_IT, &shown));
        CutInst[3]->time = 45;
        CHECK(nw_cutpc_subtitle(NW_SUBTITLE_IT, &shown) && !strcmp(shown.text, "Crash: Per numero"));
        CHECK(shown.since == 0.5f && shown.left == INFINITY);
        CHECK(!nw_cutpc_subtitle(NW_SUBTITLE_FR, &shown)); /* a language without that number shows nothing */
        cutworldix = 4;
        CHECK(!nw_cutpc_subtitle(NW_SUBTITLE_IT, &shown));
        cutworldix = 4;
        CutInst[3]->time = 20;
        CHECK(nw_subtitles_read(NW_SUBTITLE_IT, "", 0, NULL, 0));
        cutworldix = 3;
        nw_texanim_scene_cut(CutInst[3]);
        CHECK(*value == 40);
        nw_cutpc_signals_restore();
        CHECK(*value == 7);
        cutworldix = 0;
        puts("NXG CUT signals, TXT events, lens and subtitles: timeline, secondary callback, loop, shot switch and reset passed");
    }
    if (getenv("NUWORLD_TEST_NATIVE_INTRO_SHOT")) {
        const int shot = 3; /* slot between INCHAMBR and SUNNY */
        CHECK(NuFileSize("levels\\b\\intro2\\surf.cut") <= 0);
        CHECK(nw_cutpc_owns(CutScene[shot]));
        CHECK(!CutInst[shot - 1]->chain && !CutInst[shot]->chain); /* the PC player chains the shots */
        struct numtx_s camera_a, camera_b, joints_a[256], joints_b[256];
        CHECK(nw_cutplay_camera_sample(CutInst[shot], -1, 1, &camera_a));
        CHECK(nw_cutplay_camera_sample(CutInst[shot], -1, 30, &camera_b));
        CHECK(camera_a._30 != camera_b._30);
        struct NUGCUTCHAR_s *actor = CutScene[shot]->chardef->chars;
        NUGCUTPCCHARPOSE_s pose;
        CHECK(nw_cutpc_body(actor, 30, &pose) && pose.face_layer_count == 2);
        NUGCUTPCLOCATORPOSE_s locator;
        CHECK(actor->nlocators == 1 && actor->first_locator == 1);
        CHECK(nw_cutpc_locator(CutScene[shot], actor->first_locator, 30, &locator));
        CHECK(locator.parent_kind == NUGCUTPC_PARENT_CHARACTER && locator.joint == 0);
        CHECK(nw_cutpc_palette(actor, 1, joints_a) && nw_cutpc_palette(actor, 30, joints_b));
        CHECK(memcmp(joints_a, joints_b, ((struct NUHGOBJ_s *)actor->character)->num_joints * sizeof(*joints_a)) != 0);
        /* Into the shot and out of it on the player's clock. Going in, the streams are stopped (the wait for SURF's
           voice ends at once); in it, its voice plays (the player holds the shot until it does). */
        SOUND_SPUKeyStatus[4] = 0;
        CHECK(play_to_shot(shot, 40000));
        SOUND_SPUKeyStatus[4] = 1;
        CHECK(play_to_shot(shot + 1, 40000));
        puts("native intro shot: camera, palette, both face layers and transition passed");
    }
    if (getenv("NUWORLD_TEST_ALL_NXG_SHOTS")) {
        extern s32 cut_on;
        cut_on = 1;
        SOUND_SPUKeyStatus[4] = 0;
        CHECK(play_to_shot(4, 80000)); /* without the single-shot test, from the station on */
        SOUND_SPUKeyStatus[4] = 1;
        for (int i = 4; i <= 10; i++) {
            CHECK(cutworldix == i && nw_cutpc_owns(CutScene[i]));
            if (i == 10) {
                struct instNUGCUTSCENE_s *last = CutInst[i];
                struct NUGCUTLOCATORSYS_s *locators = last->def->locatordef;
                CHECK(locators && locators->count == 1);
                fade_rate = 0;
                instNuGCutLocatorUpdate(last, locators, last->locatorsys->locators, locators->locators, 30, NULL);
                CHECK(fade_rate > 0);
                fade_rate = 0;
                instNuGCutLocatorUpdate(last, locators, last->locatorsys->locators, locators->locators, 31, NULL);
                CHECK(!fade_rate);
            }
            if (i < 10) CHECK(play_to_shot(i + 1, 40000));
        }
        for (int i = 0; i < 40000 && cut_on; i++) { /* the last shot to its end: the movie ends */
            SetCutMovieRate();
            instNuGCutSceneUpdate(CutInst[cutworldix], 0);
        }
        CHECK(!cut_on);
        puts("native intro chain: all remaining NXG CUT shots completed and the movie ended");
    }
    CloseCutMovie(1);
    CHECK(!nw_intro.on && !nw_intro_ready());
    puts("resident intro: shared scene, same heap cursor, continuous camera, audio hold and next shot passed");
    return 0;
}

int main(int argc, char **argv)
{
    const char *root = getenv("NUWORLD_TEST_OPENING_DATA");
    if (!root) { puts("NUWORLD_TEST_OPENING_DATA is not set: skipped"); return 77; }
    nw_game_host_enter();
    NwVfs vfs; CHECK(nw_vfs_init(&vfs,root)); nw_shim_file_init(&vfs);
    NuFileInitEx(1,1); NuTexInit(); NuMtlInit();
    if (argc == 2 && !strcmp(argv[1], "--resident-intro")) {
        if (NuFileSize("levels\\b\\intro2\\stationr_nxg.cut") <= 0) return 77;
        SDL_SetEnvironmentVariable(SDL_GetEnvironment(), "NUWORLD_OPENING", "", false);
        return resident_intro();
    }
    union variptr_u heap = {.charptr=cut_heap}, end = {.charptr=cut_heap+sizeof(cut_heap)};
    Fixture f = {0}; f.scene.def = NuGCutSceneLoad("levels\\b\\logos\\logosr.cut",&heap,&end); CHECK(f.scene.def);
    heap.charptr = model_heap; f.model = NuGHGRead(&heap,"levels\\b\\logos\\title.ghg"); CHECK(f.model);
    for (unsigned i = 0; i < f.scene.def->chardef->count; i++) {
        struct NUGCUTCHAR_s *c = &f.scene.def->chardef->chars[i];
        if (c->name && !strcmp(c->name,"title")) f.character = c;
    }
    CHECK(f.character && f.character->joint_anim); f.character->character = f.model;
    struct instNUGCUTCAM_s *cams = calloc(f.scene.def->camdef->ncutcams,sizeof(*cams)); CHECK(cams);
    struct instNUGCUTCAMSYS_s camera = {.current=0,.cams=cams}; f.scene.camsys = &camera;
    float origin = 0, delay = .25f, enabled = 1;
    static const char *const joints[] = {"The_*", "Wrath_*", "Of_*", "Cortex_*", "Dot_*"};
    const NwMotion view = {.id="view",.source="logos",.first=500,.last=700,.rate=36,.camera=0};
    const NwMotion letters = {.id="letters",.source="logos",.character="title",.joints=joints,.joint_count=5,
        .first=918,.last=951,.rate=36,.origin=&origin,.delay=&delay,.enabled=&enabled,.before_source="logos",.before=918,
        .camera=-1,.skeletal=true,.preserve_root=true};
    NwCutPlayback service = {0};
    nw_cutplay_init(&service,(NwCutPlaybackHost){.context=&f,.scene=scene,.current=current,
        .multiply=nw_mul,.inverse=nw_affine_inverse});
    volatile float tick_rate = 60;
    CHECK(nw_cutplay_play(&service,&letters,0));
    for (int ticks = 0; ticks <= 120; ticks++) {
        float now = (float)ticks/tick_rate;
        if (ticks == 20) CHECK(nw_cutplay_play(&service,&view,now));
        CHECK(nw_cutplay_update(&service,now));
        CHECK(pose_matches(&service,&f,now,origin,delay));
        struct numtx_s actual;
        CHECK(nw_cutplay_camera(&service,&actual) == (ticks >= 20));
        if (ticks >= 20) {
            float frame = 500.0f+(now-20.0f/tick_rate)*36.0f;
            instNuGCutCamSysUpdate__retail(&f.scene,frame);
            CHECK(!memcmp(&actual,&cutscenecammtx,sizeof(actual)));
        }
    }
    struct numtx_s sample;
    nw_cutplay_clear(&service); CHECK(!nw_cutplay_camera(&service,&sample) && service.clip_count == 0);
    CHECK(nw_cutplay_play(&service,&letters,0) && nw_cutplay_update(&service,.5f));
    enabled = 0; CHECK(pose_matches(&service,&f,2,origin,delay)); enabled = 1;
    f.current = true;
    struct numtx_s base[256], result[256];
    NuHGobjEvalAnim2__retail(f.model,f.character->joint_anim,918,0,NULL,base); memcpy(result,base,sizeof(base));
    CHECK(nw_cutplay_apply(&service,f.model,918,result) && !memcmp(base,result,f.model->num_joints*sizeof(*base)));
    camera.count = 1; CHECK(!nw_cutplay_camera_sample(&f.scene,0,500,&sample)); camera.count = 0;
    CHECK(!nw_cutplay_camera_sample(&f.scene,-2,500,&sample));
    CHECK(!nw_cutplay_camera_sample(&f.scene,0,f.scene.def->duration+1,&sample));
    nw_cutplay_destroy(&service);
    free(cams); nw_shim_file_init(NULL); nw_vfs_shutdown(&vfs);
    puts("cutplay: real CUT/GHG poses and camera passed"); return 0;
}
