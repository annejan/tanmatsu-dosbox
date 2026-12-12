// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// T386_ONLY builds: DOSBox Pure left out, its entry points do nothing.
#include <stdlib.h>
#include "dbp_tanmatsu.h"

void dbp_tanmatsu_auto_leave(uint32_t seconds) {
    (void)seconds;
}
void dbp_tanmatsu_key_script(const char* script) {
    (void)script;
}
void dbp_tanmatsu_option(const char* key, const char* value) {
    (void)key, (void)value;
}
void dbp_tanmatsu_volume(int percent) {
    (void)percent;
}
void dbp_tanmatsu_run(const char* content, QueueHandle_t input_queue) {
    (void)content, (void)input_queue;
    abort();
}
