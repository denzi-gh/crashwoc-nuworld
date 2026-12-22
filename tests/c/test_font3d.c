#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "data/image.h"
#include "gfx/interp.h"
#include "gfx/packet.h"
#include "gfx/rndr.h"
#include "game/creature.h"
#include "game/font3d.h"
#include "game/game.h"
#include "game/gametypes.h"
#include "gameplay/gameplay.h"
#include "gameplay/holiday.h"
#include "gameplay/menupaint.h"
#include "gameplay/nativemenu.h"
#include "port/rev.h"
#include "nu3d/nucamera.h"
#include "nu3d/nugobj.h"
#include "nu3d/nugscn.h"
#include "nu3d/nuhgobj.h"
#include "nu3d/numtl.h"
#include "nu3d/nurndr.h"
#include "nu3d/nustream.h"
#include "nu3d/nutex.h"
#include "nu3d/nuvport.h"
#include "nucore/nufile.h"
#include "numath/numtx.h"
#include "numath/nutrig.h"
#include "port/font3d.h"
#include "port/game.h"
#include "port/text3d.h"
#include "shim/shim.h"
#include "vfs/extract.h"
#include "vfs/vfs.h"

#include "gsc_builder.h"
#include "menus/buttons.h"
#include "menus/menu.h"
#include "menus/paint.h"
#include "menus/rowtext.h"

extern int no_default_font, PS2_REZ_W, PS2_REZ_H, PS2_VCNTR_X, PS2_VCNTR_Y;
extern int nugscn_mtlupdate_enabled;
extern struct numtx_s numtx_identity;
extern struct font3dtab_s Font3DTab[];
extern struct objtab_s ObjTab[201];
extern struct game_s Game;
extern struct cursor_s Cursor;
extern s32 qseed, pause_rndr_on, pause_rt;
s32 RemapAccentedCharacter(char *c);
int NuRndrSetAmbientLight(struct nucolour3_s *colour);
extern struct font3djchar_s Font3DAccentTab[];
extern signed char Font3DRemap[];
extern struct numtl_s *Font3DMtlTab[5][2];
extern struct nugscn_s *font3d_scene;
extern struct numtl_s **nurndr_forced_mtl_table;
extern float FONT3DSIZE, FONT3DYMUL, PANEL3DMULX, PANEL3DMULY;
extern float font3d_xleft, font3d_xright;
extern struct powerdata_s PData[6];
extern struct nucamera_s *pNuCam;

/* Declared by no header. */
void NuRndrInitWorld(void);
void NuRndrEndScene(void);
void NuCameraSet(struct nucamera_s *cam);
void InitFont3D(struct nugscn_s *gscn);
void Text3D(char *txt, float x, float y, float z, float scalex, float scaley, float scalez, int align, int colour);
void NewLanguage(int lang);

static int failures;
static char scene_buffer[1 << 20];

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

static void render_init(void)
{
    PS2_REZ_W = 640;
    PS2_REZ_H = 512;
    PS2_VCNTR_X = 0x800;
    PS2_VCNTR_Y = 0x800;
    no_default_font = 1;
    NuTexInit();
    NuMtlInit();
    NuTrigInit();
    NuRndrInitEx(0x10000);
    nugscn_mtlupdate_enabled = 1;
}

static void camera_init(void)
{
    memset(&numtx_identity, 0, sizeof(numtx_identity));
    numtx_identity._00 = numtx_identity._11 = numtx_identity._22 = numtx_identity._33 = 1.0f;
    NuVpInit();
    struct nucamera_s *cam = NuCameraCreate();
    cam->mtx = numtx_identity;
    cam->mtx._32 = -20.0f;
    NuCameraSet(cam);
    pNuCam = cam;
}

static void letter_keys(const struct numtl_s *face, uint32_t left, uint32_t right, uint64_t key[2])
{
    if (left) {
        nw_font3d_identity(left);
    }
    Text3D("A", -0.02f, 0.0f, 5.0f, 1.0f, 1.0f, 1.0f, 0, 0);
    if (right) {
        nw_font3d_identity(right);
    }
    Text3D("A", 0.02f, 0.0f, 5.0f, 1.0f, 1.0f, 1.0f, 0, 0);
    NuRndrEndScene();
    NwPacket *p = nw_rndr_packet();
    nw_interp_publish(p);
    key[0] = key[1] = 0;
    for (uint32_t i = 0; i < p->ncmds; i++) {
        if (p->cmds[i].material == face) {
            key[p->cmds[i].local[12] > 0.0f] = p->cmds[i].key;
        }
    }
    CHECK(key[0] && key[1] && key[0] != key[1]);
    NuRndrSwapStreamBuffers();
}

static void test_identity(const struct numtl_s *face)
{
    uint64_t was[2], now[2];
    letter_keys(face, 11, 12, was);
    letter_keys(face, 12, 11, now);
    CHECK(now[0] == was[1] && now[1] == was[0]);
    letter_keys(face, 0, 0, was);
    letter_keys(face, 0, 0, now);
    CHECK(now[0] == was[0] && now[1] == was[1]);
    letter_keys(face, 11, 0, now);
    CHECK(now[0] != was[0] && now[1] == was[1]);
    letter_keys(face, 0, 0, now);
    CHECK(now[1] == was[1]);
}

static void test_measure(void)
{
    static const char *const texts[] = { "A", "AA", "A#cA", "qx", "A:A.", "" };
    for (size_t i = 0; i < SDL_arraysize(texts); i++) {
        Text3D((char *)texts[i], 0.0f, 0.0f, 5.0f, 0.7f, 1.0f, 1.0f, 2, 0);
        CHECK(SDL_fabsf(nw_font3d_measure(texts[i], 0.7f) - (font3d_xright - font3d_xleft)) < 1e-6f);
    }
    CHECK(nw_font3d_measure(NULL, 1.0f) == 0.0f);
    NuRndrEndScene();
    NuRndrSwapStreamBuffers();
}

static void test_tones(const struct numtl_s *outline)
{
    static const int tones[] = { 0, NW_FONT3D_GREY, NW_FONT3D_INK, NW_FONT3D_BLUE, NW_FONT3D_DIM };
    const struct numtl_s *face[SDL_arraysize(tones)] = { NULL };
    for (size_t t = 0; t < SDL_arraysize(tones); t++) {
        Text3D("A", 0.0f, 0.0f, 5.0f, 1.0f, 1.0f, 1.0f, 0, tones[t]);
        NuRndrEndScene();
        const NwPacket *p = nw_rndr_packet();
        for (uint32_t i = 0; i < p->ncmds; i++) {
            if (p->cmds[i].material != outline) {
                face[t] = p->cmds[i].material;
            }
        }
        CHECK(face[t]);
        for (size_t k = 0; k < t; k++) {
            CHECK(face[t] != face[k]);
        }
        NuRndrSwapStreamBuffers();
    }
}

static void painted(NwPaint *paint, bool over, NwTone tone)
{
    paint->over = over;
    nw_paint_rect(paint, over ? NW_LAYER_BACK : NW_LAYER_ON, over, 100.0f, 200.0f, 300.0f, 80.0f, 0xFFFFFFFFu);
    nw_paint_text(paint, 2u + over, tone, NW_ALIGN_LEFT, 90.0f, 500.0f, 300.0f, 900.0f, "A", true);
    nw_menupaint(paint, 0, 1.0f, 1.0f);
    NuRndrEndScene();
}

static void test_over(void)
{
    static NwPaint paint;
    float plate[2] = { 0 }, letter[2] = { 0 }, x[2][2] = { { 0 } };
    int front = 0;
    nw_paint_begin(&paint, 1280.0f, nw_menupaint_letters);
    nw_paint_rect(&paint, NW_LAYER_ON, 0, 100.0f, 200.0f, 300.0f, 80.0f, 0xFFFFFFFFu);
    nw_paint_text(&paint, 2, NW_TONE_TITLE, NW_ALIGN_LEFT, 90.0f, 500.0f, 300.0f, 900.0f, "A", true);
    painted(&paint, true, NW_TONE_TITLE);
    const NwPacket *p = nw_rndr_packet();
    for (uint32_t i = 0; i < p->ncmds; i++) {
        const NwCmd *c = &p->cmds[i];
        bool rect = c->op == NW_CMD_VERTS;
        CHECK(!front || c->local[14] < 0.95f);
        front |= c->local[14] < 0.95f;
        (rect ? plate : letter)[front] = c->local[14];
        x[rect][front] = c->local[12] / c->local[14];
    }
    CHECK(plate[0] > letter[0] && letter[0] > plate[1] && plate[1] > letter[1] && letter[1] > 0.75f);
    CHECK(SDL_fabsf(x[0][0] - x[0][1]) < 1e-5f && SDL_fabsf(x[1][0] - x[1][1]) < 1e-5f && x[0][0] != 0.0f);
    NuRndrSwapStreamBuffers();
}

static int letters(float x[256])
{
    int n = 0;
    nw_native_draw(0);
    NuRndrEndScene();
    const NwPacket *p = nw_rndr_packet();
    for (uint32_t i = 0; i < p->ncmds && n < 256; i++) {
        if (p->cmds[i].op != NW_CMD_RECT && p->cmds[i].op != NW_CMD_VERTS) {
            x[n++] = p->cmds[i].local[12];
        }
    }
    NuRndrSwapStreamBuffers();
    return n;
}

static void open_native(int language)
{
    Cursor.menu = 0;
    nw_native_proc(&Cursor, NULL);
    Game.language = (u8)language;
    CHECK(nw_native_open(NW_SCREEN_OPTIONS, 0));
}

static void test_language(void)
{
    static float x[3][256];
    nw_profile.native_menus = true;
    open_native(0);
    const int english = letters(x[0]);
    NewLanguage(2);
    const int live = letters(x[1]);
    open_native(2);
    CHECK(english > 0 && live > 0 && letters(x[2]) == live && memcmp(x[1], x[2], sizeof(x[1])) == 0);
    CHECK(live != english || memcmp(x[0], x[1], sizeof(x[0])) != 0);
    Cursor.menu = -1;
    nw_native_proc(&Cursor, NULL);
    NewLanguage(0);
    nw_profile.native_menus = false;
}

static int third(const NwPacket *p, int at, uint32_t c[24])
{
    int n = 0;
    for (uint32_t i = 0; i < p->ncmds; i++) {
        const NwCmd *d = &p->cmds[i];
        float x = d->local[12];
        if (d->op != NW_CMD_RECT && d->op != NW_CMD_VERTS && n < 24 && at == (x < -1e-4f ? 0 : x > 1e-4f ? 2 : 1)) {
            c[n++] = i;
        }
    }
    return n;
}

static uint32_t find_cmd(const NwPacket *p, int op, int zmode)
{
    uint32_t at = UINT32_MAX;
    for (uint32_t i = 0; i < p->ncmds; i++) {
        if (p->cmds[i].op == op && p->cmds[i].material && p->cmds[i].material->attrib.zmode == (unsigned)zmode) {
            CHECK(at == UINT32_MAX);
            at = i;
        }
    }
    return at;
}

static bool behind(const NwPacket *p, const uint32_t *c, int n, int i)
{
    int before = 0, all = 0;
    for (int k = 0; k < n; k++) {
        bool same = p->cmds[c[k]].material == p->cmds[c[i]].material;
        all += same;
        before += same && k < i;
    }
    return before < all / 2;
}

static bool turned_to(const NwCmd *c, float scale, const struct numtx_s *m)
{
    return SDL_fabsf(c->local[0] - scale * m->_00) < 1e-6f && SDL_fabsf(c->local[2] - scale * m->_02) < 1e-6f;
}

static void test_models(struct nugscn_s *sc)
{
    static const struct {
        int model, glow;
    } models[] = { { NW_MODEL_CRYSTAL, 0x84 },         { NW_MODEL_GEM_RED, 0x8A },
                   { NW_MODEL_GEM_YELLOW, 0x8D },      { NW_MODEL_RELIC_SAPPHIRE, 0x87 },
                   { NW_MODEL_RELIC_PLATINUM, 0x85 },  { NW_MODEL_OBJECT + 4, -1 },
                   { NW_MODEL_WUMPA, -1 } };
    static NwPaint paint;
    static struct objtab_s objects[SDL_arraysize(ObjTab)];
    struct nugobj_s *gobjs[1] = { sc->gobjs[sc->specials[0].instance->objid] };
    struct NULAYERDATA_s layer = { .gobjs = gobjs };
    struct NUJOINTDATA_s joint = { .parent_ix = (char)0xFF };
    struct NUHGOBJ_s h = { .joints = &joint, .T = &numtx_identity, .INV_WT = &numtx_identity, .layers = &layer,
                           .bbox_min = { -1.0f, -1.0f, -1.0f }, .bbox_max = { 1.0f, 1.0f, 1.0f }, .num_joints = 1,
                           .num_layers = 1 };
    const struct numtl_s *shade[SDL_arraysize(models)] = { NULL };
    struct nucolour3_s level = { 0.25f, 0.5f, 0.75f };
    struct nutex_s frame = { 0xB, 256, 256, 0, NULL, NULL };
    struct game_s game = Game;
    const s32 seed = qseed;
    memcpy(objects, ObjTab, sizeof(objects));
    for (size_t i = 0; i < SDL_arraysize(ObjTab); i++) {
        ObjTab[i].obj.scene = sc;
        ObjTab[i].obj.special = &sc->specials[0];
    }
    pause_rt = NuTexCreate(&frame);
    const uint32_t quarter = NW_HZ(100, 120) / 4;
    int draws = 0;
    for (size_t k = 0; k < SDL_arraysize(models) * 2; k++) {
        const int model = models[k / 2].model, parts = models[k / 2].glow >= 0 ? 2 : 1;
        pause_rndr_on = k & 1;
        if (model < NW_MODEL_OBJECT) {
            CRemap[model] = 5;
            CModel[5].obj = &h;
        }
        float still[16] = { 0 };
        for (uint32_t t = 0; t <= quarter * 4; t += quarter) {
            struct nuvec_s one = { 1.0f, 1.0f, 1.0f };
            struct numtx_s want;
            uint32_t c[24];
            NuMtxSetScale(&want, &one);
            NuMtxRotateY(&want, (u16)(0u - 0x4000u * (t / quarter)));
            nw_paint_begin(&paint, 1280.0f, nw_menupaint_letters);
            for (int i = 0; i < 3; i++) {
                float x = 340.0f + 200.0f * (float)i;
                nw_paint_model(&paint, (uint32_t)i, model, x, 260.0f, 200.0f, i != 1);
            }
            nw_paint_rect(&paint, NW_LAYER_PLATE, 9, 300.0f, 200.0f, 700.0f, 300.0f, 0xFFFFFFFFu);
            NuRndrSetAmbientLight(&level);
            nw_menupaint(&paint, t, 1.0f, 1.0f);
            NuRndrEndScene();
            const NwPacket *p = nw_rndr_packet();
            const uint32_t plate = find_cmd(p, NW_CMD_VERTS, 1);
            const uint32_t sheen = find_cmd(p, NW_CMD_RECT, 3), picture = find_cmd(p, NW_CMD_RECT, 1);
            CHECK(plate != UINT32_MAX);
            if (pause_rndr_on) {
                CHECK(sheen < picture && picture < plate);
                CHECK(picture < p->ncmds && p->cmds[picture].material->tid == pause_rt);
            } else {
                CHECK(sheen == UINT32_MAX && picture == UINT32_MAX);
            }
            int missing = third(p, 1, c);
            CHECK(missing > 0 && missing <= 8);
            for (int i = 0; i < missing; i++) {
                const NwCmd *d = &p->cmds[c[i]];
                shade[k / 2] = shade[k / 2] ? shade[k / 2] : d->material;
                CHECK(d->material == shade[k / 2] && c[i] > plate);
                CHECK(d->light != NW_LIGHT_NONE && p->lights[d->light].ambient[0] == 0.7f);
                if (still[0] == 0.0f) {
                    memcpy(still, d->local, sizeof(still));
                }
                CHECK(still[2] == 0.0f && memcmp(still, d->local, sizeof(still)) == 0);
            }
            for (int side = 0; side < 3; side += 2) {
                int won = third(p, side, c), first = 0, lit = 0;
                while (first < won && c[first] < plate) {
                    first++;
                }
                draws = draws ? draws : won / parts;
                CHECK(draws >= missing && first == (pause_rndr_on ? draws * parts : 0));
                CHECK(won == draws * (pause_rndr_on && parts == 2 ? 3 : parts));
                for (int i = 0; i < won; i++) {
                    const NwCmd *d = &p->cmds[c[i]];
                    CHECK(d->material != shade[k / 2]);
                    if (pause_rndr_on && i >= first) {
                        CHECK(d->local[14] > still[14] && d->local[2] == 0.0f);
                        CHECK(SDL_fabsf(d->local[0] / d->local[14] - still[0] / still[14]) < 1e-6f);
                        continue;
                    }
                    CHECK(!pause_rndr_on || (c[i] > sheen && c[i] < picture));
                    CHECK(d->local[14] == still[14]);
                    if (parts == 2 && behind(p, c, pause_rndr_on ? first : won, i)) {
                        CHECK(turned_to(d, still[0], &numtx_identity));
                        continue;
                    }
                    CHECK(turned_to(d, still[0], &want));
                    if (d->light != NW_LIGHT_NONE) {
                        lit++;
                        CHECK(p->lights[d->light].ambient[0] == 0.7f);
                    }
                }
                CHECK(lit > 0);
            }
            const NwLights after = nw_rndr_lights(&(NwLights){ 0 });
            CHECK(memcmp(after.ambient, &level, sizeof(level)) == 0);
            NuRndrSwapStreamBuffers();
        }
        for (size_t j = 0; j < k / 2; j++) {
            CHECK(shade[j] != shade[k / 2] || (models[j].glow < 0 && models[k / 2].glow < 0));
        }
    }
    CHECK(qseed == seed && memcmp(&Game, &game, sizeof(game)) == 0);
    pause_rndr_on = pause_rt = 0;
    memcpy(ObjTab, objects, sizeof(objects));
    CModel[5].obj = NULL;
}

static const struct numtl_s *face_of(NwTone tone, const struct numtl_s *outline)
{
    static NwPaint paint;
    const struct numtl_s *face = NULL;
    nw_paint_begin(&paint, 1280.0f, nw_menupaint_letters);
    painted(&paint, false, tone);
    const NwPacket *p = nw_rndr_packet();
    for (uint32_t i = 0; i < p->ncmds; i++) {
        if (p->cmds[i].op != NW_CMD_VERTS && p->cmds[i].material != outline) {
            face = p->cmds[i].material;
        }
    }
    NuRndrSwapStreamBuffers();
    return face;
}

static void test_holiday(struct numtl_s *font, const struct numtl_s *outline)
{
    static uint8_t bits[16 * 16 / 2];
    uint8_t pal[16][4];
    memset(pal, 0x80, sizeof(pal));
    struct nutex_s tex = { 4, 16, 16, 1, bits, (int *)pal };
    int was = font->tid;
    font->tid = NuTexCreate(&tex);
    CHECK(face_of(NW_TONE_TITLE, outline) == font && face_of(NW_TONE_SELECTED, outline) == font);
    CHECK(nw_holiday_force("christmas"));
    nw_holiday_level();
    nw_profile_apply(&(NwProfile){ .holiday = true });
    CHECK(nw_holiday_menu_theme() != NULL);
    const struct numtl_s *selected = face_of(NW_TONE_SELECTED, outline);
    CHECK(selected && selected != font);
    CHECK(face_of(NW_TONE_TITLE, outline) == font);
    CHECK(nw_holiday_force("off"));
    nw_holiday_level();
    nw_profile_apply(&(NwProfile){ 0 });
    font->tid = was;
}

static bool drawable(const char *text)
{
    char glyphs[256];
    bool all = nw_text3d_encode(text, glyphs, sizeof(glyphs));
    for (const char *g = glyphs; all && *g; g++) {
        char letter = *g;
        RemapAccentedCharacter(&letter);
        bool has = letter == ' ';
        for (int i = 0; Font3DTab[i].ascii && !has; i++) {
            has = Font3DTab[i].ascii == letter && strcmp(Font3DTab[i].name, "exclamation") != 0;
        }
        all = has;
    }
    return all;
}

static void check_drawable(const char *text)
{
    if (!drawable(text)) {
        fprintf(stderr, "\"%s\" has a letter the font lacks\n", text);
        failures++;
    }
}

static NwMenuOut page_key(NwMenu *m, const NwMenuIn *in, uint16_t bits)
{
    NwMenuOut out, idle;
    nw_menu_step(m, in, bits, bits, &out);
    nw_menu_step(m, in, 0, 0, &idle);
    return out;
}

static void page_texts(const NwMenuIn *in)
{
    static NwPaint paint;
    NwMenu m;
    nw_menu_open(&m, in, NW_SCREEN_BUTTONS, 0);
    for (int i = 0; i < NW_CONTROL_TARGETS * 2 + 4; i++) {
        nw_menu_draw(&m, in, &paint);
        for (int k = 0; k < paint.n; k++) {
            if (paint.item[k].kind == NW_PAINT_TEXT && !paint.item[k].raw) {
                check_drawable(paint.item[k].text);
            }
        }
        page_key(&m, in, i == NW_CONTROL_TARGETS + 1 ? NW_PAD_R1 : NW_PAD_DOWN);
    }
}

static float by_length(const char *text, bool raw)
{
    (void)raw;
    return (float)strlen(text);
}

static void test_page_letters(void)
{
    static NwMenuView view;
    static NwGameWords words;
    for (size_t i = 0; i < sizeof(words) / sizeof(char *); i++) {
        ((const char **)&words)[i] = "A";
    }
    NwMenuIn in = { .width = 1280.0f, .view = &view, .game = &words, .measure = by_length };
    nw_settings_defaults(&view.s);
    for (in.language = 0; in.language < NW_WORD_LANGUAGES; in.language++) {
        for (int w = 0; w < NW_WORD_COUNT; w++) {
            check_drawable(nw_word((NwWord)w, in.language));
        }
        for (int row = 0; row < NW_ROW_COUNT; row++) {
            const NwRowText label = nw_row_label(nw_row(row), &in);
            if (nw_row(row)->tab != NW_TAB_NONE && !label.raw) {
                check_drawable(label.text);
            }
        }
        for (int style = 0; style <= NW_PROMPT_STYLES; style++) {
            view.f.pad_style = (NwPromptStyle)style;
            view.f.has_pad = style & 1;
            page_texts(&in);
            for (int source = 1; source < NW_CONTROL_TRIGGER + SDL_GAMEPAD_AXIS_COUNT; source++) {
                char name[64];
                nw_buttons_name(&in, false, (uint16_t)source, name, sizeof(name));
                check_drawable(name);
            }
        }
    }
    in.language = 0;
    for (Uint32 c = 0x20; c < 0x2100; c++) {
        char letter[8] = { 0 }, name[64], number[64];
        SDL_UCS4ToUTF8(c, letter);
        view.f.key[0].source = 100;
        SDL_strlcpy(view.f.key[0].name, letter, sizeof(view.f.key[0].name));
        nw_buttons_name(&in, true, 100, name, sizeof(name));
        SDL_snprintf(number, sizeof(number), nw_word(NW_WORD_KEY, 0), 100);
        if ((strcmp(name, number) != 0) != drawable(letter) || !drawable(name)) {
            fprintf(stderr, "U+%04X is drawn as \"%s\"\n", (unsigned)c, name);
            failures++;
        }
    }
}

static void test_synthetic(const char *scratch)
{
    char *root = NULL, *disc = NULL, *path = NULL;
    GscBuild b;
    GscScene s;
    NwVfs vfs;
    SDL_asprintf(&root, "%sfont3d/", scratch);
    SDL_asprintf(&disc, "%s" NW_DISC_DIR "/", root);
    SDL_RemovePath(root);
    CHECK(SDL_CreateDirectory(disc));
    SDL_asprintf(&path, "%s" NW_DISC_STAMP, disc);
    CHECK(SDL_SaveFile(path, "", 0));
    SDL_free(path);
    gsc_build_scene(&b, &s);
    SDL_asprintf(&path, "%sTEST.GSC", disc);
    CHECK(SDL_SaveFile(path, b.buf, b.len));
    SDL_free(path);
    gsc_free(&b);
    CHECK(nw_vfs_init(&vfs, root));
    nw_shim_file_init(&vfs);
    NuFileInitEx(1, 1);
    render_init();
    camera_init();

    char *buf = scene_buffer;
    NuRndrInitWorld();
    struct nugscn_s *sc = NuGScnRead(&buf, scene_buffer + sizeof(scene_buffer), "test.gsc");
    CHECK(sc != NULL);
    if (!sc) {
        return;
    }
    sc->mtls[0]->special_id = 1;
    sc->mtls[1]->special_id = 3;
    Font3DTab[0] = (struct font3dtab_s){ 'A', { NULL, NULL }, "special" };
    Font3DTab[1].ascii = 0;
    for (int i = 0; i < 7; i++) {
        Font3DAccentTab[i].name = "none";
    }
    InitFont3D(sc);
    CHECK(Font3DRemap['A'] == 0 && Font3DRemap['B'] == -1 && Font3DTab[0].obj.special == &sc->specials[0]);
    CHECK(Font3DMtlTab[0][1] == sc->mtls[0] && Font3DMtlTab[2][1] == sc->mtls[1] && !Font3DMtlTab[1][1]);

    font3d_scene = sc;
    FONT3DSIZE = 0.07f;
    FONT3DYMUL = 2.0f;
    PANEL3DMULX = 2.0f;
    PANEL3DMULY = 3.0f;
    /* Two letters 0.1 apart, centred on x 0; #c switches to colour 2 for the second. */
    Text3D("A#cA", 0.0f, 1.0f, 5.0f, 1.0f, 1.0f, 1.0f, 0, 0);
    CHECK(nurndr_forced_mtl_table == NULL);
    NuRndrEndScene();
    const NwPacket *p = nw_rndr_packet();
    unsigned first = 0, second = 0, other = 0;
    for (uint32_t i = 0; i < p->ncmds; i++) {
        const NwCmd *c = &p->cmds[i];
        bool placed = SDL_fabsf(c->local[13] - 3.0f) < 1e-6f && c->local[14] == 5.0f &&
                      SDL_fabsf(c->local[0] - 0.07f) < 1e-6f && SDL_fabsf(c->local[10] - 0.28f) < 1e-6f;
        if (placed && SDL_fabsf(c->local[12] + 0.1f) < 1e-6f) {
            first++;
            CHECK(c->material == sc->mtls[0] || c->material == sc->mtls[2]);
        } else if (placed && SDL_fabsf(c->local[12] - 0.1f) < 1e-6f) {
            second++;
            CHECK(c->material == sc->mtls[1] || c->material == sc->mtls[2]);
        } else {
            other++;
        }
    }
    CHECK(first == 3 && second == 2 && other == 0);
    NuRndrSwapStreamBuffers();
    test_identity(sc->mtls[0]);
    test_tones(sc->mtls[2]);
    test_over();
    test_language();
    test_models(sc);
    test_holiday(sc->mtls[0], sc->mtls[2]);

    /* L1 (q) handed as two letters, cross (x) as an icon in two cells: four from the left, the icon a VERTS record. */
    NwPrompts prompts;
    nw_prompts_retail(&prompts);
    strcpy(prompts.glyph[4].text, "AA");
    strcpy(prompts.glyph[0].icon, "xbox_button_color_a");
    nw_font3d_prompts(&prompts);
    Text3D("qx", 0.0f, 1.0f, 5.0f, 1.0f, 1.0f, 1.0f, 2, 0);
    CHECK(SDL_fabsf(font3d_xleft) < 1e-6f && SDL_fabsf(font3d_xright - 0.4f) < 1e-6f);
    NuRndrEndScene();
    p = nw_rndr_packet();
    unsigned letters[2] = { 0, 0 }, icons = 0;
    other = 0;
    for (uint32_t i = 0; i < p->ncmds; i++) {
        const NwCmd *c = &p->cmds[i];
        if (c->op == NW_CMD_VERTS && SDL_fabsf(c->local[12] - 0.6f) < 1e-6f && c->material && c->material->tid) {
            icons++;
        } else if (c->op != NW_CMD_VERTS && SDL_fabsf(c->local[12] - 0.1f) < 1e-6f) {
            letters[0]++;
        } else if (c->op != NW_CMD_VERTS && SDL_fabsf(c->local[12] - 0.3f) < 1e-6f) {
            letters[1]++;
        } else {
            other++;
        }
    }
    CHECK(letters[0] == 3 && letters[1] == 3 && icons == 1 && other == 0);
    NuRndrSwapStreamBuffers();
    test_measure();
    nw_prompts_retail(&prompts);
    nw_font3d_prompts(&prompts);

    for (int lang = 0; lang < 6; lang++) {
        NewLanguage(lang);
        const struct { int power; char code; } shoulders[3] = { { 0, 'u' }, { 3, 'q' }, { 4, 'v' } };
        for (int k = 0; k < 3; k++) {
            int codes = 0;
            for (int line = 0; line < 7; line++) {
                const char *s = PData[shoulders[k].power].text[line];
                CHECK(!strstr(s, "L1") && !strstr(s, "L2") && !strstr(s, "R2"));
                codes += strchr(s, shoulders[k].code) != NULL;
            }
            CHECK(codes == 1);
        }
    }
    NewLanguage(0);

    nw_shim_file_init(NULL);
    nw_vfs_shutdown(&vfs);
    SDL_RemovePath(root);
    SDL_free(disc);
    SDL_free(root);
}

static NwVfs retail_vfs;
static unsigned retail_glyphs, retail_found, retail_accents, retail_colours, retail_draws, retail_places;
static int retail_bad;

static int retail_main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    NuFileInitEx(1, 1);
    render_init();
    camera_init();
    char *buf = scene_buffer;
    NuRndrInitWorld();
    struct nugscn_s *sc = NuGScnRead(&buf, scene_buffer + sizeof(scene_buffer), "stuff\\font.gsc");
    if (!sc) {
        fprintf(stderr, "retail: stuff\\font.gsc does not load\n");
        retail_bad++;
        return 0;
    }
    InitFont3D(sc);
    for (int i = 0; Font3DTab[i].ascii != 0; i++) {
        retail_glyphs++;
        retail_found += Font3DTab[i].obj.special != NULL;
        /* font.gsc has no "exclamation": '!' draws nothing on retail either. */
        if (!Font3DTab[i].obj.special && strcmp(Font3DTab[i].name, "exclamation") != 0) {
            fprintf(stderr, "retail: glyph %s is not in font.gsc\n", Font3DTab[i].name);
            retail_bad++;
        }
        if (Font3DTab[i].obj.special && Font3DRemap[Font3DTab[i].ascii] != i) {
            fprintf(stderr, "retail: glyph %s does not remap to its entry\n", Font3DTab[i].name);
            retail_bad++;
        }
    }
    for (int i = 0; i < 7; i++) {
        retail_accents += Font3DAccentTab[i].obj.special != NULL;
    }
    for (int i = 0; i < 5; i++) {
        retail_colours += Font3DMtlTab[i][1] != NULL;
    }
    /* Retail's '.'-style entries below the table: 0xFE and 0xF8 as signed chars. */
    if (Font3DRemap[-2] != 42 || Font3DRemap[-8] != 43 || strcmp(Font3DTab[42].name, "fullstop") != 0 ||
        strcmp(Font3DTab[43].name, "third") != 0) {
        fprintf(stderr, "retail: the 0xFE / 0xF8 glyphs do not read back\n");
        retail_bad++;
    }

    font3d_scene = sc;
    PANEL3DMULX = 1.0f;
    PANEL3DMULY = 1.0f;
    Text3D("NEW GAME", 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0, 2);
    NuRndrEndScene();
    const NwPacket *p = nw_rndr_packet();
    float x[16];
    for (uint32_t i = 0; i < p->ncmds; i++) {
        unsigned k = 0;
        while (k < retail_places && x[k] != p->cmds[i].local[12]) {
            k++;
        }
        if (k == retail_places && retail_places < SDL_arraysize(x)) {
            x[retail_places++] = p->cmds[i].local[12];
        }
    }
    retail_draws = p->ncmds;
    NuRndrSwapStreamBuffers();

    /* The fallback must share the question mark's dot width, baseline, colours and depth. */
    const struct nugobj_s *question = sc->gobjs[Font3DTab[Font3DRemap['?']].obj.special->instance->objid];
    float height = question->max.y - question->min.y;
    float cut = question->min.y + height * 0.30f;
    float left = 1, right = -1;
    for (const struct nugeom_s *g = question->geom; g; g = g->next) {
        const NwGpuMesh *gpu = g->dmastream;
        for (uint32_t j = 0; j < gpu->mesh.nverts; j++) {
            const NwVifVertex *v = &gpu->mesh.verts[j];
            if (v->pos[1] < cut) {
                left = SDL_min(left, v->pos[0]);
                right = SDL_max(right, v->pos[0]);
            }
        }
    }
    bool marks = nw_font3d_subtitle_punctuation(true);
    const char *punctuation[] = { "!", "\xad" };
    PANEL3DMULX = 640.0f / 1200.0f;
    PANEL3DMULY = 448.0f / 1200.0f;
    for (int colour = 0; colour < 5; colour++) {
        for (int i = 0; i < 2; i++) {
            Text3D((char *)punctuation[i], 0, 0, 1, 1, 1, 1, 0, colour);
            NuRndrEndScene();
            p = nw_rndr_packet();
            CHECK(p->ncmds > 0);
            float low[2] = { 1, 1 }, high[2] = { -1, -1 };
            float xlow = 1, xhigh = -1;
            float front_low = 1, front_high = -1, uv_bottom = 0, uv_top = 4096;
            for (uint32_t j = 0; j < p->ncmds; j++) {
                const NwCmd *cmd = &p->cmds[j];
                CHECK(cmd->op == NW_CMD_VERTS);
                CHECK(cmd->material == question->geom->mtl || cmd->material == Font3DMtlTab[colour][1]);
                for (uint32_t k = 0; k < cmd->count; k++) {
                    const NwVuSpriteVertex *v = &p->verts[cmd->first + k];
                    float py = i ? question->min.y + question->max.y - v->pos[1] : v->pos[1];
                    float px = i ? left + right - v->pos[0] : v->pos[0];
                    int stem = py > cut;
                    low[stem] = SDL_min(low[stem], py);
                    high[stem] = SDL_max(high[stem], py);
                    xlow = SDL_min(xlow, v->pos[0]);
                    xhigh = SDL_max(xhigh, v->pos[0]);
                    if (cmd->material == Font3DMtlTab[colour][1]) {
                        if (v->pos[1] < front_low) {
                            front_low = v->pos[1];
                            uv_bottom = v->tex[1];
                        }
                        if (v->pos[1] > front_high) {
                            front_high = v->pos[1];
                            uv_top = v->tex[1];
                        }
                    }
                    bool native = false;
                    for (const struct nugeom_s *g = question->geom; g; g = g->next) {
                        const NwGpuMesh *gpu = g->dmastream;
                        for (uint32_t n = 0; n < gpu->mesh.nverts; n++) {
                            const NwVifVertex *src = &gpu->mesh.verts[n];
                            if (src->pos[1] < cut && SDL_fabsf(src->pos[0] - px) < 0.00001f && src->pos[2] == v->pos[2] &&
                                memcmp(src->col, v->col, sizeof(v->col)) == 0) native = true;
                        }
                    }
                    CHECK(native);
                }
            }
            CHECK(SDL_fabsf(xlow - left) < 0.0001f && SDL_fabsf(xhigh - right) < 0.0001f);
            CHECK(SDL_fabsf(low[0] - question->min.y) < 0.0001f);
            CHECK(SDL_fabsf(high[1] - question->max.y) < 0.0001f);
            CHECK(low[1] > high[0]);
            CHECK(uv_top <= 64 && uv_bottom >= 4000); /* Full light-to-dark font texture, also for ¡. */
            NuRndrSwapStreamBuffers();
        }
    }

    CHECK(nw_font3d_subtitle_punctuation(marks));

    return 0;
}

static int test_retail(void)
{
    const char *dir = getenv("NUWORLD_TEST_DATA");
    if (!dir) {
        printf("NUWORLD_TEST_DATA is not set: skipped\n");
        return 77;
    }
    char path[1024], err[512];
    size_t size = 0;
    NwImageStats stats;
    SDL_snprintf(path, sizeof(path), "%s/SLES_503.86", dir);
    void *elf = SDL_LoadFile(path, &size);
    if (!elf || !nw_vfs_mount(&retail_vfs, NW_VFS_DISC, dir)) {
        fprintf(stderr, "NUWORLD_TEST_DATA: %s\n", SDL_GetError());
        return 1;
    }
    nw_shim_file_init(&retail_vfs);
    nw_newlib_init();
    bool loaded = nw_image_load(&nw_image_tables, elf, size, &stats, err, sizeof(err));
    SDL_free(elf);
    if (!loaded) {
        fprintf(stderr, "data image: %s\n", err);
        return 1;
    }
    CHECK(nw_game_init(NW_CLOCK_REALTIME, 50));
    CHECK(nw_game_start(retail_main, 0, NULL));
    NwGameState state;
    while ((state = nw_game_state()) == NW_GAME_RUNNING) {
        SDL_Delay(10);
    }
    if (state == NW_GAME_FATAL) {
        fprintf(stderr, "retail: %s\n", nw_game_error());
    }
    printf("font.gsc: %u of %u glyphs, %u accents, %u colours; NEW GAME: %u draws at %u places\n", retail_found,
           retail_glyphs, retail_accents, retail_colours, retail_draws, retail_places);
    CHECK(state == NW_GAME_RETURNED && retail_bad == 0);
    CHECK(retail_glyphs == 59 && retail_found == 58 && retail_accents == 7 && retail_colours == 5);
    CHECK(retail_draws == 14 && retail_places == 7);
    return failures ? 1 : 0;
}

int main(int argc, char *argv[])
{
    nw_rev = 0;
    if (argc > 1 && strcmp(argv[1], "retail") == 0) {
        return test_retail();
    }
    if (argc != 2) {
        fprintf(stderr, "usage: test_font3d <scratch dir> | retail\n");
        return 2;
    }
    char *scratch = NULL;
    SDL_asprintf(&scratch, "%s/", argv[1]);
    SDL_CreateDirectory(scratch);
    test_page_letters();
    test_synthetic(scratch);
    SDL_free(scratch);
    printf("%s\n", failures ? "FAILED" : "font3d: all checks passed");
    return failures ? 1 : 0;
}
