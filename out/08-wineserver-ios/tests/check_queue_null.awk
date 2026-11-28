# SPDX-License-Identifier: LGPL-2.1-or-later
# Copyright (c) 2026 the MYIOSDECK author
#
# Spec 08 item 14 (build 109): every get_current_queue() call in server/queue.c must be followed,
# within the next 15 lines, by a NULL check of the variable it was stored in (!var, var &&,
# if (var)). The server thread spun forever on a NULL queue in get_key_state. Prints each
# unchecked call and exits 1 if there is one.
# Usage: awk -f check_queue_null.awk server/queue.c

function check_pending(line,    i, v, re) {
    for (i in pending_var) {
        v = pending_var[i]
        re = "(!" v "[^A-Za-z0-9_])|([^A-Za-z0-9_]" v " &&)|(if \\(" v "\\))"
        if (line ~ re) { delete pending_var[i]; delete pending_at[i]; continue }
        if (NR - pending_at[i] > 15) {
            printf "FAIL: queue.c:%d: %s from get_current_queue() is used without a NULL check\n", pending_at[i], v
            bad = 1
            delete pending_var[i]; delete pending_at[i]
        }
    }
}

{
    check_pending($0)
}

/get_current_queue\(\)/ && !/^static inline struct msg_queue \*get_current_queue/ {
    calls++
    var = ""
    if (match($0, /[A-Za-z_][A-Za-z0-9_]* = [^;]*get_current_queue\(\)/)) {
        var = substr($0, RSTART, RLENGTH)
        sub(/ = .*/, "", var)
    }
    if (var == "") {
        printf "FAIL: queue.c:%d: get_current_queue() result not stored in a variable\n", NR
        bad = 1
    } else {
        pending_var[NR] = var
        pending_at[NR] = NR
    }
}

END {
    for (i in pending_var) {
        printf "FAIL: queue.c:%d: %s from get_current_queue() is used without a NULL check\n", pending_at[i], pending_var[i]
        bad = 1
    }
    if (!calls) { print "FAIL: no get_current_queue() call found in queue.c"; bad = 1 }
    if (!bad) printf "check_queue_null: %d get_current_queue() calls, all checked\n", calls
    exit bad
}
