/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (c) 2026 the MYIOSDECK author */

/*
 * Spec 19 A26: the pure part of the log line for a GLSL blitter program that fails to link
 * (glsl_shader.c, glsl_blitter_generate_program), shared with the host tests. Once per colour
 * fixup per process: "[wined3d] blitter program for fixup <name> failed to link: <the link log's
 * first line>". The caller keeps one bit per fixup (blitter_link_log_bit) and sets it atomically.
 */

#ifndef MYIOSDECK_BLITTER_LINK_LOG_H
#define MYIOSDECK_BLITTER_LINK_LOG_H

#include <stddef.h>

/* %s: the fixup's name, then the link log's first line */
#define BLITTER_LINK_LOG_FORMAT "[wined3d] blitter program for fixup %s failed to link: %s\n"
#define BLITTER_LINK_LOG_LINE_SIZE 256

/* the names of wined3d's enum complex_fixup, by value */
static inline const char *blitter_link_log_fixup_name( unsigned int fixup )
{
    static const char *const names[] = { "none", "YUY2", "UYVY", "YV12", "P8", "NV12", "YUV" };

    return fixup < sizeof(names) / sizeof(names[0]) ? names[fixup] : "unknown";
}

/* the bit a fixup is remembered by; fixups past 30 share bit 31 */
static inline unsigned int blitter_link_log_bit( unsigned int fixup )
{
    return fixup < 31 ? 1u << fixup : 1u << 31;
}

/* the first line of the link log that has more than blanks, without its line end, at most
 * size - 1 characters; "(empty link log)" when there is none */
static inline void blitter_link_log_first_line( const char *log, char *out, size_t size )
{
    static const char empty[] = "(empty link log)";
    const char *start = log, *end;
    size_t n;

    if (!size) return;
    while (start && *start)
    {
        for (end = start; *end && *end != '\n' && *end != '\r'; end++) ;
        while (start < end && (*start == ' ' || *start == '\t')) start++;
        if (start < end)
        {
            n = (size_t)(end - start);
            if (n > size - 1) n = size - 1;
            for (size_t i = 0; i < n; i++) out[i] = start[i];
            out[n] = 0;
            return;
        }
        start = *end ? end + 1 : end;
    }
    for (n = 0; n < size - 1 && empty[n]; n++) out[n] = empty[n];
    out[n] = 0;
}

#endif /* MYIOSDECK_BLITTER_LINK_LOG_H */
