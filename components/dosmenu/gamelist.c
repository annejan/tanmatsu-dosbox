// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#include "gamelist.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static bool has_ending(const char* name, const char* ending) {
    const size_t n = strlen(name), e = strlen(ending);
    return n > e && strcasecmp(name + n - e, ending) == 0;
}

bool gamelist_is_game_file(const char* name) {
    // no .chd: compiled out (components/dosbox/patch/dbp_patch.cmake, no-chd)
    static const char* const endings[] = {".zip", ".dosz", ".exe", ".com", ".bat", ".iso",
                                          ".cue", ".img",  ".ima", ".vhd", ".m3u", NULL};
    for (const char* const* e = endings; *e != NULL; e++) {
        if (has_ending(name, *e)) {
            return true;
        }
    }
    return false;
}

static int by_name(const void* a, const void* b) {
    return strcasecmp(((const gamelist_entry_t*)a)->name, ((const gamelist_entry_t*)b)->name);
}

static void set(gamelist_entry_t* entry, const char* name, bool folder, bool pc, bool unpack) {
    snprintf(entry->name, sizeof(entry->name), "%s", name);
    entry->folder = folder;
    entry->pc     = pc;
    entry->unpack = unpack;
}

int gamelist_find(gamelist_entry_t* entries, const char* folder, size_t path_max, const char* new_pc, bool* more) {
    int count = 0;
    set(&entries[count++], "DOS prompt", false, false, false);
    if (new_pc != NULL) {
        set(&entries[count++], new_pc, true, true, true);
    }
    const int first = count;
    if (more != NULL) {
        *more = false;
    }
    DIR* dir = opendir(folder);
    if (dir == NULL) {
        return count;
    }
    const size_t   folder_len = strlen(folder);
    char*          path       = malloc(folder_len + GAMELIST_NAME + sizeof(GAMELIST_PC_INI) + 3);
    struct dirent* entry;
    while (path != NULL && (entry = readdir(dir)) != NULL) {
        const char*  name = entry->d_name;
        const size_t len  = strlen(name);
        // Hidden names are DOSBox's own folders (.saves, .system) and the
        // "._" files that a Mac leaves behind.
        if (name[0] == '.' || len >= GAMELIST_NAME || folder_len + 1 + len >= path_max) {
            continue;
        }
        struct stat st;
        bool        is_folder = entry->d_type == DT_DIR;
        if (entry->d_type == DT_UNKNOWN) {
            sprintf(path, "%s/%s", folder, name);
            is_folder = stat(path, &st) == 0 && S_ISDIR(st.st_mode);
        }
        if (!is_folder && !gamelist_is_game_file(name)) {
            continue;
        }
        if (new_pc != NULL && strcmp(name, new_pc) == 0) {
            continue;  // listed above
        }
        if (count - first == GAMELIST_GAMES) {
            if (more != NULL) {
                *more = true;
            }
            break;
        }
        bool pc = false;
        if (is_folder) {
            sprintf(path, "%s/%s/" GAMELIST_PC_INI, folder, name);
            pc = stat(path, &st) == 0;
        }
        set(&entries[count++], name, is_folder, pc, false);
    }
    free(path);
    closedir(dir);
    qsort(entries + first, (size_t)(count - first), sizeof(gamelist_entry_t), by_name);
    return count;
}
