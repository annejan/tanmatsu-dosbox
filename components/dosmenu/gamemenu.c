// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#include "gamemenu.h"

#include <stdio.h>
#include <string.h>

#define APP_NAME "DOSBox"

enum {
    ROW_BACK,
    ROW_OPTIONS,
    ROW_OTHER,
    ROW_LEAVE
};
enum {
    OPT_VOLUME,
    OPT_DOSBOX_MENU,
    OPT_KEYS
};
enum {
    GO_ON,
    CLOSED,
    DOSBOX_MENU
};

#define MAX_ROWS 4
typedef struct {
    tpk_row_t rows[MAX_ROWS];
    int       ids[MAX_ROWS];
    int       count;
} page_t;

static const gamemenu_host_t* shown;           // the host of the menu that shows now
static char                   volume_text[8];  // the Volume row's value: the volume keys change it while the page stands

static tpk_row_t* add(page_t* p, int id, const char* label) {
    tpk_row_t* row = &p->rows[p->count];
    memset(row, 0, sizeof(*row));
    row->label         = label;
    p->ids[p->count++] = id;
    return row;
}

static const char* title_of(const gamemenu_host_t* h) {
    return h->game != NULL ? h->game : APP_NAME;
}

// ---- The menu -----------------------------------------------------------------

static void menu_page(page_t* p) {
    p->count = 0;
    add(p, ROW_BACK, "Back to the game");
    add(p, ROW_OPTIONS, "Options");
    add(p, ROW_OTHER, "Other game");
    add(p, ROW_LEAVE, "Leave");
}

static void change_volume(const gamemenu_host_t* h, int step) {
    snprintf(volume_text, sizeof(volume_text), "%d", h->volume(step));
}

void gamemenu_volume_key(int step) {
    if (shown != NULL) {
        change_volume(shown, step);
    }
}

static int options(const gamemenu_host_t* h, int* row) {
    for (;;) {
        page_t p = {0};
        change_volume(h, 0);
        tpk_row_t* volume = add(&p, OPT_VOLUME, "Volume");
        volume->value     = volume_text;
        volume->change    = true;
        if (h->dosbox_menu) {
            add(&p, OPT_DOSBOX_MENU, "DOSBox menu")->help =
                "DOSBox Pure's own: keyboard on the screen, pad buttons, restart";
        }
        add(&p, OPT_KEYS, "Keys");
        const tpk_did_t did = tpk_menu_list("Options", p.rows, p.count, row);
        if (did == TPK_CLOSE) return CLOSED;
        if (did == TPK_BACK) return GO_ON;
        switch (p.ids[*row]) {
            case OPT_VOLUME:
                // Enter on a value is the next one
                change_volume(h, did == TPK_LEFT ? -1 : 1);
                break;
            case OPT_DOSBOX_MENU:
                if (did == TPK_CHOOSE) return DOSBOX_MENU;
                break;
            case OPT_KEYS:
                if (did == TPK_CHOOSE && tpk_menu_keys() == TPK_CLOSE) return CLOSED;
                break;
        }
    }
}

gamemenu_did_t gamemenu_run(const gamemenu_host_t* h) {
    int row = 0, option = 0;
    shown   = h;
    gamemenu_did_t result;
    for (;;) {
        page_t p;
        menu_page(&p);
        const tpk_did_t did = tpk_menu_list(title_of(h), p.rows, p.count, &row);
        if (did == TPK_BACK || did == TPK_CLOSE) {
            result = GAMEMENU_BACK;
            break;
        }
        if (did != TPK_CHOOSE) {
            continue;
        }
        if (p.ids[row] == ROW_BACK) {
            result = GAMEMENU_BACK;
            break;
        }
        if (p.ids[row] == ROW_OTHER) {
            result = GAMEMENU_OTHER;
            break;
        }
        if (p.ids[row] == ROW_LEAVE) {
            result = GAMEMENU_LEAVE;
            break;
        }
        const int went = options(h, &option);
        if (went == CLOSED) {
            result = GAMEMENU_BACK;
            break;
        }
        if (went == DOSBOX_MENU) {
            result = GAMEMENU_DOSBOX_MENU;
            break;
        }
    }
    shown = NULL;
    return result;
}

void gamemenu_show(const gamemenu_host_t* h) {
    page_t p;
    menu_page(&p);
    tpk_menu_list_show(title_of(h), p.rows, p.count, 0);
}

// ---- The list of games ----------------------------------------------------------

static const char LIST_TITLE[] = "Games";

static void list_rows(const gamelist_entry_t* entries, int count, tpk_row_t* rows, bool more) {
    memset(rows, 0, (size_t)count * sizeof(rows[0]));
    for (int i = 0; i < count; i++) {
        rows[i].label = entries[i].name;
        if (entries[i].unpack) {
            rows[i].value = "new PC";
            rows[i].help  = "The FreeDOS PC (tiny386): the first start unpacks 32 MB to the card";
        } else if (entries[i].pc) {
            rows[i].value = "PC";
        }
    }
    rows[0].value = "no game";
    rows[0].quiet = true;
    // Only a row that needs explaining has a text of its own
    const bool games = count > 1 && !(count == 2 && entries[1].unpack);
    if (!games) {
        rows[0].help = "No games yet: a folder or a .zip for each game, in /dosbox on the card";
    } else if (more) {
        rows[0].help = "More games on the card than this list holds: 256";
    }
}

bool gamemenu_list(const gamelist_entry_t* entries, int count, tpk_row_t* rows, int* chosen, bool more) {
    list_rows(entries, count, rows, more);
    for (;;) {
        const tpk_did_t did = tpk_menu_list(LIST_TITLE, rows, count, chosen);
        if (did == TPK_CHOOSE) {
            return true;
        }
        if (did == TPK_BACK || did == TPK_CLOSE) {
            return false;  // no game runs: the power button leaves, as Esc does
        }
    }
}

void gamemenu_list_show(const gamelist_entry_t* entries, int count, tpk_row_t* rows, int chosen) {
    list_rows(entries, count, rows, false);
    tpk_menu_list_show(LIST_TITLE, rows, count, chosen);
}

void gamemenu_busy(const char* title, const char* line) {
    tpk_menu_note(line, false);
    tpk_menu_list_show(title, NULL, 0, -1);
    tpk_menu_note(NULL, false);
}

void gamemenu_error(const char* head, const char* text) {
    tpk_menu_ask(APP_NAME, head, text, NULL);
}

// ---- The keys -----------------------------------------------------------------

static const tpk_key_row_t keys_dosbox[] = {
    {"This menu", "Power", "Home, or Select with Start"},
    {"This menu, by mouse", "Wheel click", ""},
    {"DOSBox menu", "Fn+Esc", "Left stick click"},
    {"F7 to F12", "Fn+F1 to Fn+F6", ""},
    {"PgUp PgDn Home End", "Fn+arrow keys", ""},
    {"Del, Ins", "Fn+Backspace, Fn+Tab", ""},
    {"Caps Lock, Pause", "Fn+right Shift, Fn+P", ""},
    {"Pad buttons", "", "Set in the DOSBox menu"},
    {"Volume", "Volume keys", "In Options"},
};

static const tpk_key_row_t keys_tiny386[] = {
    {"This menu", "Power", "Home, or Select with Start"},
    {"This menu, by mouse", "Wheel click", ""},
    {"F7 to F12", "Fn+F1 to Fn+F6", ""},
    {"PgUp PgDn Home End", "Fn+arrow keys", ""},
    {"Del, Ins", "Fn+Backspace, Fn+Tab", ""},
    {"Arrow keys", "", "D-pad"},
    {"Ctrl  Space  Alt", "", "Bottom, right, left button"},
    {"Right Shift  Tab  Y", "", "Top button, L1, R1"},
    {"Enter  Esc", "", "Start, Select"},
    {"Volume", "Volume keys", "In Options"},
};

void gamemenu_keys(bool tiny386, const tpk_key_row_t** rows, int* count) {
    *rows  = tiny386 ? keys_tiny386 : keys_dosbox;
    *count = (int)(tiny386 ? sizeof(keys_tiny386) / sizeof(keys_tiny386[0]) : sizeof(keys_dosbox) / sizeof(keys_dosbox[0]));
}
