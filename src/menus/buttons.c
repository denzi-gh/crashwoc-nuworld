#include "menus/buttons.h"

#include <SDL3/SDL.h>

#include "menus/list.h"
#include "menus/question.h"

enum { NW_B_PAD, NW_B_KEYS, NW_B_TABS };

#define NW_B_ROW(target) ((target) * 2 + 1)
#define NW_B_DEFAULTS (NW_CONTROL_TARGETS * 2)

typedef struct NwButtonsState {
    NwListState list;
} NwButtonsState;

static const struct {
    int target;
    NwWord word;
} nw_buttons_sections[] = {
    { NW_CONTROL_CROSS, NW_WORD_COUNT },
    { NW_CONTROL_UP, NW_WORD_D_PAD },
    { NW_CONTROL_STICKS, NW_WORD_LEFT_STICK },
    { NW_CONTROL_STICKS + 4, NW_WORD_RIGHT_STICK },
};

_Static_assert(NW_WORD_TRIANGLE == NW_WORD_CROSS + 3, "the faces' words by target");
_Static_assert(NW_WORD_RIGHT == NW_WORD_UP + 3, "the directions' words by target");

static const char *const nw_buttons_styles[NW_PROMPT_STYLES][SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER + 1] = {
    [NW_PROMPTS_XBOX] = { "A", "B", "X", "Y", "VIEW", "GUIDE", "MENU", "LS", "RS", "LB", "RB" },
    [NW_PROMPTS_PLAYSTATION] = { NULL, NULL, NULL, NULL, "SELECT", "PS", "START", "L3", "R3", "L1", "R1" },
    [NW_PROMPTS_NINTENDO] = { "B", "A", "Y", "X", "MINUS", "HOME", "PLUS", "L STICK", "R STICK", "L", "R" },
    [NW_PROMPTS_DECK] = { "A", "B", "X", "Y", "VIEW", "STEAM", "MENU", "L3", "R3", "L1", "R1" },
};
static const char *const nw_buttons_triggers[NW_PROMPT_STYLES][2] = {
    [NW_PROMPTS_XBOX] = { "LT", "RT" },
    [NW_PROMPTS_PLAYSTATION] = { "L2", "R2" },
    [NW_PROMPTS_NINTENDO] = { "ZL", "ZR" },
    [NW_PROMPTS_DECK] = { "L2", "R2" },
};
static const char *const nw_buttons_paddles[2][4] = { { "P1", "P3", "P2", "P4" }, { "R4", "L4", "R5", "L5" } };

static void nw_buttons_pad_name(const NwMenuIn *in, uint16_t source, char *buf, size_t size)
{
    NwPromptStyle style = in->view->f.pad_style;
    const int button = source - 1, trigger = source - NW_CONTROL_TRIGGER - SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
    if (style <= NW_PROMPTS_AUTO || style >= NW_PROMPTS_KEYBOARD) {
        style = NW_PROMPTS_XBOX;
    }
    if (trigger == 0 || trigger == 1) {
        SDL_strlcpy(buf, nw_buttons_triggers[style][trigger], size);
    } else if (button >= 0 && button <= SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) {
        const char *name = nw_buttons_styles[style][button];
        SDL_strlcpy(buf, name ? name : nw_word((NwWord)(NW_WORD_CROSS + button), in->language), size);
    } else if (button >= SDL_GAMEPAD_BUTTON_DPAD_UP && button <= SDL_GAMEPAD_BUTTON_DPAD_RIGHT) {
        SDL_snprintf(buf, size, "%s %s", nw_word(NW_WORD_D_PAD, in->language),
                     nw_word((NwWord)(NW_WORD_UP + button - SDL_GAMEPAD_BUTTON_DPAD_UP), in->language));
    } else if (button >= SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1 && button <= SDL_GAMEPAD_BUTTON_LEFT_PADDLE2) {
        SDL_strlcpy(buf, nw_buttons_paddles[style == NW_PROMPTS_DECK][button - SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1],
                    size);
    } else if (button == SDL_GAMEPAD_BUTTON_TOUCHPAD) {
        SDL_strlcpy(buf, "TOUCHPAD", size);
    } else {
        SDL_snprintf(buf, size, nw_word(NW_WORD_BUTTON, in->language), source);
    }
}

static bool nw_buttons_letter(Uint32 c)
{
    const char *have = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 %/?:.-+_<>(),='ÀÁÂÃÄÇÈÉÊËÌÍÎÏÑÒÓÔÕÖÙÚÛÜßº";
    while (*have) {
        if (SDL_StepUTF8(&have, NULL) == c) {
            return true;
        }
    }
    return false;
}

static bool nw_buttons_capitals(const char *name, char *buf, size_t size)
{
    size_t n = 0;
    while (*name) {
        char letter[4];
        Uint32 c = SDL_StepUTF8(&name, NULL);
        if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7)) {
            c -= 0x20;
        }
        const size_t more = (size_t)(SDL_UCS4ToUTF8(c, letter) - letter);
        if (!nw_buttons_letter(c) || n + more >= size) {
            return false;
        }
        SDL_memcpy(buf + n, letter, more);
        n += more;
    }
    buf[n] = '\0';
    return n != 0;
}

void nw_buttons_name(const NwMenuIn *in, bool keys, uint16_t source, char *buf, size_t size)
{
    if (!keys) {
        nw_buttons_pad_name(in, source, buf, size);
        return;
    }
    const NwKeyName *key = in->view->f.key;
    for (size_t i = 0; i < SDL_arraysize(in->view->f.key); i++) {
        if (key[i].source == source && nw_buttons_capitals(key[i].name, buf, size)) {
            return;
        }
    }
    SDL_snprintf(buf, size, nw_word(NW_WORD_KEY, in->language), source);
}

static const uint16_t *nw_buttons_binds(const NwMenuIn *in, int tab, int target)
{
    const NwControls *c = &in->view->s.controls;
    return tab == NW_B_KEYS ? c->keys[target] : c->pad[target];
}

static NwLineKind nw_buttons_kind(int tab, int line)
{
    const int target = line / 2;
    if (line == NW_B_DEFAULTS) {
        return NW_LINE_ROW;
    }
    if (target >= (tab == NW_B_KEYS ? NW_CONTROL_TARGETS : NW_CONTROL_BUTTONS)) {
        return NW_LINE_NONE;
    }
    if (line == NW_B_ROW(target)) {
        return NW_LINE_ROW;
    }
    for (size_t i = 0; i < SDL_arraysize(nw_buttons_sections); i++) {
        if (nw_buttons_sections[i].target == target) {
            return NW_LINE_SECTION;
        }
    }
    return NW_LINE_NONE;
}

static const char *nw_buttons_tab(int tab, int language)
{
    return tab == NW_B_KEYS ? nw_value_word(NW_VALUE_KEYBOARD, language) : nw_label_word(NW_ROW_GAMEPAD, language);
}

static const char *nw_buttons_label(int target, int language)
{
    static const char *const fixed[] = { "L1", "R1", "L2", "R2", "L3", "R3", "SELECT", "START" };
    if (target > NW_CONTROL_TRIANGLE && target < NW_CONTROL_UP) {
        return fixed[target - NW_CONTROL_TRIANGLE - 1];
    }
    return nw_word((NwWord)(target < NW_CONTROL_UP ? NW_WORD_CROSS + target
                                                   : NW_WORD_UP + (target - NW_CONTROL_UP) % 4), language);
}

static const char *nw_buttons_section(int target, int language)
{
    for (size_t i = 1; i < SDL_arraysize(nw_buttons_sections); i++) {
        if (nw_buttons_sections[i].target == target) {
            return nw_word(nw_buttons_sections[i].word, language);
        }
    }
    return nw_label_word(NW_ROW_BUTTONS_SECTION, language);
}

static void nw_buttons_item(const NwMenuIn *in, int tab, int line, NwListItem *item)
{
    const int target = line / 2;
    item->id = (uint32_t)(line | tab << 8);
    item->value.text = "";
    if (line == NW_B_DEFAULTS) {
        item->label.text = nw_word(NW_WORD_DEFAULTS, in->language);
        return;
    }
    if (line != NW_B_ROW(target)) {
        item->label.text = nw_buttons_section(target, in->language);
        return;
    }
    item->label.text = nw_buttons_label(target, in->language);
    if (in->view->f.listening == nw_bind_value((NwBind){ NW_BIND_LISTEN, tab == NW_B_KEYS, target })) {
        item->value.text = "...";
        item->value_tone = NW_TONE_SELECTED;
        return;
    }
    const uint16_t *binds = nw_buttons_binds(in, tab, target);
    for (int i = 0; i < NW_CONTROL_BINDS && binds[i]; i++) {
        char name[48];
        nw_buttons_name(in, tab == NW_B_KEYS, binds[i], name, sizeof(name));
        SDL_strlcat(item->text, i ? " / " : "", sizeof(item->text));
        SDL_strlcat(item->text, name, sizeof(item->text));
    }
    item->value.text = item->text[0] ? item->text : "-";
    item->cut = true;
}

static const NwList nw_buttons_list = {
    NW_SCREEN_BUTTONS, NW_B_TABS, NW_B_DEFAULTS + 1, nw_buttons_kind, nw_buttons_tab, nw_buttons_item,
};

static void nw_buttons_open(void *st, const NwMenuIn *in, int arg)
{
    (void)in;
    (void)arg;
    nw_list_tab(&nw_buttons_list, &((NwButtonsState *)st)->list, NW_B_PAD);
}

static void nw_buttons_set(const NwListState *s, NwBindWhat what, NwMenuOut *out)
{
    out->act = NW_ACT_SET;
    out->row = NW_ROW_BUTTONS;
    out->value = nw_bind_value((NwBind){ what, s->tab == NW_B_KEYS, what == NW_BIND_DEFAULTS ? 0 : s->row / 2 });
}

static void nw_buttons_back(void *st, const NwMenuIn *in, int from, int result, NwMenuOut *out)
{
    (void)in;
    if (from == NW_SCREEN_QUESTION && result) {
        nw_buttons_set(&((NwButtonsState *)st)->list, NW_BIND_DEFAULTS, out);
    }
}

static void nw_buttons_step(void *st, const NwMenuIn *in, uint32_t key, NwMenuOut *out)
{
    NwListState *s = &((NwButtonsState *)st)->list;
    if (nw_list_key(&nw_buttons_list, s, key)) {
        out->sound = NW_SOUND_MOVE;
    } else if (key == NW_KEY_OK && s->row == NW_B_DEFAULTS) {
        out->push = NW_SCREEN_QUESTION;
        out->push_arg = NW_ASK_DEFAULTS;
        out->sound = NW_SOUND_OK;
    } else if (key == NW_KEY_OK) {
        nw_buttons_set(s, NW_BIND_LISTEN, out);
        out->sound = NW_SOUND_OK;
    } else if (key == NW_KEY_EXTRA && s->row != NW_B_DEFAULTS && nw_buttons_binds(in, s->tab, s->row / 2)[0]) {
        NwControls c = in->view->s.controls;
        nw_buttons_set(s, NW_BIND_CLEAR, out);
        out->sound = nw_controls_change(&c, s->tab == NW_B_KEYS, s->row / 2, 0) ? NW_SOUND_MOVE : NW_SOUND_NONE;
    } else if (key == NW_KEY_BACK) {
        out->pop = true;
        out->sound = NW_SOUND_BACK;
    }
}

static void nw_buttons_note(NwListCard *c, NwWord word, NwTone tone, int language)
{
    nw_list_card_text(c, NW_L_NOTE, word, tone, nw_word(word, language));
}

static void nw_buttons_card(NwPaint *p, const NwMenuIn *in, const NwListState *s)
{
    const NwMenuFacts *f = &in->view->f;
    NwBind b;
    NwListCard c = nw_list_card(&nw_buttons_list, p);
    if (nw_bind_of(f->listening, &b)) {
        nw_buttons_note(&c, b.keys ? NW_WORD_PRESS_KEY : NW_WORD_PRESS_BUTTON, NW_TONE_LABEL, in->language);
        c.y += NW_CARD_GAP;
        nw_buttons_note(&c, NW_WORD_CANCELS, NW_TONE_WHITE, in->language);
    } else if (f->refused) {
        nw_buttons_note(&c, NW_WORD_NEEDED, NW_TONE_LABEL, in->language);
    } else if (s->tab == NW_B_PAD && !f->has_pad) {
        nw_buttons_note(&c, NW_WORD_NO_PAD, NW_TONE_LABEL, in->language);
    } else if (s->row == NW_B_DEFAULTS) {
        nw_list_card_name(&c, NW_WORD_DEFAULTS, (NwRowText){ nw_word(NW_WORD_DEFAULTS, in->language), false });
        nw_buttons_note(&c, NW_WORD_DEFAULTS_HELP, NW_TONE_WHITE, in->language);
    } else {
        return;
    }
    nw_list_card_end(&c);
}

static void nw_buttons_draw(const void *st, const NwMenuIn *in, NwPaint *p)
{
    const NwListState *s = &((const NwButtonsState *)st)->list;
    NwBind b;
    nw_list_draw(&nw_buttons_list, s, in, nw_row_label(nw_row(NW_ROW_BUTTONS), in), p);
    nw_buttons_card(p, in, s);
    if (nw_bind_of(in->view->f.listening, &b)) {
        return;
    }
    const bool row = s->row != NW_B_DEFAULTS;
    NwBarItem bar[] = { { "x", nw_word(row ? NW_WORD_CHANGE : NW_WORD_SELECT, in->language) },
                        { "s", nw_word(NW_WORD_EMPTY, in->language) },
                        { "t", nw_word(NW_WORD_BACK, in->language) } };
    if (!row) {
        bar[1] = bar[2];
    }
    nw_paint_bar(p, bar, row ? 3 : 2);
}

const NwScreen nw_screen_buttons = {
    sizeof(NwButtonsState), nw_buttons_open, nw_buttons_back, nw_buttons_step, nw_buttons_draw, false,
};
