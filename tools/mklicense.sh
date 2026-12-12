#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Writes metadata/LICENSE, the licence file that goes into the app
# repository package with the binary: LICENSE (the overview and the GPL
# version 3), then the full text of every other licence in LICENSES/. The
# GPL, the LGPL, BSD-3-Clause and MIT ask that their text travel with the
# program. CI checks that metadata/LICENSE is up to date.
#   tools/mklicense.sh

set -euo pipefail
cd "$(dirname "$0")/.."

out=metadata/LICENSE
{
    cat LICENSE
    for f in LICENSES/*.txt; do
        id=$(basename "$f" .txt)
        [ "$id" = GPL-3.0-or-later ] && continue  # in LICENSE
        printf '\n\n===============================================================================\n%s\n===============================================================================\n\n' "$id"
        cat "$f"
    done
} > "$out"
echo "$out: $(wc -c < "$out") bytes"
