// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 14 round 4: the unix side of openal32.dll (openal-unix/openal_unix.c) against a fake
// OpenAL Soft: the argument translation of alBufferData, alSourcefv and alcCreateContext's
// attribute list for 64- and 32-bit callers, device and context ids, the per-process current
// context, the two-step strings and extension filtering, the "unsupported" and "device opened"
// logs, the app-inactive pause, and the pseudo-process end hook.

#include <pthread.h>
#include <stdint.h>
#include <string.h>

#include "check.h"
#include "openal_api.h"
#include "test_stubs.h"
#include "unixlib.h"

typedef int32_t (*entry)( void *args );
extern const entry openal32_unix_call_funcs[];
extern const entry openal32_unix_call_wow64_funcs[];
void pg_openal_set_app_active( int active );

/* ---------------------------------------------------------------- the fake OpenAL Soft */

static struct { int n; } devices[4];
static struct { int n; } contexts[4];
static int opened, closed, destroyed, pauses[4], resumes[4];
static ALCdevice *ctx_device;
static ALCint attrs_seen[16];
static ALuint buffer_id;
static ALenum buffer_format;
static const ALvoid *buffer_data;
static ALsizei buffer_size, buffer_freq;
static uint8_t buffer_first[4];
static ALfloat source_v[3];
static ALCcontext *thread_ctx, *ctx_at_call;

static int dev_index( ALCdevice *d ) { return (int)((uintptr_t)d - (uintptr_t)devices) / (int)sizeof(devices[0]); }

/* the fake knows the default device (no name) and "Fake Device", like OpenAL Soft's iOS build */
static char open_names[8][32];
static int open_calls;
static int fail_opens;          /* every open fails, with fake_alc_error on the NULL device */
static ALCenum fake_alc_error;   /* alcGetError's answer, cleared by reading it (as OpenAL) */
static ALCdevice *f_alcOpenDevice( const ALCchar *name )
{
    snprintf( open_names[open_calls++ % 8], sizeof(open_names[0]), "%s", name ? name : "(default)" );
    if (fail_opens) { fake_alc_error = 0xa004; return NULL; }
    if (name && strcmp( name, "Fake Device" )) return NULL;
    return (ALCdevice *)&devices[opened++ % 4];
}
static ALCenum f_alcGetError( ALCdevice *d ) { ALCenum e = fake_alc_error; fake_alc_error = 0; return e; }
static int al_errors_left;
static ALenum f_alGetError( void ) { return al_errors_left > 0 ? (al_errors_left--, 0xa003) : 0; }
static ALboolean f_alIsExtensionPresent( const ALchar *name ) { return 0; }
static int plays;
static void f_alSourcePlay( ALuint id ) { plays++; }
/* EAX (round 6 item 10) */
static const void *eax_guid, *eax_value;
static ALuint eax_property, eax_source, eax_size;
static uint8_t eax_set_bytes[256];   /* what the last EAXSet passed to "OpenAL Soft" */
static ALenum f_EAXSet( const void *g, ALuint property, ALuint source, ALvoid *value, ALuint size )
{
    eax_guid = g; eax_property = property; eax_source = source; eax_value = value; eax_size = size;
    if (value) memcpy( eax_set_bytes, value, size < sizeof(eax_set_bytes) ? size : sizeof(eax_set_bytes) );
    return 0;
}
/* item 12: the effect a slot reports for LOADEFFECT (reverb, or none) */
static const uint8_t reverb_guid[16] = { 0x8f, 0x5c, 0xf9, 0x0c, 0xcc, 0xa3, 0x49, 0x48,
                                         0xb0, 0xb6, 0x83, 0x2e, 0xcc, 0x18, 0x22, 0xdf };
static int slot_has_reverb = 1;
static ALenum f_EAXGet( const void *g, ALuint property, ALuint source, ALvoid *value, ALuint size )
{
    if (property == 0x10002 && size == 16)   /* EAXFXSLOT_LOADEFFECT, asked by the wrapper */
    {
        if (slot_has_reverb) memcpy( value, reverb_guid, 16 );
        else memset( value, 0, 16 );
        return 0;
    }
    eax_guid = g; eax_value = value; eax_size = size;
    if (value && size == 128)   /* an EAX 5 source's ALLPARAMETERS in OpenAL Soft's layout */
    {
        int64_t direct = -1000;
        float macro = 0.5f;
        memset( value, 0x11, size );
        memcpy( value, &direct, 8 );
        memcpy( (uint8_t *)value + 120, &macro, 4 );
        return 0;
    }
    if (value && size >= 4) memcpy( value, "\x01\x02\x03\x04", 4 );
    return 0xa004;
}
/* like OpenAL Soft built with EAX: the EAX functions only through alGetProcAddress (item 11) */
static int fake_eax, proc_lookups;
static void *f_alGetProcAddress( const ALchar *name )
{
    proc_lookups++;
    if (!fake_eax) return NULL;
    if (!strcmp( name, "EAXSet" )) return (void *)f_EAXSet;
    if (!strcmp( name, "EAXGet" )) return (void *)f_EAXGet;
    return NULL;   /* no EAX-RAM buffer modes */
}
static uint64_t fake_now = 1000000000ull;
static uint64_t f_clock( void ) { return fake_now; }
static ALCboolean f_alcCloseDevice( ALCdevice *d ) { if (!d) return ALC_FALSE; closed++; return ALC_TRUE; }
static ALCcontext *f_alcCreateContext( ALCdevice *d, const ALCint *attrs )
{
    int i;
    static int n;
    ctx_device = d;
    memset( attrs_seen, 0, sizeof(attrs_seen) );
    for (i = 0; attrs && i < 15 && attrs[i]; i++) attrs_seen[i] = attrs[i];
    return (ALCcontext *)&contexts[n++ % 4];
}
static void f_alcDestroyContext( ALCcontext *c ) { destroyed++; }
static ALCboolean f_alcSetThreadContext( ALCcontext *c ) { thread_ctx = c; return ALC_TRUE; }
static const ALCchar *f_alcGetString( ALCdevice *d, ALCenum p )
{
    if (p == ALC_ALL_DEVICES_SPECIFIER && d) return "Fake Device";
    if (p == ALC_DEVICE_SPECIFIER && !d) return "A\0B\0";
    if (p == ALC_EXTENSIONS) return "ALC_ENUMERATE_ALL_EXT ALC_EXT_CAPTURE ALC_SOFT_pause_device";
    return "x";
}
static void f_alcGetIntegerv( ALCdevice *d, ALCenum p, ALCsizei n, ALCint *v )
{
    if (p == ALC_FREQUENCY && n >= 1) *v = 48000;
    if (p == 0x1010 && n >= 1) *v = 255;   /* ALC_MONO_SOURCES */
}
static void f_alGenSources( ALsizei n, ALuint *ids ) { ALsizei i; for (i = 0; i < n; i++) ids[i] = 10 + i; }
static void f_alGenBuffers( ALsizei n, ALuint *ids ) { ALsizei i; for (i = 0; i < n; i++) ids[i] = 100 + i; }
static ALCboolean f_alcIsExtensionPresent( ALCdevice *d, const ALCchar *name ) { return ALC_TRUE; }
static void f_alcDevicePauseSOFT( ALCdevice *d ) { pauses[dev_index( d )]++; }
static void f_alcDeviceResumeSOFT( ALCdevice *d ) { resumes[dev_index( d )]++; }
static const ALchar *f_alGetString( ALenum p )
{
    return p == AL_EXTENSIONS ? "AL_EXT_FLOAT32 AL_SOFT_callback_buffer EAX2.0 EAX5.0 AL_SOFT_source_latency" : "1.1 fake";
}
static void f_alBufferData( ALuint id, ALenum format, const ALvoid *data, ALsizei size, ALsizei freq )
{
    buffer_id = id;
    buffer_format = format;
    buffer_data = data;
    buffer_size = size;
    buffer_freq = freq;
    memcpy( buffer_first, data, 4 );
    ctx_at_call = thread_ctx;
}
static void f_alSourcefv( ALuint id, ALenum p, const ALfloat *v ) { memcpy( source_v, v, sizeof(source_v) ); ctx_at_call = thread_ctx; }
static void f_alSourcef( ALuint id, ALenum p, ALfloat v ) { source_v[0] = v; ctx_at_call = thread_ctx; }
static void f_alGetSourcei( ALuint id, ALenum p, ALint *v )
{
    *v = p == 0x1016 ? 0 : p == 0x1015 ? 4 : p == 0x1025 ? 0 : 0x1012;   /* processed, queued, offset, state */
}
static ALboolean f_alIsSource( ALuint id ) { return 1; }
static ALenum f_alGetEnumValue( const ALchar *name ) { return 0x10010; }
/* OpenAL Soft's device clock (ALC_SOFT_device_clock), through alcGetProcAddress */
static int64_t fake_dev_clock = 1000000000;
static void f_alcGetInteger64vSOFT( ALCdevice *d, ALCenum p, ALCsizei n, int64_t *v ) { if (p == 0x1600) *v = fake_dev_clock; }
static void *f_alcGetProcAddress( ALCdevice *d, const ALCchar *name )
{
    return !strcmp( name, "alcGetInteger64vSOFT" ) ? (void *)f_alcGetInteger64vSOFT : NULL;
}

static struct oa_api fake =
{
    .alcOpenDevice = f_alcOpenDevice, .alcCloseDevice = f_alcCloseDevice,
    .alcCreateContext = f_alcCreateContext, .alcDestroyContext = f_alcDestroyContext,
    .alcSetThreadContext = f_alcSetThreadContext, .alcGetString = f_alcGetString,
    .alcGetIntegerv = f_alcGetIntegerv, .alcIsExtensionPresent = f_alcIsExtensionPresent,
    .alcDevicePauseSOFT = f_alcDevicePauseSOFT, .alcDeviceResumeSOFT = f_alcDeviceResumeSOFT,
    .alGetString = f_alGetString, .alBufferData = f_alBufferData, .alSourcefv = f_alSourcefv,
    .alSourcef = f_alSourcef, .alGetSourcei = f_alGetSourcei, .alIsSource = f_alIsSource,
    .alGetEnumValue = f_alGetEnumValue, .alcGetProcAddress = f_alcGetProcAddress,
    .alcGetError = f_alcGetError, .alGetError = f_alGetError, .alIsExtensionPresent = f_alIsExtensionPresent,
    .alSourcePlay = f_alSourcePlay, .alGetProcAddress = f_alGetProcAddress,
    .alGenSources = f_alGenSources, .alGenBuffers = f_alGenBuffers,
};
const struct oa_api *oa_api = &fake;

/* ---------------------------------------------------------------- calls */

static uint64_t call( int wow64, uint32_t func, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4 )
{
    struct openal32_call_params p = { func, 0, { a0, a1, a2, a3, a4, 0 }, 0 };
    CHECK_INT( (wow64 ? openal32_unix_call_wow64_funcs : openal32_unix_call_funcs)[unix_openal32_call]( &p ), 0 );
    return p.ret;
}
#define C64(f, ...) call( 0, OAF_##f, __VA_ARGS__ )
#define C32(f, ...) call( 1, OAF_##f, __VA_ARGS__ )
#define P(x) ((uint64_t)(uintptr_t)(x))

static uint32_t f32bits( float f ) { uint32_t u; memcpy( &u, &f, 4 ); return u; }

static uint64_t call( int wow64, uint32_t func, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4 );

/* a thread that makes one al call and ends (the device report's short-lived thread) */
static void *one_call_thread( void *arg )
{
    call( 0, OAF_alSourcef, 5, 0x100a, 0x3f000000, 0, 0 );
    return NULL;
}

int main( void )
{
    void *peb_a = (void *)0x1000, *peb_b = (void *)0x2000;
    uint64_t dev, dev2, ctx_a, ctx_b, need;
    char buf[128];
    int i;

    oa_clock = f_clock;   /* before any call: the 10 s counts run on the fake clock */

    /* devices and the open log, once per pseudo-process */
    test_peb = peb_a;
    test_log_clear();
    dev = C64( alcOpenDevice, 0, 0, 0, 0, 0 );
    CHECK( dev != 0 && dev <= 0xffffffffu );
    CHECK_INT( test_log_count( "[openal] device opened: Fake Device, 48000 Hz" ), 1 );
    dev2 = C64( alcOpenDevice, 0, 0, 0, 0, 0 );
    CHECK( dev2 != 0 && dev2 != dev );
    CHECK_INT( test_log_count( "[openal] device opened:" ), 1 );
    CHECK_INT( test_end_hook_adds, 1 );

    /* alcCreateContext's attribute list, 64-bit */
    {
        ALCint attrs[] = { ALC_FREQUENCY, 44100, 0 };
        ctx_a = C64( alcCreateContext, dev, P(attrs), 0, 0, 0 );
        CHECK( ctx_a != 0 && ctx_a <= 0xffffffffu );
        CHECK( ctx_device == (ALCdevice *)&devices[0] );
        CHECK_INT( attrs_seen[0], ALC_FREQUENCY );
        CHECK_INT( attrs_seen[1], 44100 );
        CHECK_INT( attrs_seen[2], 0 );
        CHECK_INT( C64( alcGetContextsDevice, ctx_a, 0, 0, 0, 0 ), dev );
    }

    /* the current context per pseudo-process; al* calls run with it */
    CHECK_INT( C64( alcMakeContextCurrent, ctx_a, 0, 0, 0, 0 ), ALC_TRUE );
    CHECK_INT( C64( alcMakeContextCurrent, 0x77770005, 0, 0, 0, 0 ), ALC_FALSE );   /* not an id */
    test_peb = peb_b;
    ctx_b = C64( alcCreateContext, dev2, 0, 0, 0, 0 );
    CHECK_INT( C64( alcMakeContextCurrent, ctx_b, 0, 0, 0, 0 ), ALC_TRUE );
    C64( alSourcef, 1, 0x100a, f32bits( 0.5f ), 0, 0 );
    CHECK( ctx_at_call == (ALCcontext *)&contexts[1] );
    test_peb = peb_a;
    C64( alSourcef, 1, 0x100a, f32bits( 0.25f ), 0, 0 );
    CHECK( ctx_at_call == (ALCcontext *)&contexts[0] );
    CHECK_NEAR( source_v[0], 0.25, 0 );
    CHECK_INT( C64( alcGetCurrentContext, 0, 0, 0, 0, 0 ), ctx_a );

    /* alBufferData and alSourcefv, 64-bit: the caller's own pointers */
    {
        static const uint8_t pcm[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
        float v[3] = { 1.0f, 2.0f, 3.0f };

        C64( alBufferData, 7, 0x1101, P(pcm), sizeof(pcm), 22050 );
        CHECK_INT( buffer_id, 7 );
        CHECK_INT( buffer_format, 0x1101 );
        CHECK( buffer_data == pcm );
        CHECK_INT( buffer_size, 8 );
        CHECK_INT( buffer_freq, 22050 );
        C64( alSourcefv, 3, 0x1004, P(v), 0, 0 );
        CHECK_NEAR( source_v[2], 3.0, 0 );
    }

    /* the same through the 32-bit table: guest addresses converted by rule A4 */
    test_enter_window();
    {
        uint8_t *pcm = test_arena_alloc( 16 );
        float *v = test_arena_alloc( 3 * sizeof(float) );
        ALCint *attrs = test_arena_alloc( 5 * sizeof(ALCint) );
        uint64_t ctx32;

        memcpy( pcm, "\x10\x20\x30\x40", 4 );
        C32( alBufferData, 9, 0x1103, test_guest( pcm ), 16, 44100 );
        CHECK( buffer_data == pcm );
        CHECK_INT( buffer_first[3], 0x40 );
        CHECK_INT( buffer_size, 16 );

        v[0] = -1.0f; v[1] = 0.5f; v[2] = 8.0f;
        C32( alSourcefv, 3, 0x1006, test_guest( v ), 0, 0 );
        CHECK_NEAR( source_v[0], -1.0, 0 );
        CHECK_NEAR( source_v[2], 8.0, 0 );

        attrs[0] = ALC_FREQUENCY; attrs[1] = 22050; attrs[2] = 0x1010; attrs[3] = 32; attrs[4] = 0;
        ctx32 = C32( alcCreateContext, dev, test_guest( attrs ), 0, 0, 0 );
        CHECK( ctx32 != 0 && ctx32 <= 0xffffffffu );
        CHECK_INT( attrs_seen[1], 22050 );
        CHECK_INT( attrs_seen[3], 32 );
        CHECK_INT( attrs_seen[4], 0 );

        /* a string into a guest buffer */
        {
            char *gbuf = test_arena_alloc( 32 );
            need = C32( alGetString, 0xB002, test_guest( gbuf ), 32, 0, 0 );
            CHECK_INT( need, 9 );
            CHECK( !strcmp( gbuf, "1.1 fake" ) );
        }
    }
    test_leave_window();

    /* two-step strings, device lists, filtered extensions */
    need = C64( alcGetString, 0, ALC_DEVICE_SPECIFIER, 0, 0, 0 );
    CHECK_INT( need, 5 );
    memset( buf, 'z', sizeof(buf) );
    CHECK_INT( C64( alcGetString, 0, ALC_DEVICE_SPECIFIER, P(buf), sizeof(buf), 0 ), 5 );
    CHECK_MEM( buf, "A\0B\0", 5 );
    /* round 6 item 10: the answer, logged when it was copied (not at the size step) */
    CHECK_INT( test_log_count( "[openal] alcGetString(\"ALC_DEVICE_SPECIFIER, no device\") -> \"A\" | \"B\"" ), 1 );
    C64( alcGetString, dev, ALC_EXTENSIONS, P(buf), sizeof(buf), 0 );
    CHECK( !strcmp( buf, "ALC_ENUMERATE_ALL_EXT ALC_SOFT_pause_device" ) );
    C64( alGetString, AL_EXTENSIONS, P(buf), sizeof(buf), 0, 0 );
    CHECK( !strcmp( buf, "AL_EXT_FLOAT32 EAX2.0 EAX5.0 AL_SOFT_source_latency" ) );
    /* round 6 item 12: the answer the program got, once per context */
    C64( alGetString, AL_EXTENSIONS, P(buf), sizeof(buf), 0, 0 );
    CHECK_INT( test_log_count( "[openal] alGetString(AL_EXTENSIONS) in context 0x" ), 1 );
    CHECK_INT( test_log_count( "-> \"AL_EXT_FLOAT32 EAX2.0 EAX5.0 AL_SOFT_source_latency\"" ), 1 );
    CHECK_INT( C64( alcIsExtensionPresent, dev, P("ALC_EXT_CAPTURE"), 0, 0, 0 ), ALC_FALSE );
    CHECK_INT( C64( alcIsExtensionPresent, dev, P("ALC_SOFT_pause_device"), 0, 0, 0 ), ALC_TRUE );
    memset( buf, 'z', sizeof(buf) );
    CHECK_INT( C64( alcGetString, 0, ALC_CAPTURE_DEVICE_SPECIFIER, P(buf), sizeof(buf), 0 ), 2 );
    CHECK_MEM( buf, "\0\0", 2 );
    CHECK_INT( C64( alGetString, 0xB002, P(buf), 4, 0, 0 ), 9 );   /* too small: the size only */

    /* not forwarded: logged once per name */
    test_log_clear();
    C64( alcCaptureOpenDevice, 0, 0, 0, 0, 0 );
    C64( alcCaptureOpenDevice, 0, 0, 0, 0, 0 );
    CHECK_INT( test_log_count( "[openal] call alcCaptureOpenDevice unsupported" ), 1 );

    /* the app inactive: every device paused; a device the program paused stays paused */
    C64( alcDevicePauseSOFT, dev2, 0, 0, 0, 0 );
    CHECK_INT( pauses[1], 1 );
    pg_openal_set_app_active( 0 );
    CHECK_INT( pauses[0], 1 );
    CHECK_INT( pauses[1], 2 );
    C64( alcDeviceResumeSOFT, dev, 0, 0, 0, 0 );
    CHECK_INT( resumes[0], 0 );                    /* held while the app is inactive */
    pg_openal_set_app_active( 0 );                 /* repeating a state does nothing */
    CHECK_INT( pauses[0], 1 );
    {
        uint64_t dev3 = C64( alcOpenDevice, 0, 0, 0, 0, 0 );   /* opened while inactive: paused */
        CHECK( dev3 != 0 );
        CHECK_INT( pauses[2], 1 );
    }
    pg_openal_set_app_active( 1 );
    CHECK_INT( resumes[0], 1 );
    CHECK_INT( resumes[1], 0 );                    /* the program's own pause */
    CHECK_INT( resumes[2], 1 );

    /* a pseudo-process ends: its contexts destroyed, devices closed, ids gone */
    destroyed = closed = 0;
    CHECK( test_end_hook != NULL );
    test_end_hook( peb_a );
    CHECK( destroyed >= 2 );   /* ctx_a and the 32-bit caller's context */
    CHECK( closed >= 1 );
    CHECK_INT( C64( alcGetContextsDevice, ctx_a, 0, 0, 0, 0 ), 0 );
    test_peb = peb_b;
    CHECK_INT( C64( alcGetContextsDevice, ctx_b, 0, 0, 0, 0 ), dev2 );   /* the other process's stays */

    /* round 6 item 9: Windows device names, and any name that fails, open the default device */
    test_log_clear();
    open_calls = 0;
    CHECK( C64( alcOpenDevice, P("DirectSound3D"), 0, 0, 0, 0 ) != 0 );
    CHECK_INT( open_calls, 1 );
    CHECK( !strcmp( open_names[0], "(default)" ) );        /* not even tried by name */
    CHECK_INT( test_log_count( "[openal] device \"DirectSound3D\" opened as the default device" ), 1 );
    CHECK( C64( alcOpenDevice, P("DirectSound3D"), 0, 0, 0, 0 ) != 0 );
    CHECK_INT( test_log_count( "opened as the default device" ), 1 );   /* once per name */
    CHECK( C64( alcOpenDevice, P("generic software"), 0, 0, 0, 0 ) != 0 );   /* any case */
    CHECK( C64( alcOpenDevice, P("MMSYSTEM"), 0, 0, 0, 0 ) != 0 );
    CHECK( C64( alcOpenDevice, P("Generic Hardware"), 0, 0, 0, 0 ) != 0 );
    CHECK( C64( alcOpenDevice, P("DirectSound"), 0, 0, 0, 0 ) != 0 );
    open_calls = 0;
    CHECK( C64( alcOpenDevice, P("Speakers (Realtek High Definition Audio)"), 0, 0, 0, 0 ) != 0 );
    CHECK_INT( open_calls, 2 );                            /* the name, then the default */
    CHECK( !strcmp( open_names[1], "(default)" ) );
    CHECK_INT( test_log_count( "[openal] device \"Speakers (Realtek High Definition Audio)\" opened as the default "
                               "device" ), 1 );
    open_calls = 0;
    CHECK( C64( alcOpenDevice, P("Fake Device"), 0, 0, 0, 0 ) != 0 );   /* a name it knows: as asked */
    CHECK_INT( open_calls, 1 );
    CHECK_INT( test_log_count( "opened as the default device" ), 6 );
    test_enter_window();
    {
        char *name = test_arena_alloc( 16 );
        strcpy( name, "DirectSound3D" );
        open_calls = 0;
        CHECK( C32( alcOpenDevice, test_guest( name ), 0, 0, 0, 0 ) != 0 );   /* a 32-bit program's name */
        CHECK( !strcmp( open_names[0], "(default)" ) );
    }
    test_leave_window();

    /* round 6 item 10: EAX through to OpenAL Soft (the extension names above stay listed);
     * a 32-bit caller's GUID and value are guest addresses */
    {
        static const uint8_t guid[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
        uint32_t value = 7;

        /* round 6 item 11: everything so far ran without looking for EAX */
        CHECK_INT( proc_lookups, 0 );
        test_log_clear();
        fake_eax = 1;
        CHECK_INT( C64( EAXSet, P(guid), 3, 9, P(&value), 4 ), 0 );
        CHECK_INT( test_log_count( "[openal] EAX from OpenAL Soft's alGetProcAddress: EAXSet, EAXGet" ), 1 );
        CHECK_INT( proc_lookups, 4 );                     /* looked once */
        /* round 6 item 12: the call, with the GUID as Windows prints it */
        CHECK_INT( test_log_count( "[openal] EAXSet({04030201-0605-0807-090a-0b0c0d0e0f10}, property 0x3, source 9, "
                                   "size 4) -> 0" ), 1 );
        CHECK( eax_guid == guid && eax_value == &value );
        CHECK_INT( eax_property, 3 );
        CHECK_INT( eax_source, 9 );
        CHECK_INT( eax_size, 4 );
        test_enter_window();
        {
            uint8_t *g = test_arena_alloc( 16 ), *v = test_arena_alloc( 4 );
            memcpy( g, guid, 16 );
            CHECK_INT( C32( EAXGet, test_guest( g ), 1, 0, test_guest( v ), 4 ), 0xa004 );
            CHECK( eax_guid == g && eax_value == v );
            CHECK_MEM( v, "\x01\x02\x03\x04", 4 );
        }
        test_leave_window();
        CHECK_INT( test_log_count( "[openal] EAXGet({04030201-0605-0807-090a-0b0c0d0e0f10}, property 0x1, source 0, "
                                   "size 4) -> 0xa004" ), 1 );
        /* a known set by name, with the value's Windows and OpenAL Soft sizes (a long: 4 / 8) */
        {
            static const uint8_t slot0[16] = { 0x0f, 0x59, 0xf9, 0x91, 0x88, 0xc3, 0x7a, 0x40,
                                               0x84, 0xb0, 0x1b, 0xae, 0x0e, 0xf7, 0x1a, 0xbc };
            int32_t volume = -500;

            C64( EAXSet, P(slot0), 0x10003, 0, P(&volume), 4 );
            CHECK_INT( test_log_count( "[openal] EAXSet(EAXPROPERTYID_EAX50_FXSlot0, property 0x10003, source 0, "
                                       "size 4) -> 0; value 4 bytes on Windows, 8 in OpenAL Soft (translated)" ), 1 );
            /* item 12's fix: it reaches OpenAL Soft at its size, the long sign-extended */
            {
                int64_t v;
                CHECK_INT( eax_size, 8 );
                memcpy( &v, eax_set_bytes, 8 );
                CHECK_INT( v, -500 );
            }
        }

        /* round 6 item 12: Windows-sized values reach OpenAL Soft at its sizes */
        {
            static const uint8_t slot0[16] = { 0x0f, 0x59, 0xf9, 0x91, 0x88, 0xc3, 0x7a, 0x40,
                                               0x84, 0xb0, 0x1b, 0xae, 0x0e, 0xf7, 0x1a, 0xbc };
            static const uint8_t src5[16] = { 0xf0, 0x82, 0xdf, 0x5e, 0xa7, 0x24, 0x38, 0x4f,
                                              0x8e, 0x64, 0x2f, 0x09, 0xca, 0x05, 0xde, 0xe1 };
            uint8_t fxslot[36], buf[96];
            int32_t lvol = -300, lock = 1, occ = -200, room = -1200;
            uint32_t flags = 1;
            float lf = 0.25f;
            int64_t n;
            uint64_t un;
            int32_t w;
            float f;

            /* EAXFXSLOT_ALLPARAMETERS, EAX50FXSLOTPROPERTIES: 36 -> 56 */
            memcpy( fxslot, reverb_guid, 16 );
            memcpy( fxslot + 16, &lvol, 4 );
            memcpy( fxslot + 20, &lock, 4 );
            memcpy( fxslot + 24, &flags, 4 );
            memcpy( fxslot + 28, &occ, 4 );
            memcpy( fxslot + 32, &lf, 4 );
            CHECK_INT( C64( EAXSet, P(slot0), 0x10001, 0, P(fxslot), 36 ), 0 );
            CHECK_INT( eax_size, 56 );
            CHECK_MEM( eax_set_bytes, reverb_guid, 16 );
            memcpy( &n, eax_set_bytes + 16, 8 ); CHECK_INT( n, -300 );
            memcpy( &n, eax_set_bytes + 24, 8 ); CHECK_INT( n, 1 );
            memcpy( &un, eax_set_bytes + 32, 8 ); CHECK_INT( un, 1 );
            memcpy( &n, eax_set_bytes + 40, 8 ); CHECK_INT( n, -200 );
            memcpy( &f, eax_set_bytes + 48, 4 ); CHECK_NEAR( f, 0.25, 0 );
            /* the deferred flag kept */
            CHECK_INT( C64( EAXSet, P(slot0), 0x80010001u, 0, P(fxslot), 36 ), 0 );
            CHECK_INT( eax_property, 0x80010001u );
            CHECK_INT( eax_size, 56 );

            /* the slot's effect (reverb): EAXREVERB_ROOM is a long, 4 -> 8 */
            CHECK_INT( C64( EAXSet, P(slot0), 5, 0, P(&room), 4 ), 0 );
            CHECK_INT( eax_size, 8 );
            memcpy( &n, eax_set_bytes, 8 ); CHECK_INT( n, -1200 );
            CHECK_INT( test_log_count( "EAXSet(EAXPROPERTYID_EAX50_FXSlot0 with EAX_REVERB_EFFECT, property 0x5" ), 1 );
            /* an effect it can't name: as given */
            slot_has_reverb = 0;
            CHECK_INT( C64( EAXSet, P(slot0), 5, 0, P(&room), 4 ), 0 );
            CHECK_INT( eax_size, 4 );
            slot_has_reverb = 1;
            /* smaller than the Windows value: as given (OpenAL Soft answers) */
            CHECK_INT( C64( EAXSet, P(slot0), 0x10001, 0, P(fxslot), 20 ), 0 );
            CHECK_INT( eax_size, 20 );

            /* EAXGet of an EAX 5 source's ALLPARAMETERS (76 on Windows): OpenAL Soft gets 128,
             * the caller 76 bytes and not one more */
            memset( buf, 0xaa, sizeof(buf) );
            CHECK_INT( C64( EAXGet, P(src5), 1, 7, P(buf), 76 ), 0 );
            CHECK_INT( eax_size, 128 );
            memcpy( &w, buf, 4 ); CHECK_INT( w, -1000 );
            memcpy( &f, buf + 72, 4 ); CHECK_NEAR( f, 0.5, 0 );   /* flMacroFXFactor, last */
            CHECK( buf[76] == 0xaa && buf[95] == 0xaa );
            /* a buffer bigger than the value: still only the value's 76 bytes written */
            memset( buf, 0xaa, sizeof(buf) );
            CHECK_INT( C64( EAXGet, P(src5), 1, 7, P(buf), 96 ), 0 );
            CHECK_INT( eax_size, 128 );
            CHECK( buf[76] == 0xaa );
            /* what EAXGet handed back, as words (lDirect -1000 first) */
            CHECK_INT( test_log_count( "[openal] EAXGet(EAXPROPERTYID_EAX50_Source, property 0x1, source 7, size 76) -> 0; "
                                       "got 0xfffffc18 " ), 1 );
            /* the program's next alGetError after an EAX call, even 0 */
            C64( alGetError, 0, 0, 0, 0, 0 );
            CHECK_INT( test_log_count( "[openal] alGetError after EAXGet -> 0" ), 1 );
            C64( alGetError, 0, 0, 0, 0, 0 );
            CHECK_INT( test_log_count( "[openal] alGetError after" ), 1 );   /* only the first after */
        }
        CHECK_INT( proc_lookups, 4 );
        CHECK_INT( test_log_count( "[openal] EAX " ), 1 );
        /* the PE side's GetProcAddress answers: EAXSet kept, the missing buffer mode dropped */
        CHECK_INT( C64( alGetProcAddress, P("EAXSet"), 1, 0, 0, 0 ), 1 );
        CHECK_INT( C64( alGetProcAddress, P("EAXSetBufferMode"), 1, 0, 0, 0 ), 0 );
        CHECK_INT( test_log_count( "[openal] alGetProcAddress(\"EAXSetBufferMode\") -> not found" ), 1 );
        CHECK_INT( C64( EAXSetBufferMode, 1, P(&value), 0, 0, 0 ), 0 );   /* "no EAX-RAM", no crash */
        CHECK_INT( C64( alGetProcAddress, P("alBufferData"), 1, 0, 0, 0 ), 1 );   /* other names as found */

        /* without EAX in OpenAL Soft: one line, and "no EAX" answers */
        oa_eax_reset();
        fake_eax = 0;
        test_log_clear();
        CHECK_INT( C64( EAXSet, P(guid), 3, 9, P(&value), 4 ), 0xa004 );
        CHECK_INT( C64( EAXGet, P(guid), 3, 9, P(&value), 4 ), 0xa004 );
        CHECK_INT( C64( alcGetProcAddress, dev2, P("EAXGet"), 1, 0, 0 ), 0 );
        CHECK_INT( C64( EAXGetBufferMode, 1, P(&value), 0, 0, 0 ), 0 );
        CHECK_INT( test_log_count( "[openal] EAX not available: OpenAL Soft's alGetProcAddress has no EAXSet, EAXGet; "
                                   "EAX calls answer \"no EAX\"" ), 1 );
        CHECK_INT( test_log_count( "[openal] EAX " ), 1 );
        CHECK_INT( test_log_count( "[openal] alcGetProcAddress(\"EAXGet\") -> not found" ), 1 );
        oa_eax_reset();
        fake_eax = 1;
    }

    /* round 6 item 10: what a short probe checks */
    test_log_clear();
    {
        ALCint v[2] = { 0, 0 };
        ALuint ids[4];
        uint64_t d = C64( alcOpenDevice, 0, 0, 0, 0, 0 );

        C64( alcGetIntegerv, d, 0x1010, 1, P(v), 0 );
        C64( alcGetIntegerv, d, 0x1010, 1, P(v), 0 );
        CHECK_INT( v[0], 255 );
        CHECK_INT( test_log_count( "[openal] alcGetIntegerv(\"ALC_MONO_SOURCES\") -> 255" ), 1 );
        C64( alcGetString, d, ALC_DEVICE_SPECIFIER, P(buf), sizeof(buf), 0 );
        CHECK_INT( test_log_count( "[openal] alcGetString(\"ALC_DEVICE_SPECIFIER\") -> \"x\"" ), 1 );
        C64( alGenSources, 3, P(ids), 0, 0, 0 );
        C64( alGenBuffers, 0, P(ids), 0, 0, 0 );
        C64( alSourcef, 10, 0x100a, f32bits( 1.0f ), 0, 0 );
        C64( alGetSourcei, 10, 0x1010, P(v), 0, 0 );   /* AL_SOURCE_STATE: the answer is in the dump */
        /* AL_BUFFERS_PROCESSED 0: the source's state, queue and offset, and the clock of the
         * current context's device */
        {
            uint64_t c = C64( alcCreateContext, d, 0, 0, 0, 0 );

            CHECK_INT( C64( alcMakeContextCurrent, c, 0, 0, 0, 0 ), ALC_TRUE );
            fake_dev_clock += 5000000;
            C64( alGetSourcei, 10, 0x1016, P(v), 0, 0 );
            CHECK_INT( test_log_count( "[openal] AL_BUFFERS_PROCESSED 0 on 10: state 0x1012 (playing), 4 queued, "
                                       "sample offset 0; device clock +5 ms in 0 ms since it opened" ), 1 );
            C64( alcMakeContextCurrent, 0, 0, 0, 0, 0 );
            C64( alcDestroyContext, c, 0, 0, 0, 0 );
        }
        /* a name asked through alGetEnumValue, and its value */
        CHECK_INT( C64( alGetEnumValue, P("AL_FORMAT_MONO_FLOAT32"), 0, 0, 0, 0 ), 0x10010 );
        CHECK_INT( test_log_count( "[openal] alGetEnumValue(\"AL_FORMAT_MONO_FLOAT32\") -> 0x10010" ), 1 );
        CHECK_INT( test_log_count( "alGetEnumValue(0x" ), 0 );   /* not taken for a getter */
        CHECK_INT( test_log_count( "[openal] alGenSources(3) -> 10 11 12" ), 1 );
        CHECK_INT( test_log_count( "[openal] alGenBuffers(0) -> nothing" ), 1 );
        fake_dev_clock += 25000000;   /* the output produced 25 ms while the device was open */
        CHECK_INT( C64( alcCloseDevice, d, 0, 0, 0, 0 ), ALC_TRUE );
        CHECK_INT( test_log_count( ", 6 al calls since it opened" ), 1 );
        CHECK_INT( test_log_count( ": its clock advanced 30 ms in the 0 ms it was open" ), 1 );
        CHECK_INT( test_log_count( "alGetSourcei(0xa, 0x1010) -> 0 [0x1012] t1" ), 1 );
        /* each alGet* answer while a device is open, with the parameter named */
        CHECK_INT( test_log_count( "[openal] alGetSourcei(10, AL_SOURCE_STATE 0x1010) -> 0x1012" ), 1 );
        /* device report 2026-12-04: what the program did last, and how often, before it closed */
        CHECK_INT( test_log_count( "[openal] before alcCloseDevice(0x" ), 2 );   /* 16 calls, 8 a line */
        CHECK_INT( test_log_count( "the last al calls (1): " ), 1 );
        CHECK_INT( test_log_count( "the last al calls (2): " ), 1 );
        CHECK_INT( test_log_count( "alGenSources(0x3, 0x" ), 1 );
        CHECK_INT( test_log_count( "; alSourcef(0xa, 0x100a) -> 0" ), 1 );
        CHECK_INT( test_log_count( "[openal] al calls since the device opened, by function: " ), 1 );
        CHECK_INT( test_log_count( "alGenSources 1" ), 1 );
        CHECK_INT( test_log_count( "alSourcef 1" ), 1 );
    }

    /* round 6 item 9, the call log. Device and context calls, with result and ALC error; an
     * error the log read stays the program's */
    test_log_clear();
    {
        ALCint attrs[] = { ALC_FREQUENCY, 44100, 0x1010, 32, 0 };
        uint64_t d, c;

        d = C64( alcOpenDevice, 0, 0, 0, 0, 0 );
        CHECK_INT( test_log_count( "[openal] alcOpenDevice(NULL) -> 0x" ), 1 );
        CHECK_INT( test_log_count( ", error 0" ), 1 );
        c = C64( alcCreateContext, d, P(attrs), 0, 0, 0 );
        CHECK_INT( test_log_count( "[openal] alcCreateContext(0x" ), 1 );
        CHECK_INT( test_log_count( ", {0x1007 44100, 0x1010 32}) -> 0x" ), 1 );
        CHECK_INT( C64( alcMakeContextCurrent, c, 0, 0, 0, 0 ), ALC_TRUE );
        CHECK_INT( test_log_count( ") -> 1" ), 1 );
        C64( alcMakeContextCurrent, 0x7777, 0, 0, 0, 0 );
        CHECK_INT( test_log_count( "alcMakeContextCurrent(0x7777) -> 0 (not a context)" ), 1 );
        C64( alcDestroyContext, c, 0, 0, 0, 0 );
        CHECK_INT( test_log_count( "[openal] alcDestroyContext(0x" ), 1 );
        CHECK_INT( C64( alcCloseDevice, d, 0, 0, 0, 0 ), ALC_TRUE );
        CHECK_INT( test_log_count( "[openal] alcCloseDevice(0x" ), 1 );

        fail_opens = 1;
        CHECK_INT( C64( alcOpenDevice, P("Nowhere"), 0, 0, 0, 0 ), 0 );
        fail_opens = 0;
        CHECK_INT( test_log_count( "[openal] alcOpenDevice(\"Nowhere\") -> 0, error 0xa004" ), 1 );
        CHECK_INT( C64( alcGetError, 0, 0, 0, 0, 0 ), 0xa004 );   /* still the program's */
        CHECK_INT( C64( alcGetError, 0, 0, 0, 0, 0 ), 0 );
        /* the first 32 only */
        for (i = 0; i < 40; i++) C64( alcMakeContextCurrent, 0, 0, 0, 0, 0 );
        CHECK( test_log_count( "alcMakeContextCurrent(0) -> 1" ) > 0 );
        test_log_clear();
        C64( alcOpenDevice, 0, 0, 0, 0, 0 );
        CHECK_INT( test_log_count( "alcOpenDevice(" ), 0 );
    }

    /* extension and GetProcAddress names with the answer, once per name */
    test_log_clear();
    C64( alIsExtensionPresent, P("EAX2.0"), 0, 0, 0, 0 );
    C64( alIsExtensionPresent, P("EAX2.0"), 0, 0, 0, 0 );
    CHECK_INT( test_log_count( "[openal] alIsExtensionPresent(\"EAX2.0\") -> 0" ), 1 );
    C64( alcIsExtensionPresent, dev2, P("ALC_EXT_EFX"), 0, 0, 0 );
    CHECK_INT( test_log_count( "[openal] alcIsExtensionPresent(\"ALC_EXT_EFX\") -> 1" ), 1 );
    C64( alcIsExtensionPresent, dev2, P("ALC_SOFT_loopback"), 0, 0, 0 );   /* hidden: 0 */
    CHECK_INT( test_log_count( "[openal] alcIsExtensionPresent(\"ALC_SOFT_loopback\") -> 0" ), 1 );
    C64( alcIsExtensionPresent, dev2, P("ALC_EXT_CAPTURE"), 0, 0, 0 );     /* asked earlier: not again */
    CHECK_INT( test_log_count( "ALC_EXT_CAPTURE" ), 0 );
    C64( alGetProcAddress, P("alGenEffects"), 1, 0, 0, 0 );   /* the PE side's answer: found */
    C64( alGetProcAddress, P("alGenEffects"), 1, 0, 0, 0 );
    C64( alcGetProcAddress, dev2, P("EAXSet"), 0, 0, 0 );
    CHECK_INT( test_log_count( "[openal] alGetProcAddress(\"alGenEffects\") -> found" ), 1 );
    CHECK_INT( test_log_count( "[openal] alcGetProcAddress(\"EAXSet\") -> not found" ), 1 );
    CHECK_INT( test_log_count( "unsupported" ), 0 );
    test_enter_window();
    {
        char *name = test_arena_alloc( 16 );
        strcpy( name, "EAXGet" );
        C32( alGetProcAddress, test_guest( name ), 0, 0, 0, 0 );   /* a 32-bit program's name */
        CHECK_INT( test_log_count( "[openal] alGetProcAddress(\"EAXGet\") -> not found" ), 1 );
    }
    test_leave_window();

    /* the first 10 nonzero alGetError answers, with the call before */
    test_log_clear();
    C64( alSourcef, 1, 0x100a, f32bits( 0.5f ), 0, 0 );
    al_errors_left = 12;
    for (i = 0; i < 14; i++) C64( alGetError, 0, 0, 0, 0, 0 );
    CHECK_INT( test_log_count( "[openal] alGetError -> 0xa003 (AL_INVALID_VALUE), after alSourcef" ), 10 );

    /* every 10 s, the al* calls and alSourcePlay, while there are any */
    test_log_clear();
    fake_now += 11000000000ull;
    C64( alSourcePlay, 1, 0, 0, 0, 0 );
    CHECK_INT( plays, 1 );
    CHECK_INT( test_log_count( "[openal] last 11.0 s: " ), 1 );
    CHECK_INT( test_log_count( " al calls, 1 alSourcePlay" ), 1 );
    C64( alSourcePlay, 1, 0, 0, 0, 0 );
    CHECK_INT( test_log_count( "[openal] last " ), 1 );          /* not again within 10 s */
    fake_now += 10000000000ull;
    C64( alSourcef, 1, 0x100a, f32bits( 0.5f ), 0, 0 );
    CHECK_INT( test_log_count( "[openal] last 10.0 s: 2 al calls, 1 alSourcePlay" ), 1 );

    /* a thread that made al calls ends: its number, count and last call */
    {
        pthread_t th;

        test_log_clear();
        CHECK_INT( pthread_create( &th, NULL, one_call_thread, NULL ), 0 );
        pthread_join( th, NULL );
        CHECK_INT( test_log_count( "ended after 1 al calls; its last: alSourcef(0x5, 0x100a) -> 0" ), 1 );
    }

    return test_report( "test_openal" );
}
