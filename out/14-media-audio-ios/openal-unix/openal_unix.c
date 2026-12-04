// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 14 round 4: the unix side of openal32.dll. One unix call carries every export
// (pe/dlls/openal32/unixlib.h); this file unpacks it and calls OpenAL Soft (oa_api).
//
// - Handles. ALCdevice and ALCcontext pointers never reach Windows code: it gets small 32-bit
//   ids (fit a 32-bit program), checked on every use.
// - Current context. All pseudo-processes share one OpenAL Soft, whose "current context" is
//   app-wide. So alcMakeContextCurrent is kept per pseudo-process, alcSetThreadContext per
//   thread, and before each al* call the thread's OpenAL Soft thread context is set to the one
//   that applies (ALC_EXT_thread_local_context).
// - 32-bit callers (the wow64 table): the arguments the function list marks as pointers are
//   guest addresses, converted by rule A4.
// - Strings: two steps; the PE side passes a buffer and its size, this side answers the size
//   needed and copies when it fits. Device lists end in a double NUL. Extensions whose
//   functions this DLL doesn't export are left out of the extension strings.
// - App inactive: pg_openal_set_app_active pauses every device (alcDevicePauseSOFT) and resumes
//   them after, except those the program paused itself.
// - Logs: "[openal] device opened: <name>, <rate> Hz" once per pseudo-process,
//   "[openal] call <name> unsupported" once per name.
// - A pseudo-process that ends (spec 09's end hook) gets its contexts destroyed and devices
//   closed.

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "ios_media_wow.h"
#include "media_log.h"
#include "openal_api.h"
#include "unixlib.h"
#include "eax_abi.h"

#define LOG_PREFIX "[openal] "
#define OA_MAX_HANDLES 256
#define OA_MAX_PROCS 64

typedef int32_t oa_status;   /* NTSTATUS */
typedef oa_status (*oa_unixlib_entry)( void *args );

enum { H_FREE, H_DEVICE, H_CONTEXT };

struct oa_handle
{
    int kind;
    void *host;
    const void *peb;
    uint16_t gen;
    uint32_t device;       /* a context's device id */
    int game_paused;       /* a device the program paused itself */
    int pending_error;     /* round 6 item 9: an ALC error the call log read, kept for the program */
    uint64_t al_at_open;   /* round 6 item 10: the al* call count when the device opened */
    unsigned int strings_logged;   /* round 6 item 12: a context's alGetString answers logged */
    int64_t clock_at_open;         /* a device's ALC_DEVICE_CLOCK_SOFT when it opened (-1: none) */
    uint64_t wall_at_open;         /* oa_clock() then */
};

struct oa_proc
{
    const void *peb;
    uint32_t current;      /* alcMakeContextCurrent */
    int logged_open;
};

static const struct { const char *name; unsigned int flags, ptrmask; } oa_info[OAF_COUNT] =
{
#define OA(name, flags, ptrmask) { #name, flags, ptrmask },
    OPENAL32_FUNCS
#undef OA
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct oa_handle handles[OA_MAX_HANDLES];
static struct oa_proc procs[OA_MAX_PROCS];
static int app_inactive;
static volatile uint32_t unsupported_logged[(OAF_COUNT + 31) / 32];
static pthread_once_t hook_once = PTHREAD_ONCE_INIT;

static __thread uint32_t tls_override;      /* alcSetThreadContext */
static __thread int tls_override_set;
static __thread void *tls_applied;          /* what OpenAL Soft's thread context is now */

/* ---------------------------------------------------------------- handles (lock held) */

static uint32_t handle_alloc( int kind, void *host, const void *peb )
{
    unsigned int i;

    for (i = 0; i < OA_MAX_HANDLES; i++)
    {
        if (handles[i].kind != H_FREE) continue;
        handles[i].gen = (uint16_t)((handles[i].gen + 1) & 0x7fff);
        if (!handles[i].gen) handles[i].gen = 1;
        handles[i].kind = kind;
        handles[i].host = host;
        handles[i].peb = peb;
        handles[i].device = 0;
        handles[i].game_paused = 0;
        handles[i].pending_error = 0;
        handles[i].strings_logged = 0;
        return ((uint32_t)handles[i].gen << 16) | (i + 1);
    }
    return 0;
}

static struct oa_handle *handle_get( uint32_t id, int kind )
{
    uint32_t i = id & 0xffff;

    if (!id || !i || i > OA_MAX_HANDLES) return NULL;
    i--;
    if (handles[i].kind != kind || handles[i].gen != (id >> 16)) return NULL;
    return &handles[i];
}

static void *host_of( uint32_t id, int kind )
{
    struct oa_handle *h = handle_get( id, kind );
    return h ? h->host : NULL;
}

static uint32_t id_of( const struct oa_handle *h )
{
    return ((uint32_t)h->gen << 16) | (uint32_t)(h - handles + 1);
}

static struct oa_proc *proc_get( const void *peb, int create )
{
    unsigned int i;
    struct oa_proc *free_slot = NULL;

    for (i = 0; i < OA_MAX_PROCS; i++)
    {
        if (procs[i].peb == peb) return &procs[i];
        if (!procs[i].peb && !free_slot) free_slot = &procs[i];
    }
    if (!create || !free_slot) return NULL;
    memset( free_slot, 0, sizeof(*free_slot) );
    free_slot->peb = peb;
    return free_slot;
}

/* ---------------------------------------------------------------- pseudo-process end */

static void oa_process_ended( const void *peb )
{
    unsigned int i;
    struct oa_proc *p;

    pthread_mutex_lock( &lock );
    for (i = 0; i < OA_MAX_HANDLES; i++)
        if (handles[i].kind == H_CONTEXT && handles[i].peb == peb)
        {
            oa_api->alcDestroyContext( handles[i].host );
            handles[i].kind = H_FREE;
        }
    for (i = 0; i < OA_MAX_HANDLES; i++)
        if (handles[i].kind == H_DEVICE && handles[i].peb == peb)
        {
            oa_api->alcCloseDevice( handles[i].host );
            handles[i].kind = H_FREE;
        }
    if ((p = proc_get( peb, 0 ))) p->peb = NULL;
    pthread_mutex_unlock( &lock );
}

static void register_hook( void )
{
    ios_process_end_hook_add( oa_process_ended );
}

/* ---------------------------------------------------------------- app inactive */

__attribute__((used, visibility("default"))) void pg_openal_set_app_active( int active )
{
    unsigned int i;

    pthread_mutex_lock( &lock );
    if (app_inactive != !active)
    {
        app_inactive = !active;
        for (i = 0; i < OA_MAX_HANDLES; i++)
        {
            if (handles[i].kind != H_DEVICE) continue;
            if (app_inactive) oa_api->alcDevicePauseSOFT( handles[i].host );
            else if (!handles[i].game_paused) oa_api->alcDeviceResumeSOFT( handles[i].host );
        }
    }
    pthread_mutex_unlock( &lock );
}

/* ---------------------------------------------------------------- strings */

/* extensions whose functions this DLL doesn't export */
static const char *const hidden_extensions[] =
{
    "ALC_EXT_CAPTURE", "ALC_SOFT_loopback", "ALC_SOFT_loopback_bformat", "ALC_SOFT_device_clock",
    "ALC_SOFT_reopen_device", "ALC_SOFT_system_events", "ALC_EXT_debug", "ALC_EXT_direct_context",
    "AL_SOFT_callback_buffer", "AL_SOFT_events", "AL_EXT_FOLDBACK", "AL_SOFT_buffer_sub_data",
    "AL_EXT_debug", "AL_EXT_direct_context", "AL_EXT_STATIC_BUFFER", "AL_SOFT_map_buffer",
    "AL_SOFT_buffer_samples", "AL_SOFTX_map_buffer",
};

static int extension_hidden( const char *name, size_t len )
{
    unsigned int i;

    for (i = 0; i < sizeof(hidden_extensions) / sizeof(hidden_extensions[0]); i++)
        if (strlen( hidden_extensions[i] ) == len && !strncasecmp( hidden_extensions[i], name, len )) return 1;
    return 0;
}

/* a copy of a space-separated extension string without the hidden ones (malloc'd) */
static char *filter_extensions( const char *s )
{
    char *out = malloc( strlen( s ) + 1 ), *o = out;
    const char *p = s;

    if (!out) return NULL;
    while (*p)
    {
        const char *start;
        size_t len;

        while (*p == ' ') p++;
        start = p;
        while (*p && *p != ' ') p++;
        len = (size_t)(p - start);
        if (!len || extension_hidden( start, len )) continue;
        if (o != out) *o++ = ' ';
        memcpy( o, start, len );
        o += len;
    }
    *o = 0;
    return out;
}

/* the size of a string (with its NUL), or of a list ending in a double NUL */
static uint64_t string_size( const char *s, int list )
{
    const char *p = s;

    if (!list) return strlen( s ) + 1;
    if (!*s) return 2;   /* an empty list: two NULs */
    while (*p) p += strlen( p ) + 1;
    return (uint64_t)(p - s) + 1;
}

static uint64_t put_string( const char *s, int list, uint64_t buf, uint64_t size )
{
    uint64_t need;

    if (!s) return 0;
    need = string_size( s, list );
    if (!buf || size < need) return need;
    if (list && !*s) memset( (void *)(uintptr_t)buf, 0, 2 );   /* the source may hold one byte */
    else memcpy( (void *)(uintptr_t)buf, s, need );
    return need;
}

/* ---------------------------------------------------------------- the call */

#define A_I(n) ((ALint)(int32_t)a[n])
#define A_U(n) ((ALuint)(uint32_t)a[n])
#define A_F(n) bits_float( a[n] )
#define A_D(n) bits_double( a[n] )
#define A_L(n) ((ALint64SOFT)a[n])
#define A_P(n) ((void *)(uintptr_t)a[n])

static inline float bits_float( uint64_t v ) { uint32_t u = (uint32_t)v; float f; memcpy( &f, &u, 4 ); return f; }
static inline double bits_double( uint64_t v ) { double d; memcpy( &d, &v, 8 ); return d; }
static inline uint64_t float_bits( float f ) { uint32_t u; memcpy( &u, &f, 4 ); return u; }
static inline uint64_t double_bits( double d ) { uint64_t u; memcpy( &u, &d, 8 ); return u; }

static void log_unsupported( uint32_t func )
{
    uint32_t bit = 1u << (func & 31);

    if (__atomic_fetch_or( &unsupported_logged[func / 32], bit, __ATOMIC_RELAXED ) & bit) return;
    iom_log( LOG_PREFIX, "call %s unsupported", oa_info[func].name );
}

/* before an al* call: OpenAL Soft's thread context = this thread's or this process's current */
static void apply_context( const void *peb )
{
    void *want = NULL;
    struct oa_proc *p;

    pthread_mutex_lock( &lock );
    if (tls_override_set) want = host_of( tls_override, H_CONTEXT );
    else if ((p = proc_get( peb, 0 ))) want = host_of( p->current, H_CONTEXT );
    pthread_mutex_unlock( &lock );
    if (want == tls_applied) return;
    oa_api->alcSetThreadContext( want );
    tls_applied = want;
}

static void log_device_open( const void *peb, ALCdevice *dev )
{
    const char *name = oa_api->alcGetString( dev, ALC_ALL_DEVICES_SPECIFIER );
    ALCint rate = 0;
    struct oa_proc *p = proc_get( peb, 1 );

    if (!p || p->logged_open) return;
    p->logged_open = 1;
    if (!name || !*name) name = oa_api->alcGetString( dev, ALC_DEVICE_SPECIFIER );
    oa_api->alcGetIntegerv( dev, ALC_FREQUENCY, 1, &rate );
    iom_log( LOG_PREFIX, "device opened: %s, %d Hz", name ? name : "?", rate );
}

/* round 6 item 9: device names Windows programs ask for (Creative's router and DirectSound), which
 * the iOS build of OpenAL Soft doesn't know */
static int windows_device_name( const char *name )
{
    static const char *const names[] = { "DirectSound3D", "DirectSound", "MMSYSTEM", "Generic Hardware",
                                         "Generic Software" };
    unsigned int i;

    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (!strcasecmp( name, names[i] )) return 1;
    return 0;
}

/* the names opened as the default device, each logged once */
#define OA_MAPPED_MAX 16
static char mapped_names[OA_MAPPED_MAX][64];
static unsigned int mapped_count;

static void log_mapped( const char *name )
{
    unsigned int i;

    for (i = 0; i < mapped_count; i++)
        if (!strncmp( mapped_names[i], name, sizeof(mapped_names[i]) - 1 )) return;
    if (mapped_count == OA_MAPPED_MAX) return;
    snprintf( mapped_names[mapped_count++], sizeof(mapped_names[0]), "%s", name );
    iom_log( LOG_PREFIX, "device \"%.63s\" opened as the default device", name );
}

/* alcOpenDevice: a Windows name, or any name that fails, opens the default device (lock held) */
static ALCdevice *open_device( const char *name )
{
    ALCdevice *dev;

    if (!name || !*name) return oa_api->alcOpenDevice( name );
    if (!windows_device_name( name ) && (dev = oa_api->alcOpenDevice( name ))) return dev;
    if ((dev = oa_api->alcOpenDevice( NULL ))) log_mapped( name );
    return dev;
}

/* ---------------------------------------------------------------- the call log (round 6 item 9) */

#define OA_LIFECYCLE_LINES 32
#define OA_AL_ERROR_LINES 10
#define OA_QUERY_MAX 256
#define OA_PERIOD_NS 10000000000ull

static uint64_t monotonic_ns( void )
{
    struct timespec ts;

    clock_gettime( CLOCK_MONOTONIC, &ts );
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}
uint64_t (*oa_clock)( void ) = monotonic_ns;   /* the host tests set their own */

static int null_pending_error;               /* the NULL device's (lock held) */
static int lifecycle_lines;                  /* lock held */
static volatile int32_t al_error_lines;
static pthread_mutex_t query_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { uint32_t func; char name[56]; } queries[OA_QUERY_MAX];
static unsigned int query_count;
static volatile uint64_t al_calls, play_calls, period_start;
static volatile uint64_t al_total;           /* every al* call (round 6 item 10) */
static uint64_t closed_al_calls;             /* the closing device's count, for its line (lock held) */
static volatile int32_t gen_lines;
static __thread uint32_t tls_last_al = OAF_COUNT;   /* the thread's last al* call before alGetError */

/* where a device's (or the NULL device's) pending error lives; NULL for an unknown handle */
static int *alc_pending( uint32_t device )
{
    struct oa_handle *h;

    if (!device) return &null_pending_error;
    return (h = handle_get( device, H_DEVICE )) ? &h->pending_error : NULL;
}

/* reads OpenAL Soft's error for the log, and keeps it for the program's next alcGetError */
static ALCenum take_alc_error( uint32_t device )
{
    int *pending = alc_pending( device );
    ALCenum e;

    if (pending && *pending) return *pending;
    e = oa_api->alcGetError( device ? host_of( device, H_DEVICE ) : NULL );
    if (pending) *pending = e;
    return e;
}

/* the first 32 device and context calls, with result and ALC error (lock held) */
static void log_lifecycle( uint32_t func, const uint64_t *a, uint64_t ret )
{
    char attrs[200];
    const ALCint *attr;
    size_t n = 0;
    unsigned int i;

    switch (func)
    {
    case OAF_alcOpenDevice: case OAF_alcCloseDevice: case OAF_alcCreateContext:
    case OAF_alcDestroyContext: case OAF_alcMakeContextCurrent:
        break;
    default:
        return;
    }
    if (lifecycle_lines >= OA_LIFECYCLE_LINES) return;
    lifecycle_lines++;
    switch (func)
    {
    case OAF_alcOpenDevice:
        iom_log( LOG_PREFIX, "alcOpenDevice(%s%.63s%s) -> %#x, error %#x", A_P(0) ? "\"" : "",
                 A_P(0) ? (const char *)A_P(0) : "NULL", A_P(0) ? "\"" : "", (unsigned int)ret,
                 (unsigned int)take_alc_error( (uint32_t)ret ) );
        break;
    case OAF_alcCloseDevice:
        iom_log( LOG_PREFIX, "alcCloseDevice(%#x) -> %u, error %#x, %llu al calls since it opened", (unsigned int)a[0],
                 (unsigned int)ret, ret ? 0u : (unsigned int)take_alc_error( (uint32_t)a[0] ),
                 (unsigned long long)closed_al_calls );
        break;
    case OAF_alcCreateContext:
        attrs[0] = 0;
        for (attr = A_P(1), i = 0; attr && attr[0] && i < 16 && n < sizeof(attrs) - 32; attr += 2, i++)
            n += (size_t)snprintf( attrs + n, sizeof(attrs) - n, "%s%#x %d", i ? ", " : "", (unsigned int)attr[0],
                                   (int)attr[1] );
        iom_log( LOG_PREFIX, "alcCreateContext(%#x, {%s}) -> %#x, error %#x", (unsigned int)a[0], attrs,
                 (unsigned int)ret, (unsigned int)take_alc_error( (uint32_t)a[0] ) );
        break;
    case OAF_alcDestroyContext:
        iom_log( LOG_PREFIX, "alcDestroyContext(%#x)%s", (unsigned int)a[0], "" );
        break;
    default:
        iom_log( LOG_PREFIX, "alcMakeContextCurrent(%#x) -> %u%s", (unsigned int)a[0], (unsigned int)ret,
                 ret ? "" : " (not a context)" );
        break;
    }
}

/* every extension and *GetProcAddress name with its answer, once per name and function */
static void log_query( uint32_t func, const char *name, const char *answer )
{
    unsigned int i;

    if (!name) name = "(null)";
    pthread_mutex_lock( &query_lock );
    for (i = 0; i < query_count; i++)
        if (queries[i].func == func && !strncmp( queries[i].name, name, sizeof(queries[i].name) - 1 )) break;
    if (i < query_count || query_count == OA_QUERY_MAX)
    {
        pthread_mutex_unlock( &query_lock );
        return;
    }
    queries[query_count].func = func;
    snprintf( queries[query_count].name, sizeof(queries[0].name), "%s", name );
    query_count++;
    pthread_mutex_unlock( &query_lock );
    iom_log( LOG_PREFIX, "%s(\"%.55s\") -> %s", oa_info[func].name, name, answer );
}

static const char *al_error_name( ALenum e )
{
    switch (e)
    {
    case 0xa001: return "AL_INVALID_NAME";
    case 0xa002: return "AL_INVALID_ENUM";
    case 0xa003: return "AL_INVALID_VALUE";
    case 0xa004: return "AL_INVALID_OPERATION";
    case 0xa005: return "AL_OUT_OF_MEMORY";
    }
    return "?";
}

/* the first 10 nonzero alGetError answers, with the thread's call before */
static void log_al_error( ALenum e )
{
    if (__atomic_fetch_add( &al_error_lines, 1, __ATOMIC_RELAXED ) >= OA_AL_ERROR_LINES) return;
    iom_log( LOG_PREFIX, "alGetError -> %#x (%s), after %s", (unsigned int)e, al_error_name( e ),
             tls_last_al < OAF_COUNT ? oa_info[tls_last_al].name : "no al call" );
}

/* ---------------------------------------------------------------- EAX (round 6 item 11) */

/* OpenAL Soft built with ALSOFT_EAX has EAXSet/EAXGet/EAX*BufferMode but doesn't export them from
 * its dylib (engine CI: the configure says "Building with legacy EAX extension support", `nm
 * -gU` lists none of the four), so they are taken from alGetProcAddress at the first EAX call
 * or EAX name a program asks for. A program that never asks for EAX never looks. Without them,
 * logged once: EAXGet/EAXSet aren't found and answer AL_INVALID_OPERATION ("no EAX"). */
#define AL_INVALID_OPERATION_VALUE 0xa004

static struct
{
    oa_eax_get_set_fn set, get;
    oa_eax_set_buffer_mode_fn set_buffer_mode;
    oa_eax_get_buffer_mode_fn get_buffer_mode;
} eax;
static int eax_state;   /* 0: not looked yet; 1: all four; -1: not available (eax_lock held) */
static pthread_mutex_t eax_lock = PTHREAD_MUTEX_INITIALIZER;

static int eax_name( const char *name )
{
    return name && (!strcmp( name, "EAXSet" ) || !strcmp( name, "EAXGet" ) || !strcmp( name, "EAXSetBufferMode" ) ||
                    !strcmp( name, "EAXGetBufferMode" ));
}

/* 1 when OpenAL Soft has the EAX functions (looked up once) */
static int eax_lookup( void )
{
    int state;

    pthread_mutex_lock( &eax_lock );
    if (!eax_state)
    {
        void *set = oa_api->alGetProcAddress( "EAXSet" ), *get = oa_api->alGetProcAddress( "EAXGet" );
        void *setbm = oa_api->alGetProcAddress( "EAXSetBufferMode" );
        void *getbm = oa_api->alGetProcAddress( "EAXGetBufferMode" );

        if (set && get)
        {
            eax.set = (oa_eax_get_set_fn)set;
            eax.get = (oa_eax_get_set_fn)get;
            eax.set_buffer_mode = (oa_eax_set_buffer_mode_fn)setbm;
            eax.get_buffer_mode = (oa_eax_get_buffer_mode_fn)getbm;
            eax_state = 1;
            iom_log( LOG_PREFIX, "EAX from OpenAL Soft's alGetProcAddress: EAXSet, EAXGet%s%s",
                     setbm ? ", EAXSetBufferMode" : "", getbm ? ", EAXGetBufferMode" : "" );
        }
        else
        {
            eax_state = -1;
            iom_log( LOG_PREFIX, "EAX not available: OpenAL Soft's alGetProcAddress has no %s%s%s; EAX calls "
                     "answer \"no EAX\"", set ? "" : "EAXSet", !set && !get ? ", " : "", get ? "" : "EAXGet" );
        }
    }
    state = eax_state;
    pthread_mutex_unlock( &eax_lock );
    return state > 0;
}

/* whether the EAX function of this name is there (the buffer-mode pair, EAX-RAM, is optional) */
static int eax_has( const char *name )
{
    if (!eax_lookup()) return 0;
    if (!strcmp( name, "EAXSetBufferMode" )) return eax.set_buffer_mode != NULL;
    if (!strcmp( name, "EAXGetBufferMode" )) return eax.get_buffer_mode != NULL;
    return 1;
}

void oa_eax_reset( void )
{
    pthread_mutex_lock( &eax_lock );
    eax_state = 0;
    memset( &eax, 0, sizeof(eax) );
    pthread_mutex_unlock( &eax_lock );
}

/* ---------------------------------------------------------------- round 6 item 12 */

#define OA_EAX_LINES 32
static volatile int32_t eax_set_lines, eax_get_lines;

/* the first 32 EAXSet and 32 EAXGet calls: property set (the GUID as given), property, source,
 * size and result. The size OpenAL Soft expects isn't known here (QUESTIONS 14-45). */
/* what the EAX call on this thread found, for its log line (eax_call) */
static __thread uint8_t tls_eax_effect[16];   /* the effect loaded in the slot */
static __thread int tls_eax_effect_known, tls_eax_translated;
static __thread uint32_t tls_after_eax;       /* the EAX call whose following alGetError is logged */
static volatile int32_t eax_error_lines;

/* EAXSet/EAXGet with the value translated between the program's Windows layout and our OpenAL
 * Soft's (eax_abi.h): a value with a long or unsigned long goes through a zeroed buffer of
 * OpenAL Soft's size; EAXGet copies back at most the Windows size of what the caller's buffer
 * holds, never more. Values without such fields, unknown sets or properties, a size below the
 * Windows one, and a NULL value pass unchanged (OpenAL Soft answers them as before). */
#define EAX_NATIVE_MAX 1024

static ALenum eax_call( uint32_t func, const uint64_t *a )
{
    uint8_t *value = A_P(3), native[EAX_NATIVE_MAX], win[EAX_NATIVE_MAX];
    const uint8_t *guid = A_P(0), *effect = NULL;
    uint32_t property = A_U(1), id = property & ~EAX_DEFERRED;
    ALuint source = A_U(2), size = A_U(4);
    struct eax_set set = eax_classify( guid );
    const char *layout = NULL;
    size_t wsize, nsize, count;
    int array = 0;
    ALenum r;

    tls_eax_effect_known = tls_eax_translated = 0;
    /* an EAX 4/5 slot's effect property: its layout is that of the effect loaded there */
    if (set.kind == EAXK_FXSLOT && id && id < EAX_FXSLOT_NONE &&
        !eax.get( guid, EAX_FXSLOT_LOADEFFECT, 0, tls_eax_effect, sizeof(tls_eax_effect) ))
    {
        tls_eax_effect_known = 1;
        effect = tls_eax_effect;
    }
    if (set.kind != EAXK_UNKNOWN) layout = eax_layout( &set, property, effect, &array );
    if (!value || !eax_layout_differs( layout ))
        return func == OAF_EAXSet ? eax.set( guid, property, source, value, size )
                                  : eax.get( guid, property, source, value, size );

    wsize = eax_layout_size( layout, 0 );
    nsize = eax_layout_size( layout, 1 );
    count = array ? size / wsize : size >= wsize;
    if (count * nsize > sizeof(native)) count = sizeof(native) / nsize;
    if (!count)   /* smaller than the Windows value: as given */
        return func == OAF_EAXSet ? eax.set( guid, property, source, value, size )
                                  : eax.get( guid, property, source, value, size );

    tls_eax_translated = 1;
    if (func == OAF_EAXSet)
    {
        eax_to_native( layout, value, count, native );
        return eax.set( guid, property, source, native, (ALuint)(count * nsize) );
    }
    memset( native, 0, count * nsize );
    if ((r = eax.get( guid, property, source, native, (ALuint)(count * nsize) ))) return r;
    eax_to_windows( layout, native, count, win );
    memcpy( value, win, count * wsize );   /* count * wsize <= size: within the caller's buffer */
    return r;
}

static void log_eax( uint32_t func, const uint64_t *a, uint64_t ret )
{
    const uint8_t *g = A_P(0);
    char guid[48];
    int array_value = 0;
    char words[120];

    tls_after_eax = func;   /* the program's next alGetError is logged (log_after_eax) */
    if (__atomic_fetch_add( func == OAF_EAXSet ? &eax_set_lines : &eax_get_lines, 1, __ATOMIC_RELAXED ) >=
        OA_EAX_LINES)
        return;
    if (g)
        snprintf( guid, sizeof(guid), "{%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
                  g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13], g[14],
                  g[15] );
    else snprintf( guid, sizeof(guid), "NULL" );
    {
        /* the set by name, and the sizes of the value: Windows (as the program passes it) and
         * this OpenAL Soft's (iOS: long is 8 bytes), eax_abi.c */
        struct eax_set set = eax_classify( g );
        const uint8_t *effect = tls_eax_effect_known ? tls_eax_effect : NULL;
        const char *layout = set.kind ? eax_layout( &set, A_U(1), effect, &array_value ) : NULL;
        const char *effect_name = effect ? eax_effect_name( effect ) : NULL;
        char sizes[96];

        if (layout)
            snprintf( sizes, sizeof(sizes), "; value %s%zu bytes on Windows, %zu in OpenAL Soft%s",
                      array_value ? "elements of " : "", eax_layout_size( layout, 0 ), eax_layout_size( layout, 1 ),
                      tls_eax_translated ? " (translated)" : "" );
        else snprintf( sizes, sizeof(sizes), "; value size not known here" );
        /* what EAXGet handed the program: its buffer as 32-bit words (up to 8) */
        words[0] = 0;
        if (func == OAF_EAXGet && !ret && A_P(3))
        {
            const uint8_t *v = A_P(3);
            size_t len = 0, k, n = A_U(4) / 4 < 8 ? A_U(4) / 4 : 8;

            len = (size_t)snprintf( words, sizeof(words), "; got" );
            for (k = 0; k < n; k++)
            {
                uint32_t w;
                memcpy( &w, v + 4 * k, 4 );
                len += (size_t)snprintf( words + len, sizeof(words) - len, " %#x", w );
            }
        }
        iom_log( LOG_PREFIX, "%s(%s%s%s, property %#x, source %u, size %u) -> %#x%s%s", oa_info[func].name,
                 set.name ? set.name : guid, effect_name ? " with " : "", effect_name ? effect_name : "",
                 (unsigned int)A_U(1), (unsigned int)A_U(2), (unsigned int)A_U(4), (unsigned int)ret, words, sizes );
    }
}

/* the program's next alGetError after an EAX call (the first 32), whatever it answers */
static void log_after_eax( ALenum e )
{
    uint32_t func = tls_after_eax;

    tls_after_eax = 0;
    if (!func || __atomic_fetch_add( &eax_error_lines, 1, __ATOMIC_RELAXED ) >= OA_EAX_LINES) return;
    iom_log( LOG_PREFIX, "alGetError after %s -> %#x", oa_info[func].name, (unsigned int)e );
}

/* alGetString's AL_VENDOR, AL_VERSION, AL_RENDERER and AL_EXTENSIONS answers, once per context
 * (when the answer was copied, not at the size step) */
static void log_al_string( const uint64_t *a, uint64_t need )
{
    unsigned int bit = (unsigned int)(A_I(0) - 0xb001);   /* AL_VENDOR .. AL_EXTENSIONS */
    static const char *const names[4] = { "AL_VENDOR", "AL_VERSION", "AL_RENDERER", "AL_EXTENSIONS" };
    const char *s = A_P(1);
    unsigned int i, id = 0;

    if (bit >= 4 || !s || !need || a[2] < need || !tls_applied) return;
    pthread_mutex_lock( &lock );
    for (i = 0; i < OA_MAX_HANDLES; i++)
        if (handles[i].kind == H_CONTEXT && handles[i].host == tls_applied)
        {
            if (!(handles[i].strings_logged & (1u << bit)))
            {
                handles[i].strings_logged |= 1u << bit;
                id = id_of( &handles[i] );
            }
            break;
        }
    pthread_mutex_unlock( &lock );
    if (id) iom_log( LOG_PREFIX, "alGetString(%s) in context %#x -> \"%.400s\"", names[bit], id, s );
}

/* ---------------------------------------------------------------- round 6 item 10 */

#define OA_GEN_LINES 32

/* the first 32 alGenSources/alGenBuffers calls: the count and the names they got */
static void log_gen( uint32_t func, ALsizei n, const ALuint *ids )
{
    char list[120];
    size_t len = 0;
    ALsizei i;

    if (__atomic_fetch_add( &gen_lines, 1, __ATOMIC_RELAXED ) >= OA_GEN_LINES) return;
    list[0] = 0;
    for (i = 0; ids && i < n && i < 8; i++)
        len += (size_t)snprintf( list + len, sizeof(list) - len, "%s%u", i ? " " : "", ids[i] );
    if (n > 8) snprintf( list + len, sizeof(list) - len, " ..." );
    iom_log( LOG_PREFIX, "%s(%d) -> %s", oa_info[func].name, (int)n, n > 0 && ids ? list : "nothing" );
}

static const char *alc_param_name( ALCenum p, char *buf, size_t size )
{
    switch (p)
    {
    case 0x1000: return "ALC_MAJOR_VERSION";
    case 0x1001: return "ALC_MINOR_VERSION";
    case 0x1002: return "ALC_ATTRIBUTES_SIZE";
    case 0x1003: return "ALC_ALL_ATTRIBUTES";
    case 0x1004: return "ALC_DEFAULT_DEVICE_SPECIFIER";
    case 0x1005: return "ALC_DEVICE_SPECIFIER";
    case 0x1006: return "ALC_EXTENSIONS";
    case 0x1007: return "ALC_FREQUENCY";
    case 0x1008: return "ALC_REFRESH";
    case 0x1009: return "ALC_SYNC";
    case 0x1010: return "ALC_MONO_SOURCES";
    case 0x1011: return "ALC_STEREO_SOURCES";
    case 0x1012: return "ALC_DEFAULT_ALL_DEVICES_SPECIFIER";
    case 0x1013: return "ALC_ALL_DEVICES_SPECIFIER";
    case 0x0310: return "ALC_CAPTURE_DEVICE_SPECIFIER";
    case 0x0311: return "ALC_CAPTURE_DEFAULT_DEVICE_SPECIFIER";
    case 0x0312: return "ALC_CAPTURE_SAMPLES";
    case 0x20001: return "ALC_EFX_MAJOR_VERSION";
    case 0x20002: return "ALC_EFX_MINOR_VERSION";
    case 0x20003: return "ALC_MAX_AUXILIARY_SENDS";
    }
    snprintf( buf, size, "%#x", (unsigned int)p );
    return buf;
}

/* alcGetString's answer, once per parameter (with or without a device), when it was copied */
static void log_alc_string( const uint64_t *a, uint64_t need )
{
    const char *s = A_P(2);
    char key[64], name[16], answer[160];
    size_t i, len = 0;

    if (!s || !need || a[3] < need) return;   /* the size step, or a buffer too small */
    snprintf( key, sizeof(key), "%s%s", alc_param_name( A_I(1), name, sizeof(name) ), a[0] ? "" : ", no device" );
    answer[len++] = '"';
    for (i = 0; i + 1 < need && len < sizeof(answer) - 6; i++)   /* a list's NULs as " | " */
    {
        if (s[i]) answer[len++] = s[i];
        else if (s[i + 1]) len += (size_t)snprintf( answer + len, sizeof(answer) - len, "\" | \"" );
    }
    snprintf( answer + len, sizeof(answer) - len, "%s\"", i + 1 < need ? "..." : "" );
    log_query( OAF_alcGetString, key, answer );
}

/* alcGetIntegerv's answer, once per parameter */
static void log_alc_integer( const uint64_t *a )
{
    const ALCint *v = A_P(3);
    ALCsizei n = A_I(2), i;
    char name[16], answer[120];
    size_t len = 0;

    if (!v || n <= 0) return;
    /* one value, except the attribute list: a program may pass a byte count as the size (the
     * first device log showed "ALC_MAJOR_VERSION -> 1 0 65538 ..."), and only the first is an answer */
    if (A_I(1) != 0x1003 /* ALC_ALL_ATTRIBUTES */) n = 1;
    for (i = 0; i < n && i < 12 && len < sizeof(answer) - 16; i++)
        len += (size_t)snprintf( answer + len, sizeof(answer) - len, "%s%d", i ? " " : "", (int)v[i] );
    if (n > 12) snprintf( answer + len, sizeof(answer) - len, " ..." );
    log_query( OAF_alcGetIntegerv, alc_param_name( A_I(1), name, sizeof(name) ), answer );
}

/* ---------------------------------------------------------------- device report 2026-12-04 */

/* What a program did before it closed a device: the last 16 al* calls (any thread) and how many
 * of each function since the last alcOpenDevice, logged at the first 8 alcCloseDevice calls. A
 * program that probes OpenAL and then drops it shows here what it checked last. */
#define OA_RECENT 16
#define OA_CLOSE_DUMPS 8
static struct { uint32_t func; uint64_t a0, a1, ret; int has_out; uint32_t out; unsigned int tid; } recent[OA_RECENT];
static volatile uint32_t recent_next;
static volatile uint32_t func_counts[OAF_COUNT];
static int close_dumps;   /* lock held */

/* OpenAL Soft's device clock (ALC_SOFT_device_clock: ns of audio its mixer produced), -1 when not
 * available. alcGetInteger64vSOFT is taken from alcGetProcAddress once. */
typedef void (*oa_get_int64_fn)( ALCdevice *device, ALCenum param, ALCsizei size, int64_t *values );
static oa_get_int64_fn get_int64;
static pthread_once_t get_int64_once = PTHREAD_ONCE_INIT;

static void get_int64_init( void )
{
    if (oa_api->alcGetProcAddress)
        get_int64 = (oa_get_int64_fn)oa_api->alcGetProcAddress( NULL, "alcGetInteger64vSOFT" );
}

static int64_t device_clock_ns( ALCdevice *device )
{
    int64_t v = -1;

    pthread_once( &get_int64_once, get_int64_init );
    if (!get_int64 || !device) return -1;
    get_int64( device, 0x1600 /* ALC_DEVICE_CLOCK_SOFT */, 1, &v );
    return v;
}

/* Each thread that makes al* calls gets a number, and its end is logged (the first 16) with its
 * count and last call: a program thread that ends early shows what it did. */
#define OA_THREAD_LINES 16
struct oa_thread
{
    unsigned int id;
    uint64_t calls;
    uint32_t last_func;
    uint64_t last_a0, last_a1, last_ret;
};
static pthread_key_t thread_key;
static pthread_once_t thread_key_once = PTHREAD_ONCE_INIT;
static volatile int32_t thread_ids, thread_lines;

static void thread_end( void *p )
{
    struct oa_thread *t = p;

    if (t->calls && __atomic_fetch_add( &thread_lines, 1, __ATOMIC_RELAXED ) < OA_THREAD_LINES)
        iom_log( LOG_PREFIX, "thread t%u ended after %llu al calls; its last: %s(%#llx, %#llx) -> %#llx", t->id,
                 (unsigned long long)t->calls, oa_info[t->last_func].name, (unsigned long long)t->last_a0,
                 (unsigned long long)t->last_a1, (unsigned long long)t->last_ret );
    free( t );
}

static void thread_key_init( void )
{
    pthread_key_create( &thread_key, thread_end );
}

/* the calling thread's number, after counting this call (0 when it can't be kept) */
static unsigned int this_thread( uint32_t func, const uint64_t *a, uint64_t ret )
{
    struct oa_thread *t;

    pthread_once( &thread_key_once, thread_key_init );
    if (!(t = pthread_getspecific( thread_key )))
    {
        if (!(t = calloc( 1, sizeof(*t) ))) return 0;
        t->id = (unsigned int)__atomic_add_fetch( &thread_ids, 1, __ATOMIC_RELAXED );
        pthread_setspecific( thread_key, t );
    }
    t->calls++;
    t->last_func = func;
    t->last_a0 = a[0];
    t->last_a1 = a[1];
    t->last_ret = ret;
    return t->id;
}

/* the first 64 alGet* answers while a device is open (counted again at each alcOpenDevice) */
#define OA_GETTER_LINES 64
static volatile int32_t getter_lines;

static const char *al_param_name( int32_t p )
{
    switch (p)
    {
    case 0x1001: return "AL_CONE_INNER_ANGLE";
    case 0x1002: return "AL_CONE_OUTER_ANGLE";
    case 0x1003: return "AL_PITCH";
    case 0x1004: return "AL_POSITION";
    case 0x1005: return "AL_DIRECTION";
    case 0x1006: return "AL_VELOCITY";
    case 0x1007: return "AL_LOOPING";
    case 0x1009: return "AL_BUFFER";
    case 0x100A: return "AL_GAIN";
    case 0x100D: return "AL_MIN_GAIN";
    case 0x100E: return "AL_MAX_GAIN";
    case 0x100F: return "AL_ORIENTATION";
    case 0x1010: return "AL_SOURCE_STATE";
    case 0x1015: return "AL_BUFFERS_QUEUED";
    case 0x1016: return "AL_BUFFERS_PROCESSED";
    case 0x1020: return "AL_REFERENCE_DISTANCE";
    case 0x1021: return "AL_ROLLOFF_FACTOR";
    case 0x1022: return "AL_CONE_OUTER_GAIN";
    case 0x1023: return "AL_MAX_DISTANCE";
    case 0x1024: return "AL_SEC_OFFSET";
    case 0x1025: return "AL_SAMPLE_OFFSET";
    case 0x1026: return "AL_BYTE_OFFSET";
    case 0x1027: return "AL_SOURCE_TYPE";
    case 0x2001: return "AL_FREQUENCY";
    case 0x2002: return "AL_BITS";
    case 0x2003: return "AL_CHANNELS";
    case 0x2004: return "AL_SIZE";
    case 0xC000: return "AL_DOPPLER_FACTOR";
    case 0xC001: return "AL_DOPPLER_VELOCITY";
    case 0xC003: return "AL_SPEED_OF_SOUND";
    case 0xD000: return "AL_DISTANCE_MODEL";
    }
    return NULL;
}

static void log_getter( uint32_t func, const uint64_t *a, uint32_t value )
{
    const char *name = oa_info[func].name;
    /* source, buffer, effect, filter and slot getters: (object, parameter, ...); the others: (parameter, ...) */
    int object = !strncmp( name, "alGetSource", 11 ) || !strncmp( name, "alGetBuffer", 11 ) ||
                 !strncmp( name, "alGetEffect", 11 ) || !strncmp( name, "alGetFilter", 11 ) ||
                 !strncmp( name, "alGetAuxiliary", 14 );
    int32_t param = (int32_t)(object ? a[1] : a[0]);
    const char *pname = al_param_name( param );
    char obj[32];

    if (__atomic_fetch_add( &getter_lines, 1, __ATOMIC_RELAXED ) >= OA_GETTER_LINES) return;
    if (object) snprintf( obj, sizeof(obj), "%u, ", (unsigned int)a[0] );
    else obj[0] = 0;
    iom_log( LOG_PREFIX, "%s(%s%s%s%#x) -> %#x", name, obj, pname ? pname : "", pname ? " " : "",
             (unsigned int)param, value );
}

static void record_al_call( uint32_t func, const uint64_t *a, uint64_t ret )
{
    uint32_t i = __atomic_fetch_add( &recent_next, 1, __ATOMIC_RELAXED ) % OA_RECENT;

    recent[i].func = func;
    recent[i].a0 = a[0];
    recent[i].a1 = a[1];
    recent[i].ret = ret;
    /* an alGet* call: the first word it wrote through its last pointer argument (the answer the
     * program read), e.g. a source state or a buffer property */
    recent[i].has_out = 0;
    if (!strncmp( oa_info[func].name, "alGet", 5 ) && !(oa_info[func].flags & OA_STR) && oa_info[func].ptrmask &&
        func != OAF_alGetEnumValue)   /* its pointer is the name it asks for, not an answer */
    {
        unsigned int k = 31 - (unsigned int)__builtin_clz( oa_info[func].ptrmask );
        const void *p = (const void *)(uintptr_t)a[k];

        if (p)
        {
            memcpy( &recent[i].out, p, 4 );
            recent[i].has_out = 1;
        }
    }
    recent[i].tid = this_thread( func, a, ret );
    if (recent[i].has_out) log_getter( func, a, recent[i].out );
    __atomic_add_fetch( &func_counts[func], 1, __ATOMIC_RELAXED );
}

/* at alcCloseDevice (lock held) */
static void dump_before_close( uint32_t device )
{
    char line[900];   /* a log line holds 1024 bytes: the 16 calls go in two lines of 8 */
    size_t len = 0;
    uint32_t end = __atomic_load_n( &recent_next, __ATOMIC_RELAXED ), first, k, i, best, taken[OAF_COUNT / 32 + 1];
    unsigned int shown, part;

    if (close_dumps >= OA_CLOSE_DUMPS) return;
    close_dumps++;
    first = end > OA_RECENT ? end - OA_RECENT : 0;
    if (first == end) iom_log( LOG_PREFIX, "before alcCloseDevice(%#x), the last al calls: none", device );
    for (part = 0; first + part * 8 < end; part++)
    {
        len = 0;
        for (k = first + part * 8; k < end && k < first + part * 8 + 8 && len < sizeof(line) - 128; k++)
        {
            i = k % OA_RECENT;
            len += (size_t)snprintf( line + len, sizeof(line) - len, "%s%s(%#llx, %#llx) -> %#llx",
                                     k > first + part * 8 ? "; " : "", oa_info[recent[i].func].name,
                                     (unsigned long long)recent[i].a0, (unsigned long long)recent[i].a1,
                                     (unsigned long long)recent[i].ret );
            if (recent[i].has_out)
                len += (size_t)snprintf( line + len, sizeof(line) - len, " [%#x]", recent[i].out );
            len += (size_t)snprintf( line + len, sizeof(line) - len, " t%u", recent[i].tid );
        }
        iom_log( LOG_PREFIX, "before alcCloseDevice(%#x), the last al calls (%u): %s", device, part + 1, line );
    }
    len = 0;

    /* every function called since the device opened, most frequent first (the line's room allowing) */
    memset( taken, 0, sizeof(taken) );
    len = 0;
    for (shown = 0; shown < OAF_COUNT && len < sizeof(line) - 64; shown++)
    {
        uint32_t most = 0;
        best = OAF_COUNT;
        for (i = 0; i < OAF_COUNT; i++)
            if (!(taken[i / 32] & (1u << (i % 32))) && func_counts[i] > most) { most = func_counts[i]; best = i; }
        if (best == OAF_COUNT) break;
        taken[best / 32] |= 1u << (best % 32);
        len += (size_t)snprintf( line + len, sizeof(line) - len, "%s%s %u", shown ? ", " : "", oa_info[best].name, most );
    }
    iom_log( LOG_PREFIX, "al calls since the device opened, by function: %s", len ? line : "none" );

    /* whether OpenAL Soft's output consumed anything while it was open (its own device clock) */
    {
        struct oa_handle *h = handle_get( device, H_DEVICE );
        int64_t now = h ? device_clock_ns( h->host ) : -1;

        if (h && now >= 0 && h->clock_at_open >= 0)
            iom_log( LOG_PREFIX, "device %#x: its clock advanced %lld ms in the %llu ms it was open", device,
                     (long long)((now - h->clock_at_open) / 1000000), (unsigned long long)((oa_clock() - h->wall_at_open) / 1000000) );
        else iom_log( LOG_PREFIX, "device %#x: its clock isn't available", device );
    }
}

/* A program read AL_BUFFERS_PROCESSED and got 0 (the first 8 times): is the source playing, how
 * many buffers are queued, where is it, and is the device's clock moving? (al call path) */
#define OA_PROCESSED_LINES 8
static volatile int32_t processed_lines;

static void log_processed_zero( ALuint source )
{
    const struct oa_api *api = oa_api;
    ALint state = 0, queued = 0, offset = 0;
    int64_t clock = -1, at_open = -1;
    uint64_t wall = 0, now = oa_clock();
    unsigned int i;

    if (__atomic_fetch_add( &processed_lines, 1, __ATOMIC_RELAXED ) >= OA_PROCESSED_LINES) return;
    if (!api->alIsSource || !api->alGetSourcei || !api->alIsSource( source ))   /* no error left for the program */
    {
        iom_log( LOG_PREFIX, "AL_BUFFERS_PROCESSED 0 on %u, not a source", source );
        return;
    }
    api->alGetSourcei( source, 0x1010, &state );    /* AL_SOURCE_STATE */
    api->alGetSourcei( source, 0x1015, &queued );   /* AL_BUFFERS_QUEUED */
    api->alGetSourcei( source, 0x1025, &offset );   /* AL_SAMPLE_OFFSET */
    pthread_mutex_lock( &lock );
    for (i = 0; i < OA_MAX_HANDLES; i++)
        if (handles[i].kind == H_CONTEXT && handles[i].host == tls_applied)
        {
            struct oa_handle *d = handle_get( handles[i].device, H_DEVICE );
            if (d)
            {
                clock = device_clock_ns( d->host );
                at_open = d->clock_at_open;
                wall = d->wall_at_open;
            }
            break;
        }
    pthread_mutex_unlock( &lock );
    iom_log( LOG_PREFIX, "AL_BUFFERS_PROCESSED 0 on %u: state %#x (%s), %d queued, sample offset %d; device clock "
             "%s%lld ms in %llu ms since it opened", source, (unsigned int)state,
             state == 0x1012 ? "playing" : state == 0x1011 ? "initial" : state == 0x1013 ? "paused" :
             state == 0x1014 ? "stopped" : "?", queued, offset, clock < 0 || at_open < 0 ? "not available, " : "+",
             clock < 0 || at_open < 0 ? 0ll : (long long)((clock - at_open) / 1000000),
             (unsigned long long)(wall ? (now - wall) / 1000000 : 0) );
}

/* the al* calls and alSourcePlay(v) of the last 10 s, while there are any */
static void count_al_call( uint32_t func )
{
    uint64_t now = oa_clock(), start = __atomic_load_n( &period_start, __ATOMIC_RELAXED );

    if (func != OAF_alGetError) tls_last_al = func;
    __atomic_add_fetch( &al_calls, 1, __ATOMIC_RELAXED );
    __atomic_add_fetch( &al_total, 1, __ATOMIC_RELAXED );
    if (func == OAF_alSourcePlay || func == OAF_alSourcePlayv) __atomic_add_fetch( &play_calls, 1, __ATOMIC_RELAXED );
    if (!start)
    {
        __atomic_compare_exchange_n( &period_start, &start, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED );
        return;
    }
    if (now - start < OA_PERIOD_NS ||
        !__atomic_compare_exchange_n( &period_start, &start, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED ))
        return;
    iom_log( LOG_PREFIX, "last %.1f s: %llu al calls, %llu alSourcePlay", (now - start) / 1e9,
             (unsigned long long)__atomic_exchange_n( &al_calls, 0, __ATOMIC_RELAXED ),
             (unsigned long long)__atomic_exchange_n( &play_calls, 0, __ATOMIC_RELAXED ) );
}

/* the ALC calls and strings: their handles, current contexts and lists (lock held) */
static uint64_t alc_call( uint32_t func, const uint64_t *a, const void *peb )
{
    const struct oa_api *api = oa_api;
    struct oa_handle *h;
    struct oa_proc *p;
    ALCdevice *dev;
    void *host;
    uint32_t id;

    switch (func)
    {
    case OAF_alcOpenDevice:
        if (!(dev = open_device( A_P(0) ))) return 0;
        if (!(id = handle_alloc( H_DEVICE, dev, peb )))
        {
            api->alcCloseDevice( dev );
            return 0;
        }
        if (app_inactive) api->alcDevicePauseSOFT( dev );
        log_device_open( peb, dev );
        handle_get( id, H_DEVICE )->al_at_open = __atomic_load_n( &al_total, __ATOMIC_RELAXED );
        memset( (void *)func_counts, 0, sizeof(func_counts) );   /* device report 2026-12-04: counts since this open */
        __atomic_store_n( &getter_lines, 0, __ATOMIC_RELAXED );   /* and 64 more getter answers */
        {
            struct oa_handle *opened = handle_get( id, H_DEVICE );
            opened->clock_at_open = device_clock_ns( dev );   /* is its output pulling? (dump_before_close) */
            opened->wall_at_open = oa_clock();
        }
        return id;
    case OAF_alcCloseDevice:
        if (!(h = handle_get( (uint32_t)a[0], H_DEVICE ))) return api->alcCloseDevice( NULL );
        closed_al_calls = __atomic_load_n( &al_total, __ATOMIC_RELAXED ) - h->al_at_open;   /* for the log */
        dump_before_close( (uint32_t)a[0] );   /* device report 2026-12-04 */
        if (!api->alcCloseDevice( h->host )) return ALC_FALSE;   /* contexts left */
        h->kind = H_FREE;
        return ALC_TRUE;
    case OAF_alcCreateContext:
    {
        ALCcontext *ctx;
        uint32_t dev_id = (uint32_t)a[0];

        if (!(ctx = api->alcCreateContext( host_of( dev_id, H_DEVICE ), A_P(1) ))) return 0;
        if (!(id = handle_alloc( H_CONTEXT, ctx, peb )))
        {
            api->alcDestroyContext( ctx );
            return 0;
        }
        handle_get( id, H_CONTEXT )->device = dev_id;
        return id;
    }
    case OAF_alcDestroyContext:
        if (!(h = handle_get( (uint32_t)a[0], H_CONTEXT ))) return 0;
        id = id_of( h );
        if ((p = proc_get( peb, 0 )) && p->current == id) p->current = 0;
        if (tls_override_set && tls_override == id) tls_override_set = 0;
        if (tls_applied == h->host)
        {
            api->alcSetThreadContext( NULL );
            tls_applied = NULL;
        }
        api->alcDestroyContext( h->host );
        h->kind = H_FREE;
        return 0;
    case OAF_alcMakeContextCurrent:
        id = (uint32_t)a[0];
        if (id && !handle_get( id, H_CONTEXT )) return ALC_FALSE;
        if (!(p = proc_get( peb, 1 ))) return ALC_FALSE;
        p->current = id;
        tls_override_set = 0;   /* as ALC_EXT_thread_local_context: the thread's context is released */
        return ALC_TRUE;
    case OAF_alcGetCurrentContext:
        if (tls_override_set) return tls_override;
        return (p = proc_get( peb, 0 )) ? p->current : 0;
    case OAF_alcSetThreadContext:
        id = (uint32_t)a[0];
        if (id && !handle_get( id, H_CONTEXT )) return ALC_FALSE;
        tls_override = id;
        tls_override_set = id != 0;
        return ALC_TRUE;
    case OAF_alcGetThreadContext:
        return tls_override_set ? tls_override : 0;
    case OAF_alcGetContextsDevice:
        return (h = handle_get( (uint32_t)a[0], H_CONTEXT )) ? h->device : 0;
    case OAF_alcProcessContext:
        if ((host = host_of( (uint32_t)a[0], H_CONTEXT ))) api->alcProcessContext( host );
        return 0;
    case OAF_alcSuspendContext:
        if ((host = host_of( (uint32_t)a[0], H_CONTEXT ))) api->alcSuspendContext( host );
        return 0;
    case OAF_alcGetError:
    {
        /* an error the call log read first is still the program's (round 6 item 9) */
        ALCenum *pending = alc_pending( (uint32_t)a[0] ), e;

        if (pending && (e = *pending))
        {
            *pending = 0;
            return (uint64_t)(uint32_t)e;
        }
        return (uint64_t)(uint32_t)api->alcGetError( host_of( (uint32_t)a[0], H_DEVICE ) );
    }
    case OAF_alcIsExtensionPresent:
        if (A_P(1) && extension_hidden( A_P(1), strlen( A_P(1) ) )) return ALC_FALSE;
        return (uint8_t)api->alcIsExtensionPresent( host_of( (uint32_t)a[0], H_DEVICE ), A_P(1) );
    case OAF_alcGetEnumValue:
        return (uint64_t)(uint32_t)api->alcGetEnumValue( host_of( (uint32_t)a[0], H_DEVICE ), A_P(1) );
    case OAF_alcGetIntegerv:
        api->alcGetIntegerv( host_of( (uint32_t)a[0], H_DEVICE ), A_I(1), A_I(2), A_P(3) );
        return 0;
    case OAF_alcDevicePauseSOFT:
        if ((h = handle_get( (uint32_t)a[0], H_DEVICE )))
        {
            h->game_paused = 1;
            api->alcDevicePauseSOFT( h->host );
        }
        return 0;
    case OAF_alcDeviceResumeSOFT:
        if ((h = handle_get( (uint32_t)a[0], H_DEVICE )))
        {
            h->game_paused = 0;
            if (!app_inactive) api->alcDeviceResumeSOFT( h->host );   /* held while the app is inactive */
        }
        return 0;
    case OAF_alcResetDeviceSOFT:
        return (uint8_t)api->alcResetDeviceSOFT( host_of( (uint32_t)a[0], H_DEVICE ), A_P(1) );
    case OAF_alcGetString:
    {
        ALCenum param = A_I(1);
        int no_device = !a[0];
        const char *s;
        char *filtered;
        uint64_t need;

        dev = host_of( (uint32_t)a[0], H_DEVICE );
        if (param == ALC_CAPTURE_DEVICE_SPECIFIER) return put_string( "\0", no_device, a[2], a[3] );
        if (param == ALC_CAPTURE_DEFAULT_DEVICE_SPECIFIER) return put_string( "", 0, a[2], a[3] );
        s = api->alcGetString( dev, param );
        if (s && param == ALC_EXTENSIONS && (filtered = filter_extensions( s )))
        {
            need = put_string( filtered, 0, a[2], a[3] );
            free( filtered );
            return need;
        }
        return put_string( s, no_device && (param == ALC_DEVICE_SPECIFIER || param == ALC_ALL_DEVICES_SPECIFIER),
                           a[2], a[3] );
    }
    case OAF_alcGetStringiSOFT:
        return put_string( api->alcGetStringiSOFT( host_of( (uint32_t)a[0], H_DEVICE ), A_I(1), A_I(2) ), 0,
                           a[3], a[4] );
    }
    return 0;
}

#define EFX_CASES(Obj, Objs) \
    case OAF_alGen##Objs: api->alGen##Objs( A_I(0), A_P(1) ); break; \
    case OAF_alDelete##Objs: api->alDelete##Objs( A_I(0), A_P(1) ); break; \
    case OAF_alIs##Obj: return (uint8_t)api->alIs##Obj( A_U(0) ); \
    case OAF_al##Obj##i: api->al##Obj##i( A_U(0), A_I(1), A_I(2) ); break; \
    case OAF_al##Obj##iv: api->al##Obj##iv( A_U(0), A_I(1), A_P(2) ); break; \
    case OAF_al##Obj##f: api->al##Obj##f( A_U(0), A_I(1), A_F(2) ); break; \
    case OAF_al##Obj##fv: api->al##Obj##fv( A_U(0), A_I(1), A_P(2) ); break; \
    case OAF_alGet##Obj##i: api->alGet##Obj##i( A_U(0), A_I(1), A_P(2) ); break; \
    case OAF_alGet##Obj##iv: api->alGet##Obj##iv( A_U(0), A_I(1), A_P(2) ); break; \
    case OAF_alGet##Obj##f: api->alGet##Obj##f( A_U(0), A_I(1), A_P(2) ); break; \
    case OAF_alGet##Obj##fv: api->alGet##Obj##fv( A_U(0), A_I(1), A_P(2) ); break;

/* the al* calls, with the context applied */
static uint64_t al_call( uint32_t func, const uint64_t *a )
{
    const struct oa_api *api = oa_api;

    switch ((enum openal32_func)func)
    {
    case OAF_alEnable: api->alEnable( A_I(0) ); break;
    case OAF_alDisable: api->alDisable( A_I(0) ); break;
    case OAF_alIsEnabled: return (uint8_t)api->alIsEnabled( A_I(0) );
    case OAF_alGetString:
    {
        const char *s = api->alGetString( A_I(0) );
        char *filtered;
        uint64_t need;

        if (s && A_I(0) == AL_EXTENSIONS && (filtered = filter_extensions( s )))
        {
            need = put_string( filtered, 0, a[1], a[2] );
            free( filtered );
            return need;
        }
        return put_string( s, 0, a[1], a[2] );
    }
    case OAF_alGetBooleanv: api->alGetBooleanv( A_I(0), A_P(1) ); break;
    case OAF_alGetIntegerv: api->alGetIntegerv( A_I(0), A_P(1) ); break;
    case OAF_alGetFloatv: api->alGetFloatv( A_I(0), A_P(1) ); break;
    case OAF_alGetDoublev: api->alGetDoublev( A_I(0), A_P(1) ); break;
    case OAF_alGetBoolean: return (uint8_t)api->alGetBoolean( A_I(0) );
    case OAF_alGetInteger: return (uint64_t)(uint32_t)api->alGetInteger( A_I(0) );
    case OAF_alGetFloat: return float_bits( api->alGetFloat( A_I(0) ) );
    case OAF_alGetDouble: return double_bits( api->alGetDouble( A_I(0) ) );
    case OAF_alGetError:
    {
        ALenum e = api->alGetError();
        if (e) log_al_error( e );
        if (tls_after_eax) log_after_eax( e );
        return (uint64_t)(uint32_t)e;
    }
    case OAF_alIsExtensionPresent:
        if (A_P(0) && extension_hidden( A_P(0), strlen( A_P(0) ) )) return 0;
        return (uint8_t)api->alIsExtensionPresent( A_P(0) );
    case OAF_alGetEnumValue: return (uint64_t)(uint32_t)api->alGetEnumValue( A_P(0) );
    case OAF_alListenerf: api->alListenerf( A_I(0), A_F(1) ); break;
    case OAF_alListener3f: api->alListener3f( A_I(0), A_F(1), A_F(2), A_F(3) ); break;
    case OAF_alListenerfv: api->alListenerfv( A_I(0), A_P(1) ); break;
    case OAF_alListeneri: api->alListeneri( A_I(0), A_I(1) ); break;
    case OAF_alListener3i: api->alListener3i( A_I(0), A_I(1), A_I(2), A_I(3) ); break;
    case OAF_alListeneriv: api->alListeneriv( A_I(0), A_P(1) ); break;
    case OAF_alGetListenerf: api->alGetListenerf( A_I(0), A_P(1) ); break;
    case OAF_alGetListener3f: api->alGetListener3f( A_I(0), A_P(1), A_P(2), A_P(3) ); break;
    case OAF_alGetListenerfv: api->alGetListenerfv( A_I(0), A_P(1) ); break;
    case OAF_alGetListeneri: api->alGetListeneri( A_I(0), A_P(1) ); break;
    case OAF_alGetListener3i: api->alGetListener3i( A_I(0), A_P(1), A_P(2), A_P(3) ); break;
    case OAF_alGetListeneriv: api->alGetListeneriv( A_I(0), A_P(1) ); break;
    case OAF_alGenSources: api->alGenSources( A_I(0), A_P(1) ); log_gen( func, A_I(0), A_P(1) ); break;
    case OAF_alDeleteSources: api->alDeleteSources( A_I(0), A_P(1) ); break;
    case OAF_alIsSource: return (uint8_t)api->alIsSource( A_U(0) );
    case OAF_alSourcef: api->alSourcef( A_U(0), A_I(1), A_F(2) ); break;
    case OAF_alSource3f: api->alSource3f( A_U(0), A_I(1), A_F(2), A_F(3), A_F(4) ); break;
    case OAF_alSourcefv: api->alSourcefv( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alSourcei: api->alSourcei( A_U(0), A_I(1), A_I(2) ); break;
    case OAF_alSource3i: api->alSource3i( A_U(0), A_I(1), A_I(2), A_I(3), A_I(4) ); break;
    case OAF_alSourceiv: api->alSourceiv( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alGetSourcef: api->alGetSourcef( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alGetSource3f: api->alGetSource3f( A_U(0), A_I(1), A_P(2), A_P(3), A_P(4) ); break;
    case OAF_alGetSourcefv: api->alGetSourcefv( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alGetSourcei: api->alGetSourcei( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alGetSource3i: api->alGetSource3i( A_U(0), A_I(1), A_P(2), A_P(3), A_P(4) ); break;
    case OAF_alGetSourceiv: api->alGetSourceiv( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alSourcePlayv: api->alSourcePlayv( A_I(0), A_P(1) ); break;
    case OAF_alSourceStopv: api->alSourceStopv( A_I(0), A_P(1) ); break;
    case OAF_alSourceRewindv: api->alSourceRewindv( A_I(0), A_P(1) ); break;
    case OAF_alSourcePausev: api->alSourcePausev( A_I(0), A_P(1) ); break;
    case OAF_alSourcePlay: api->alSourcePlay( A_U(0) ); break;
    case OAF_alSourceStop: api->alSourceStop( A_U(0) ); break;
    case OAF_alSourceRewind: api->alSourceRewind( A_U(0) ); break;
    case OAF_alSourcePause: api->alSourcePause( A_U(0) ); break;
    case OAF_alSourceQueueBuffers: api->alSourceQueueBuffers( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alSourceUnqueueBuffers: api->alSourceUnqueueBuffers( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alGenBuffers: api->alGenBuffers( A_I(0), A_P(1) ); log_gen( func, A_I(0), A_P(1) ); break;
    case OAF_alDeleteBuffers: api->alDeleteBuffers( A_I(0), A_P(1) ); break;
    case OAF_alIsBuffer: return (uint8_t)api->alIsBuffer( A_U(0) );
    case OAF_alBufferData: api->alBufferData( A_U(0), A_I(1), A_P(2), A_I(3), A_I(4) ); break;
    case OAF_alBufferf: api->alBufferf( A_U(0), A_I(1), A_F(2) ); break;
    case OAF_alBuffer3f: api->alBuffer3f( A_U(0), A_I(1), A_F(2), A_F(3), A_F(4) ); break;
    case OAF_alBufferfv: api->alBufferfv( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alBufferi: api->alBufferi( A_U(0), A_I(1), A_I(2) ); break;
    case OAF_alBuffer3i: api->alBuffer3i( A_U(0), A_I(1), A_I(2), A_I(3), A_I(4) ); break;
    case OAF_alBufferiv: api->alBufferiv( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alGetBufferf: api->alGetBufferf( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alGetBuffer3f: api->alGetBuffer3f( A_U(0), A_I(1), A_P(2), A_P(3), A_P(4) ); break;
    case OAF_alGetBufferfv: api->alGetBufferfv( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alGetBufferi: api->alGetBufferi( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alGetBuffer3i: api->alGetBuffer3i( A_U(0), A_I(1), A_P(2), A_P(3), A_P(4) ); break;
    case OAF_alGetBufferiv: api->alGetBufferiv( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alDopplerFactor: api->alDopplerFactor( A_F(0) ); break;
    case OAF_alDopplerVelocity: api->alDopplerVelocity( A_F(0) ); break;
    case OAF_alSpeedOfSound: api->alSpeedOfSound( A_F(0) ); break;
    case OAF_alDistanceModel: api->alDistanceModel( A_I(0) ); break;
    EFX_CASES(Effect, Effects)
    EFX_CASES(Filter, Filters)
    EFX_CASES(AuxiliaryEffectSlot, AuxiliaryEffectSlots)
    case OAF_alDeferUpdatesSOFT: api->alDeferUpdatesSOFT(); break;
    case OAF_alProcessUpdatesSOFT: api->alProcessUpdatesSOFT(); break;
    case OAF_alGetStringiSOFT: return put_string( api->alGetStringiSOFT( A_I(0), A_I(1) ), 0, a[2], a[3] );
    case OAF_alSourcedSOFT: api->alSourcedSOFT( A_U(0), A_I(1), A_D(2) ); break;
    case OAF_alSource3dSOFT: api->alSource3dSOFT( A_U(0), A_I(1), A_D(2), A_D(3), A_D(4) ); break;
    case OAF_alSourcedvSOFT: api->alSourcedvSOFT( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alGetSourcedSOFT: api->alGetSourcedSOFT( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alGetSource3dSOFT: api->alGetSource3dSOFT( A_U(0), A_I(1), A_P(2), A_P(3), A_P(4) ); break;
    case OAF_alGetSourcedvSOFT: api->alGetSourcedvSOFT( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alSourcei64SOFT: api->alSourcei64SOFT( A_U(0), A_I(1), A_L(2) ); break;
    case OAF_alSource3i64SOFT: api->alSource3i64SOFT( A_U(0), A_I(1), A_L(2), A_L(3), A_L(4) ); break;
    case OAF_alSourcei64vSOFT: api->alSourcei64vSOFT( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alGetSourcei64SOFT: api->alGetSourcei64SOFT( A_U(0), A_I(1), A_P(2) ); break;
    case OAF_alGetSource3i64SOFT: api->alGetSource3i64SOFT( A_U(0), A_I(1), A_P(2), A_P(3), A_P(4) ); break;
    case OAF_alGetSourcei64vSOFT: api->alGetSourcei64vSOFT( A_U(0), A_I(1), A_P(2) ); break;
    /* EAX (round 6 items 10, 11): looked up at the first use; without it, "no EAX" */
    case OAF_EAXSet:
    case OAF_EAXGet:
        if (!eax_lookup()) return AL_INVALID_OPERATION_VALUE;
        return (uint64_t)(uint32_t)eax_call( func, a );   /* the value translated (item 12) */
    case OAF_EAXSetBufferMode:
        if (!eax_has( "EAXSetBufferMode" )) return 0;
        return (uint8_t)eax.set_buffer_mode( A_I(0), A_P(1), A_I(2) );
    case OAF_EAXGetBufferMode:
        if (!eax_has( "EAXGetBufferMode" )) return 0;
        return (uint64_t)(uint32_t)eax.get_buffer_mode( A_U(0), A_P(1) );
    default: break;   /* the ALC, PE-only and unsupported entries never come here */
    }
    return 0;
}

static oa_status openal_call( struct openal32_call_params *params, int wow64 )
{
    uint32_t func = params->func;
    uint64_t a[OPENAL32_MAX_ARGS];
    const void *peb = ios_current_peb();
    unsigned int i;

    if (func >= OAF_COUNT) return (oa_status)0xc000000d;   /* STATUS_INVALID_PARAMETER */
    pthread_once( &hook_once, register_hook );
    memcpy( a, params->args, sizeof(a) );
    if (wow64)
        for (i = 0; i < OPENAL32_MAX_ARGS; i++)
            if (oa_info[func].ptrmask & (1u << i)) a[i] = (uint64_t)(uintptr_t)iom_guest_ptr( (uint32_t)a[i] );

    params->ret = 0;
    if (oa_info[func].flags & OA_PE)
    {
        /* the PE side looked in its own exports and tells: name, found. It keeps the answer
         * when this returns 1; an EAX name is found only when OpenAL Soft has EAX (item 11). */
        const char *name = func == OAF_alGetProcAddress ? A_P(0) : A_P(1);
        int found = !!(func == OAF_alGetProcAddress ? a[1] : a[2]);

        if (found && eax_name( name ) && !eax_has( name )) found = 0;
        log_query( func, name, found ? "found" : "not found" );
        params->ret = found;
        return 0;
    }
    if (oa_info[func].flags & OA_UNSUP)
    {
        log_unsupported( func );
        return 0;
    }
    if (oa_info[func].flags & OA_CTX)
    {
        apply_context( peb );
        params->ret = al_call( func, a );
        count_al_call( func );
        record_al_call( func, a, params->ret );   /* device report 2026-12-04 */
        if (func == OAF_alIsExtensionPresent) log_query( func, A_P(0), params->ret ? "1" : "0" );
        else if (func == OAF_alGetString) log_al_string( a, params->ret );   /* round 6 item 12 */
        else if (func == OAF_alGetEnumValue)   /* device report: the name asked for and its value */
        {
            char value[16];
            snprintf( value, sizeof(value), "%#x", (unsigned int)params->ret );
            log_query( func, A_P(0), value );
        }
        else if (func == OAF_alGetSourcei && A_I(1) == 0x1016 /* AL_BUFFERS_PROCESSED */ && A_P(2) &&
                 !*(const ALint *)A_P(2))
            log_processed_zero( A_U(0) );
        else if (func == OAF_EAXSet || func == OAF_EAXGet) log_eax( func, a, params->ret );
        return 0;
    }
    pthread_mutex_lock( &lock );
    params->ret = alc_call( func, a, peb );
    log_lifecycle( func, a, params->ret );
    pthread_mutex_unlock( &lock );
    if (func == OAF_alcIsExtensionPresent) log_query( func, A_P(1), params->ret ? "1" : "0" );
    else if (func == OAF_alcGetString) log_alc_string( a, params->ret );   /* round 6 item 10 */
    else if (func == OAF_alcGetIntegerv) log_alc_integer( a );
    return 0;
}

static oa_status openal_call64( void *args )
{
    return openal_call( args, 0 );
}

static oa_status openal_call32( void *args )
{
    return openal_call( args, 1 );
}

__attribute__((used, visibility("default"))) const oa_unixlib_entry openal32_unix_call_funcs[] =
{
    [unix_openal32_call] = openal_call64,
};
__attribute__((used, visibility("default"))) const oa_unixlib_entry openal32_unix_call_wow64_funcs[] =
{
    [unix_openal32_call] = openal_call32,
};
_Static_assert( sizeof(openal32_unix_call_funcs) / sizeof(openal32_unix_call_funcs[0]) == unix_openal32_funcs_count,
                "openal32_unix_call_funcs" );
