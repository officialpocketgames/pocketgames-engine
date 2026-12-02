/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (c) 2026 the MYIOSDECK author */

/*
 * Spec 19 A28: the sharing and bind flags the source reader's own sample allocator uses
 * (reader.c), the pure part shared with the host tests. The reader takes each of them from its
 * attributes (MF_SA_D3D11_SHARED / MF_SA_D3D11_SHARED_WITHOUT_MUTEX, MF_SOURCE_READER_D3D11_BIND_FLAGS)
 * and, when absent there, from the last transform's output stream attributes (the same sharing
 * attributes, MF_SA_D3D11_BINDFLAGS unless the reader itself put its default there), at
 * SetCurrentMediaType and again before the first sample is allocated.
 */

#ifndef MYIOSDECK_READER_ALLOCATOR_FLAGS_H
#define MYIOSDECK_READER_ALLOCATOR_FLAGS_H

#include <stddef.h>
#include <stdio.h>

enum reader_share
{
    READER_SHARE_NONE,
    READER_SHARE_MUTEX,     /* MF_SA_D3D11_SHARED: D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX */
    READER_SHARE_NOMUTEX,   /* MF_SA_D3D11_SHARED_WITHOUT_MUTEX: D3D11_RESOURCE_MISC_SHARED */
};

/* what one attribute store asks for; an attribute it doesn't have is "not set" */
struct reader_allocator_flags
{
    int share_set;
    enum reader_share share;
    int bind_set;
    unsigned int bind;
};

/* from the values read (has_*: the attribute is there); without mutex wins over keyed mutex, as
 * the reader always chose */
static inline struct reader_allocator_flags reader_allocator_flags_make( int has_shared, unsigned int shared,
        int has_nomutex, unsigned int nomutex, int has_bind, unsigned int bind )
{
    struct reader_allocator_flags f;

    f.share_set = has_shared || has_nomutex;
    f.share = has_nomutex && nomutex ? READER_SHARE_NOMUTEX : has_shared && shared ? READER_SHARE_MUTEX : READER_SHARE_NONE;
    f.bind_set = !!has_bind;
    f.bind = has_bind ? bind : 0;
    return f;
}

/* each of sharing and bind flags from the reader when it has it, else from the transform */
static inline struct reader_allocator_flags reader_allocator_flags_resolve( const struct reader_allocator_flags *reader,
        const struct reader_allocator_flags *transform )
{
    struct reader_allocator_flags f;

    f.share_set = reader->share_set || transform->share_set;
    f.share = reader->share_set ? reader->share : transform->share;
    f.bind_set = reader->bind_set || transform->bind_set;
    f.bind = reader->bind_set ? reader->bind : transform->bind;
    return f;
}

/* would an allocator made with a give other textures than one made with b? */
static inline int reader_allocator_flags_differ( const struct reader_allocator_flags *a,
        const struct reader_allocator_flags *b )
{
    return a->share != b->share || a->bind_set != b->bind_set || (a->bind_set && a->bind != b->bind);
}

static inline const char *reader_share_name( enum reader_share share )
{
    return share == READER_SHARE_NOMUTEX ? "nomutex" : share == READER_SHARE_MUTEX ? "1" : "0";
}

/* "shared <0/1/nomutex> bind 0x<n>" ("bind -": the allocator's default) */
static inline int reader_allocator_flags_text( char *buf, size_t size, const struct reader_allocator_flags *f )
{
    if (f->bind_set)
        return snprintf( buf, size, "shared %s bind %#x", reader_share_name( f->share ), f->bind );
    return snprintf( buf, size, "shared %s bind -", reader_share_name( f->share ) );
}

#define READER_ALLOCATOR_FLAGS_TEXT_SIZE 48

/* the line logged once per reader, before its first sample is allocated: what the reader's
 * attributes asked for at SetCurrentMediaType and now, what the last transform's output stream
 * attributes ask for, and what the allocator uses ("rebuilt" when that changed it) */
#define READER_ALLOCATOR_LOG_FORMAT \
    "[mfreadwrite] reader allocator: %s (reader at SetCurrentMediaType) / %s (reader) / %s (transform); uses %s%s\n"

static inline int reader_allocator_log_line( char *buf, size_t size, const struct reader_allocator_flags *at_set,
        const struct reader_allocator_flags *reader, const struct reader_allocator_flags *transform,
        const struct reader_allocator_flags *used, int rebuilt )
{
    char a[READER_ALLOCATOR_FLAGS_TEXT_SIZE], b[READER_ALLOCATOR_FLAGS_TEXT_SIZE];
    char c[READER_ALLOCATOR_FLAGS_TEXT_SIZE], d[READER_ALLOCATOR_FLAGS_TEXT_SIZE];

    reader_allocator_flags_text( a, sizeof(a), at_set );
    reader_allocator_flags_text( b, sizeof(b), reader );
    reader_allocator_flags_text( c, sizeof(c), transform );
    reader_allocator_flags_text( d, sizeof(d), used );
    return snprintf( buf, size, READER_ALLOCATOR_LOG_FORMAT, a, b, c, d, rebuilt ? ", rebuilt" : "" );
}

#endif /* MYIOSDECK_READER_ALLOCATOR_FLAGS_H */
