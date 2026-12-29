// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The app's menu (components/dosmenu: gamemenu.c, gamelist.c) on the PC,
// through the badge's own input structures: the port kit's scripted badge
// (tpk_menu/test/script.h) plays every page three times, by the keys only,
// by a gamepad only and by a mouse only, and each must do the same things.
// After tanmatsu-snes hosttest/menutest.c.
//   menutest <scratch folder> [folder for pictures]
// The games on the made-up card are empty files with made-up names.
#include <sys/stat.h>
#include <unistd.h>
#include "gamelist.h"
#include "gamemenu.h"
#include "script.h"
#include "tpk_menu_draw.h"

static int failed, checks;
#define CHECK(what)                                                           \
    do {                                                                      \
        checks++;                                                             \
        if (!(what)) {                                                        \
            printf("FAILED %s, line %d: %s\n", script_test, __LINE__, #what); \
            failed++;                                                         \
        }                                                                     \
    } while (0)

// ---- The app's side ------------------------------------------------------------

static char did_log[600];
static int  volume_now;

static int app_volume(int step) {
    if (step != 0) {
        const size_t n = strlen(did_log);
        snprintf(did_log + n, sizeof(did_log) - n, "volume %+d; ", step);
    }
    volume_now += step * 10;
    volume_now  = volume_now < 0 ? 0 : volume_now > 100 ? 100 : volume_now;
    return volume_now;
}

// The badge's volume keys, as pages.c does it
static void volume_key(int step) {
    app_volume(step);
    gamemenu_volume_key(0);
}

static gamemenu_host_t host = {
    .volume = app_volume,
};

static tpk_menu_config_t config = {
    .machine = "DOSBox",
    .picture = script_picture,
    .show    = script_show,
    .volume  = volume_key,
    // (no accent and no mark, as the app: the common blue)
};

// ---- The card ------------------------------------------------------------------

static const char* scratch;    // where the made-up cards are
static char        card[200];  // the folder that stands for /sd/dosbox

// What the list must show, after the DOS prompt, by name without regard to
// capitals; then what it must leave out.
static const char* const games[]     = {"alley.EXE", "Keen4", "pc", "Wolf3D.zip", "zork.bat"};
static const char* const not_games[] = {"notes.txt", "._Wolf3D.zip", "log.txt"};
#define GAMES ((int)(sizeof(games) / sizeof(games[0])))
#define KEEN  2  // rows of the list
#define PC    3

static void touch(const char* folder, const char* name) {
    char path[600];
    snprintf(path, sizeof(path), "%s/%s", folder, name);
    fclose(fopen(path, "w"));
}

static void make_card(const char* name, bool with_games) {
    char path[600];
    snprintf(card, sizeof(card), "%s/%s", scratch, name);
    snprintf(path, sizeof(path), "rm -rf '%s'", card);
    if (system(path) != 0) exit(1);
    mkdir(card, 0777);
    if (!with_games) {
        return;
    }
    static const char* const folders[] = {"Keen4", "pc", ".saves", ".system"};
    for (size_t i = 0; i < sizeof(folders) / sizeof(folders[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", card, folders[i]);
        mkdir(path, 0777);
    }
    touch(card, "pc/" GAMELIST_PC_INI);  // a PC for tiny386
    touch(card, "Keen4/KEEN4E.EXE");
    touch(card, "alley.EXE");
    touch(card, "Wolf3D.zip");
    touch(card, "zork.bat");
    for (size_t i = 0; i < sizeof(not_games) / sizeof(not_games[0]); i++) {
        touch(card, not_games[i]);
    }
}

// ---- The same things by each device ----------------------------------------------

typedef enum {
    BY_KEYS,
    BY_PAD,
    BY_MOUSE
} by_t;
static const char* const by_name[] = {"keys", "pad", "mouse"};
static by_t              by;
static tpk_page_t        now;  // the page the player is on, as far as the place of its rows goes: for the mouse
static tpk_row_t         now_rows[GAMELIST_MAX];
static int               now_row;  // the chosen row, for the keys and the pad

// The player is on a page with `count` rows, of which those in `values` (a
// bit each) have a value to change; `row`: the row that is chosen.
static void on(int count, unsigned values, int row) {
    memset(now_rows, 0, sizeof(now_rows));
    for (int i = 0; i < count; i++) {
        now_rows[i].label = "";
        if (i < 32 && (values >> i & 1)) {
            now_rows[i].value  = "";
            now_rows[i].change = true;
        }
    }
    now     = (tpk_page_t){.rows = now_rows, .count = count};
    now_row = row;
}
static void on_menu(void) {
    on(4, 0, 0);
}
static void on_options(void) {
    on(host.dosbox_menu ? 3 : 2, 0x01, 0);
}

// Moves the pointer onto a part of a row
static void mouse_row(int row, tpk_part_t part) {
    for (int y = 0; y < TPK_MENU_H; y += 2) {
        for (int x = 30; x < TPK_MENU_W - 30; x += 6) {
            tpk_part_t got;
            if (tpk_menu_row_at(&now, x, y, &got) == row && got == part) {
                mouse_to(x + 2, y + 6);
                return;
            }
        }
    }
    printf("FAILED %s: row %d is not on the page\n", script_test, row);
    exit(1);
}

// Goes to a row of the page, from the row the player is on
static void go(int row) {
    if (by == BY_MOUSE) mouse_row(row, TPK_PART_ROW);
    for (; now_row < row; now_row++) {
        if (by == BY_KEYS) key(BSP_INPUT_NAVIGATION_KEY_DOWN);
        if (by == BY_PAD) pad("d");
    }
    for (; now_row > row; now_row--) {
        if (by == BY_KEYS) key(BSP_INPUT_NAVIGATION_KEY_UP);
        if (by == BY_PAD) pad("u");
    }
    now_row = row;
}
static void choose(void) {
    if (by == BY_KEYS) key(BSP_INPUT_NAVIGATION_KEY_RETURN);
    if (by == BY_PAD) pad("a");  // the bottom button
    if (by == BY_MOUSE) {
        mouse_row(now_row, TPK_PART_ROW);  // not on its value: a click there changes it
        click(1);
    }
}
static void back(void) {
    if (by == BY_KEYS) key(BSP_INPUT_NAVIGATION_KEY_ESC);
    if (by == BY_PAD) pad("b");  // the right button
    if (by == BY_MOUSE) click(2);
}
// Back to the game from any page: the power button, the pad's Home. A mouse
// has no such button: it goes back a page, `pages` times.
static void close_menu(int pages) {
    if (by == BY_KEYS) power();
    if (by == BY_PAD) pad("h");
    for (int i = 0; by == BY_MOUSE && i < pages; i++) click(2);
}
// Left or right on the row the player is on
static void change(int step) {
    if (by == BY_KEYS) key(step < 0 ? BSP_INPUT_NAVIGATION_KEY_LEFT : BSP_INPUT_NAVIGATION_KEY_RIGHT);
    if (by == BY_PAD) pad(step < 0 ? "l" : "r");
    if (by == BY_MOUSE) {
        mouse_row(now_row, step < 0 ? TPK_PART_LESS : TPK_PART_MORE);
        click(1);
    }
}
static void shot_by(const char* name) {
    char full[48];
    snprintf(full, sizeof(full), "%s-%s", name, by_name[by]);
    shot(full);
}

static void expect(const char* log) {
    checks++;
    if (strcmp(did_log, log) != 0) {
        printf("FAILED %s:\n  did:    %s\n  expect: %s\n", script_test, did_log, log);
        failed++;
    }
}

// A new test. `waits`: the menu waits for the player in it.
static void begin_any(const char* test, bool tiny386, bool waits) {
    // (two names: script_begin() still says the name of the test before)
    static char names[2][80];
    static int  which;
    char*       name = names[which ^= 1];
    snprintf(name, sizeof(names[0]), "%s by %s%s", test, by_name[by], tiny386 ? " (tiny386)" : "");
    gamemenu_keys(tiny386, &config.keys, &config.key_count);
    tpk_menu_init(&config);  // no list stands anywhere
    script_begin(name);
    if (waits) {
        wait_ms(30);  // the menu opens: the player needs a moment
    }
    tpk_menu_device(by == BY_KEYS ? TPK_KEYS : by == BY_PAD ? TPK_PAD : TPK_MOUSE);
    did_log[0] = '\0';
    volume_now = 50;
}

// A game runs and the menu opens
static void begin(const char* test, bool tiny386) {
    begin_any(test, tiny386, true);
    host.game        = tiny386 ? "freedos" : "Wolf3D.zip";
    host.dosbox_menu = !tiny386;
    on_menu();
}

static void game_menu(bool tiny386) {
    const char* const tag = tiny386 ? "-tiny386" : "";
    char              name[48];

    // Back to the game: the first row is chosen
    begin("back to the game", tiny386);
    if (by == BY_MOUSE) go(0);
    snprintf(name, sizeof(name), "menu%s", tag);
    shot_by(name);
    choose();
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    expect("");

    // The power button, the pad's Home and the right mouse button close it
    begin("closes", tiny386);
    close_menu(1);
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    // ... and so does the way back
    begin("back closes", tiny386);
    back();
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);

    // Options: the volume down, up twice, and once more with the row itself
    begin("volume", tiny386);
    go(1);
    choose();
    on_options();
    if (by == BY_MOUSE) go(0);
    change(-1);
    change(1);
    change(1);
    choose();
    snprintf(name, sizeof(name), "options%s", tag);
    shot_by(name);
    back();
    back();
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    expect("volume -1; volume +1; volume +1; volume +1; ");
    CHECK(volume_now == 70);

    // The volume stops at its ends
    begin("volume ends", tiny386);
    volume_now = 90;
    go(1);
    choose();
    on_options();
    if (by == BY_MOUSE) go(0);
    change(1);
    change(1);
    close_menu(2);
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    CHECK(volume_now == 100);

    if (tiny386) {
        // No DOSBox Pure, so no row for its menu: the second row is Keys
        begin("keys", tiny386);
        go(1);
        choose();
        on_options();
        go(1);
        choose();
        shot_by("keys-tiny386");
        back();
        back();
        back();
        CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    } else {
        // DOSBox Pure's own menu: the app's closes, and says so
        begin("DOSBox menu", tiny386);
        go(1);
        choose();
        on_options();
        go(1);
        choose();
        CHECK(gamemenu_run(&host) == GAMEMENU_DOSBOX_MENU);

        begin("keys", tiny386);
        go(1);
        choose();
        on_options();
        go(2);
        choose();
        shot_by("keys");
        back();
        // From a page below the menu: the power button and Home close all
        close_menu(2);
        CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    }

    begin("other game", tiny386);
    go(2);
    choose();
    CHECK(gamemenu_run(&host) == GAMEMENU_OTHER);

    begin("leave", tiny386);
    go(3);
    choose();
    CHECK(gamemenu_run(&host) == GAMEMENU_LEAVE);
    expect("");

    if (by == BY_KEYS) {
        // The badge's volume keys work in the menu, and the row shows it
        begin("volume keys", tiny386);
        key(BSP_INPUT_NAVIGATION_KEY_VOLUME_UP);
        key(BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN);
        key(BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN);
        go(1);
        choose();
        key(BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN);
        snprintf(name, sizeof(name), "options-volume-key%s", tag);
        shot(name);
        key(BSP_INPUT_NAVIGATION_KEY_ESC);
        key(BSP_INPUT_NAVIGATION_KEY_ESC);
        CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
        expect("volume +1; volume -1; volume -1; volume -1; ");
        CHECK(volume_now == 30);

        // F1: the keys, from the menu itself
        begin("F1", tiny386);
        key(BSP_INPUT_NAVIGATION_KEY_F1);
        key(BSP_INPUT_NAVIGATION_KEY_ESC);
        key(BSP_INPUT_NAVIGATION_KEY_ESC);
        CHECK(gamemenu_run(&host) == GAMEMENU_BACK);

        // Fn+Esc closes the menu from any page, as the power button does
        begin("Fn+Esc", tiny386);
        go(1);
        choose();
        fn_esc();
        CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    }
}

// ---- The list of games -----------------------------------------------------------

static gamelist_entry_t entries[GAMELIST_MAX];
static tpk_row_t        rows[GAMELIST_MAX];
static int              count;
static bool             more;

// The app starts: the list shows, with `row` chosen
static void begin_list(const char* test, int row) {
    begin_any(test, false, true);
    // The places of the rows, for the mouse: the first page of the list
    memset(now_rows, 0, sizeof(now_rows));
    for (int i = 0; i < count; i++) {
        now_rows[i].label = "";
    }
    now     = (tpk_page_t){.rows = now_rows, .count = count};
    now_row = row;
}

static unsigned long marks[8];
static void          at_mark(int number) {
    marks[number] = tpk_menu_pixels;
}

static void the_list(void) {
    int chosen;

    // What is on the card: the DOS prompt, then the games by name
    make_card("games", true);
    count = gamelist_find(entries, card, 256, NULL, &more);
    CHECK(count == GAMES + 1 && !more);
    CHECK(strcmp(entries[0].name, "DOS prompt") == 0 && !entries[0].folder && !entries[0].pc);
    for (int i = 0; i < GAMES && i + 1 < count; i++) {
        CHECK(strcmp(entries[i + 1].name, games[i]) == 0);
    }
    CHECK(entries[KEEN].folder && !entries[KEEN].pc);
    CHECK(entries[PC].folder && entries[PC].pc && !entries[PC].unpack);
    CHECK(!entries[4].folder);

    begin_list("a game", 0);
    go(KEEN);
    shot_by("list");
    choose();
    chosen = 0;
    CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen == KEEN);

    // The game of last time is chosen already
    begin_list("the last game", 4);
    if (by == BY_MOUSE) go(4);
    choose();
    chosen = 4;
    CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen == 4);

    // The DOS prompt
    begin_list("the DOS prompt", 4);
    go(0);
    choose();
    chosen = 4;
    CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen == 0);

    // Back, and the power button or Home: to the launcher
    begin_list("back leaves", 0);
    back();
    chosen = 0;
    CHECK(!gamemenu_list(entries, count, rows, &chosen, more));
    begin_list("power leaves", 0);
    close_menu(1);
    CHECK(!gamemenu_list(entries, count, rows, &chosen, more));

    if (by == BY_KEYS) {
        // A letter jumps to the next name that starts with it
        begin_list("a letter", 0);
        letter('w');
        key(BSP_INPUT_NAVIGATION_KEY_RETURN);
        chosen = 0;
        CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen == 4);
    }

    // The FreeDOS PC that is not unpacked yet: second, and it says so
    count = gamelist_find(entries, card, 256, "freedos", &more);
    CHECK(count == GAMES + 2 && entries[1].unpack && entries[1].pc && strcmp(entries[1].name, "freedos") == 0);
    CHECK(strcmp(entries[2].name, games[0]) == 0);
    begin_list("the new PC", 0);
    go(1);
    shot_by("list-new-pc");
    choose();
    chosen = 0;
    CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen == 1);

    // A path that is too long for DOSBox is not offered
    count = gamelist_find(entries, card, strlen(card) + 6, NULL, &more);
    CHECK(count == 2 && strcmp(entries[1].name, "pc") == 0);

    // A card without games, and one without the folder: the DOS prompt only
    make_card("none", false);
    count = gamelist_find(entries, card, 256, NULL, &more);
    CHECK(count == 1 && !more);
    begin_list("no games", 0);
    shot_by("list-empty");
    choose();
    chosen = 0;
    CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen == 0);
    strcat(card, "/nowhere");
    CHECK(gamelist_find(entries, card, 256, NULL, &more) == 1);
    card[strlen(card) - strlen("/nowhere")] = '\0';
}

// A long folder: 300 games. The list holds 256 of them and says so.
static void long_list(void) {
    int  chosen;
    char name[32];
    make_card("long", false);
    for (int i = 0; i < 300; i++) {
        snprintf(name, sizeof(name), "Game %03d.zip", i);
        touch(card, name);
    }
    count = gamelist_find(entries, card, 256, NULL, &more);
    CHECK(count == GAMELIST_GAMES + 1 && more);
    for (int i = 2; i < count; i++) {
        if (strcasecmp(entries[i - 1].name, entries[i].name) > 0) {
            CHECK(!"sorted by name");
            break;
        }
    }
    memset(now_rows, 0, sizeof(now_rows));
    now           = (tpk_page_t){.rows = now_rows, .count = count};
    const int fit = tpk_menu_rows_fit(&now);
    CHECK(fit >= 6 && fit < count);
    const int last = count - 1;

    if (by == BY_KEYS) {
        // A step down draws the rows that change, not the page (once both
        // of the test's pictures hold the page); a page turn draws the rows
        begin_list("a long list", 0);
        script_mark = at_mark;
        shot_by("long-top");
        key(BSP_INPUT_NAVIGATION_KEY_DOWN);
        key(BSP_INPUT_NAVIGATION_KEY_DOWN);
        mark(0);
        key(BSP_INPUT_NAVIGATION_KEY_DOWN);
        mark(1);
        key(BSP_INPUT_NAVIGATION_KEY_RIGHT);
        mark(2);
        key(BSP_INPUT_NAVIGATION_KEY_RIGHT);
        shot_by("long-page-3");
        key(BSP_INPUT_NAVIGATION_KEY_LEFT);
        key(BSP_INPUT_NAVIGATION_KEY_RETURN);
        chosen = 0;
        CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen == 3 + (fit - 1));
        printf("a long list by keys: %d rows on a page; a step down wrote %lu pixels, a page turn %lu, of %d\n", fit,
               marks[1] - marks[0], marks[2] - marks[1], TPK_MENU_W * TPK_MENU_H);
        CHECK(marks[1] - marks[0] < (unsigned long)TPK_MENU_W * TPK_MENU_H / 3);

        // End and Home, PgDn and PgUp
        begin_list("the ends", 0);
        key(BSP_INPUT_NAVIGATION_KEY_END);
        shot_by("long-end");
        key(BSP_INPUT_NAVIGATION_KEY_RETURN);
        chosen = 0;
        CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen == last);
        begin_list("page keys", 0);
        key(BSP_INPUT_NAVIGATION_KEY_PGDN);
        key(BSP_INPUT_NAVIGATION_KEY_PGDN);
        key(BSP_INPUT_NAVIGATION_KEY_PGUP);
        key(BSP_INPUT_NAVIGATION_KEY_RETURN);
        chosen = 0;
        CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen == fit - 1);
        begin_list("home", last);
        key(BSP_INPUT_NAVIGATION_KEY_HOME);
        key(BSP_INPUT_NAVIGATION_KEY_RETURN);
        chosen = last;
        CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen == 0);

        // Up from the first row goes round to the last
        begin_list("round the end", 0);
        key(BSP_INPUT_NAVIGATION_KEY_UP);
        key(BSP_INPUT_NAVIGATION_KEY_RETURN);
        chosen = 0;
        CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen == last);

        // A key that is held runs, and stops at the end
        begin_list("a key that is held", 0);
        nav_event(BSP_INPUT_NAVIGATION_KEY_DOWN, true, 0);
        wait_ms(3000);
        nav_event(BSP_INPUT_NAVIGATION_KEY_DOWN, false, 0);
        key(BSP_INPUT_NAVIGATION_KEY_RETURN);
        chosen = 0;
        CHECK(gamemenu_list(entries, count, rows, &chosen, more));
        printf("a long list by keys: Down held for 3 s went %d rows\n", chosen);
        CHECK(chosen > 40 && chosen < last);
        begin_list("a held key stops at the end", last - 3);
        nav_event(BSP_INPUT_NAVIGATION_KEY_DOWN, true, 0);
        wait_ms(3000);
        nav_event(BSP_INPUT_NAVIGATION_KEY_DOWN, false, 0);
        key(BSP_INPUT_NAVIGATION_KEY_RETURN);
        chosen = last - 3;
        CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen == last);
    }
    if (by == BY_PAD) {
        // Left and right turn a page; the D-pad held runs
        begin_list("pages", 0);
        pad("r");
        pad("r");
        pad("l");
        pad("d");
        shot_by("long-page-2");
        pad("a");
        chosen = 0;
        CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen == fit);
        begin_list("the D-pad held", 0);
        pad_hold("d");
        wait_ms(3000);
        pad_hold("");
        pad("a");
        chosen = 0;
        CHECK(gamemenu_list(entries, count, rows, &chosen, more));
        printf("a long list by pad: down held for 3 s went %d rows\n", chosen);
        CHECK(chosen > 40 && chosen < last);
        // The stick does what the D-pad does
        begin_list("the stick", 0);
        pad_hold("D");
        pad_hold("");
        pad_hold("D");
        pad_hold("");
        pad("a");
        chosen = 0;
        CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen == 2);
    }
    if (by == BY_MOUSE) {
        // The wheel moves the list; a click takes the row under the pointer
        begin_list("the wheel", 0);
        wheel(-60);
        wait_ms(1000);
        shot_by("long-wheel");
        mouse_to(300, 240);
        click(1);
        chosen = 0;
        CHECK(gamemenu_list(entries, count, rows, &chosen, more));
        printf("a long list by mouse: 60 steps of the wheel and a click in the middle chose row %d\n", chosen);
        CHECK(chosen > 60 - fit && chosen <= 60);
        begin_list("the wheel back", 30);
        wheel(10);
        wait_ms(300);
        mouse_to(300, 240);
        click(1);
        chosen = 30;
        CHECK(gamemenu_list(entries, count, rows, &chosen, more) && chosen > 20 - fit && chosen <= 30);
    }
}

// The pages that only say something
static void notes(void) {
    begin_any("starting", false, false);
    const int shows = script_shows;
    gamemenu_busy("Wolf3D.zip", "Starting. The power button opens the menu");
    CHECK(script_shows == shows + 1);
    script_save("busy");
    begin_any("an error", false, true);
    wait_ms(600);  // a question takes no press in its first half second
    shot_by("error");
    back();
    gamemenu_error("No SD card", "Put your DOS games in the folder /dosbox on an SD card:\n"
                                 "a folder or a .zip file for each game.");
}

int main(int argc, char** argv) {
    if (argc < 2) {
        printf("menutest <scratch folder> [folder for pictures]\n");
        return 2;
    }
    script_shots = argc > 2 ? argv[2] : NULL;
    scratch      = argv[1];
    for (by = BY_KEYS; by <= BY_MOUSE; by++) {
        game_menu(false);
        game_menu(true);
        the_list();
        long_list();
        notes();
    }
    script_begin("the end");
    printf("menutest: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
