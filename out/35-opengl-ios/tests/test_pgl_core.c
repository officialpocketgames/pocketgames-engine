// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 35 item 16, on the host: pgl_core.c and this tree's gl4es (the objects check-gl4es.sh
// compiles) over a fake ANGLE (its EGL and GLES 2 entry points) and a fake Metal side
// (pgl_present.m's functions).
//
// - gl4es: deleting a bound framebuffer reverts the bindings to 0 (item 16.1).
// - pgl: make-current, release and make-current again on one context, with win32u's and
//   opengl32's calls in their order (a 64-bit LWJGL game's second wglMakeCurrent faulted there).
// - pgl: a call that faults with a drawable's lock held, on a thread that then ends; the end and
//   release paths complete within their wait and log (item 16.2). The fault is a SIGSEGV the
//   fake GLES raises, and the handler jumps out of it as ntdll's unix-call recovery does.
//
// Linux is not Darwin and the fakes are not ANGLE: what is checked is pgl's and gl4es's own
// bookkeeping. pgl_core.c's own glGetString (ANGLE's) is built as test_angle_glGetString, as
// gl4es's objects define glGetString on Linux (aliases).

#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "pgl_internal.h"
#include "gl4esinit.h"

/* desktop GL's framebuffer names (GL 3.0 4.4.1), which gl4es takes */
#define T_READ_FRAMEBUFFER         0x8CA8
#define T_DRAW_FRAMEBUFFER         0x8CA9
#define T_READ_FRAMEBUFFER_BINDING 0x8CAA
#define T_DRAW_FRAMEBUFFER_BINDING 0x8CA6

static int checks, failures;

#define CHECK( cond, ... ) \
    do { \
        checks++; \
        if (!(cond)) \
        { \
            failures++; \
            printf( "FAIL %s:%d: ", __FILE__, __LINE__ ); \
            printf( __VA_ARGS__ ); \
            printf( "\n" ); \
        } \
    } while (0)

/* ---------------------------------------------------------------- pgl's log */

static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
static char log_text[65536];
static size_t log_len;

static void capture( const char *line )
{
    size_t n = strlen( line );

    pthread_mutex_lock( &log_lock );
    if (log_len + n + 2 < sizeof(log_text))
    {
        memcpy( log_text + log_len, line, n );
        log_len += n;
        log_text[log_len++] = '\n';
        log_text[log_len] = 0;
    }
    pthread_mutex_unlock( &log_lock );
    printf( "  log: %s\n", line );
}

/* how many times text is in pgl's log */
static int log_count( const char *text )
{
    const char *p;
    int n = 0;

    pthread_mutex_lock( &log_lock );
    for (p = log_text; (p = strstr( p, text )); p += strlen( text )) n++;
    pthread_mutex_unlock( &log_lock );
    return n;
}

static long long ms_since( const struct timespec *start )
{
    struct timespec now;

    clock_gettime( CLOCK_MONOTONIC, &now );
    return (now.tv_sec - start->tv_sec) * 1000LL + (now.tv_nsec - start->tv_nsec) / 1000000;
}

/* ---------------------------------------------------------------- the fake ANGLE's GLES 2 */

/* the state the checks read: GLES's own bindings, per fake context */
struct fake_context
{
    GLuint framebuffer, renderbuffer;
    unsigned int unit;          /* glActiveTexture's */
    GLuint texture_2d[8];       /* each unit's GL_TEXTURE_2D */
};

static _Thread_local struct fake_context *current;
static unsigned int next_name = 1;      /* every kind of object takes its names from here */
static pthread_mutex_t names_lock = PTHREAD_MUTEX_INITIALIZER;

static GLuint new_name( void )
{
    GLuint n;

    pthread_mutex_lock( &names_lock );
    n = next_name++;
    pthread_mutex_unlock( &names_lock );
    return n;
}

static const GLubyte *GL_APIENTRY fake_GetString( GLenum name )
{
    switch (name)
    {
    case GL_VERSION: return (const GLubyte *)"OpenGL ES 2.0 (host test)";
    case GL_VENDOR: return (const GLubyte *)"host test";
    case GL_RENDERER: return (const GLubyte *)"host test";
    case GL_SHADING_LANGUAGE_VERSION: return (const GLubyte *)"OpenGL ES GLSL ES 1.00";
    case GL_EXTENSIONS:
        return (const GLubyte *)"GL_OES_EGL_image GL_ANGLE_framebuffer_blit GL_OES_packed_depth_stencil "
                                "GL_OES_depth24 GL_OES_rgb8_rgba8";
    default: return NULL;
    }
}

/* pgl_core.c's direct call (-DglGetString=test_angle_glGetString) */
const GLubyte *GL_APIENTRY test_angle_glGetString( GLenum name )
{
    return fake_GetString( name );
}

static void GL_APIENTRY fake_GetIntegerv( GLenum pname, GLint *value )
{
    switch (pname)
    {
    case GL_FRAMEBUFFER_BINDING: *value = current ? (GLint)current->framebuffer : 0; break;
    case GL_RENDERBUFFER_BINDING: *value = current ? (GLint)current->renderbuffer : 0; break;
    case GL_MAX_TEXTURE_SIZE:
    case GL_MAX_RENDERBUFFER_SIZE: *value = 4096; break;
    case GL_DEPTH_BITS: *value = 24; break;
    default: *value = 8; break;   /* the other limits gl4es's probe reads */
    }
}

static void GL_APIENTRY fake_GetFloatv( GLenum pname, GLfloat *value )
{
    value[0] = 1.0f;
    if (pname == GL_ALIASED_LINE_WIDTH_RANGE || pname == GL_ALIASED_POINT_SIZE_RANGE) value[1] = 64.0f;
}

static void GL_APIENTRY fake_GetBooleanv( GLenum pname, GLboolean *value )
{
    (void)pname;
    *value = GL_FALSE;
}

static GLenum GL_APIENTRY fake_GetError( void )
{
    return GL_NO_ERROR;
}

static GLuint GL_APIENTRY fake_Create( GLenum type )
{
    (void)type;
    return new_name();
}

static GLuint GL_APIENTRY fake_CreateProgram( void )
{
    return new_name();
}

static void GL_APIENTRY fake_GetObjectiv( GLuint object, GLenum pname, GLint *value )
{
    (void)object;
    *value = pname == GL_COMPILE_STATUS || pname == GL_LINK_STATUS;
}

static void GL_APIENTRY fake_GetInfoLog( GLuint object, GLsizei size, GLsizei *length, GLchar *log )
{
    (void)object;
    if (length) *length = 0;
    if (size > 0 && log) log[0] = 0;
}

static void GL_APIENTRY fake_GetShaderPrecisionFormat( GLenum shader, GLenum precision, GLint *range, GLint *bits )
{
    (void)shader;
    (void)precision;
    range[0] = range[1] = 127;
    *bits = 23;
}

static GLenum GL_APIENTRY fake_CheckFramebufferStatus( GLenum target )
{
    (void)target;
    return GL_FRAMEBUFFER_COMPLETE;
}

static void GL_APIENTRY fake_Gen( GLsizei n, GLuint *names )
{
    for (GLsizei i = 0; i < n; i++) names[i] = new_name();
}

/* 16.2: the thread's next glGenFramebuffers faults, and the handler jumps to fault_jump */
static _Thread_local int fault_armed;
static _Thread_local sigjmp_buf fault_jump;

static void on_fault( int sig )
{
    (void)sig;
    siglongjmp( fault_jump, 1 );
}

static void GL_APIENTRY fake_GenFramebuffers( GLsizei n, GLuint *names )
{
    if (fault_armed)
    {
        fault_armed = 0;
        raise( SIGSEGV );
    }
    fake_Gen( n, names );
}

static void GL_APIENTRY fake_BindFramebuffer( GLenum target, GLuint framebuffer )
{
    (void)target;
    if (current) current->framebuffer = framebuffer;
}

/* GLES: deleting the bound framebuffer reverts the binding to 0 */
static void GL_APIENTRY fake_DeleteFramebuffers( GLsizei n, const GLuint *names )
{
    for (GLsizei i = 0; i < n; i++)
        if (current && names[i] && names[i] == current->framebuffer) current->framebuffer = 0;
}

static void GL_APIENTRY fake_BindRenderbuffer( GLenum target, GLuint renderbuffer )
{
    (void)target;
    if (current) current->renderbuffer = renderbuffer;
}

static void GL_APIENTRY fake_DeleteRenderbuffers( GLsizei n, const GLuint *names )
{
    for (GLsizei i = 0; i < n; i++)
        if (current && names[i] && names[i] == current->renderbuffer) current->renderbuffer = 0;
}

/* item 17: textures, shaders and programs, as much as gl4es's compile, link and draw read */

static void GL_APIENTRY fake_ActiveTexture( GLenum unit )
{
    if (current && unit >= GL_TEXTURE0 && unit < GL_TEXTURE0 + 8) current->unit = unit - GL_TEXTURE0;
}

static void GL_APIENTRY fake_BindTexture( GLenum target, GLuint texture )
{
    if (current && target == GL_TEXTURE_2D) current->texture_2d[current->unit] = texture;
}

/* the GLES name of the last texture given storage of each size the test uses */
static GLuint stored_256x1, stored_4x4, stored_8x8;

static void GL_APIENTRY fake_TexImage2D( GLenum target, GLint level, GLint internal, GLsizei width, GLsizei height,
                                         GLint border, GLenum format, GLenum type, const void *pixels )
{
    GLuint name = current ? current->texture_2d[current->unit] : 0;

    (void)target; (void)level; (void)internal; (void)border; (void)format; (void)type; (void)pixels;
    if (width == 256 && height == 1) stored_256x1 = name;
    if (width == 4 && height == 4) stored_4x4 = name;
    if (width == 8 && height == 8) stored_8x8 = name;
}

/* what gl4es gave GLES's glShaderSource (the converted source), by shader */
static struct { GLuint id; char *source; } shaders[64];
static struct { GLuint id; GLuint attached[4]; int count; } programs[32];

static char **shader_source( GLuint id )
{
    for (size_t i = 0; i < sizeof(shaders) / sizeof(shaders[0]); i++)
        if (shaders[i].id == id || !shaders[i].id)
        {
            shaders[i].id = id;
            return &shaders[i].source;
        }
    return NULL;
}

static void GL_APIENTRY fake_ShaderSource( GLuint shader, GLsizei count, const GLchar *const *strings, const GLint *lengths )
{
    char **slot = shader_source( shader );
    size_t len = 0;

    if (!slot) return;
    for (GLsizei i = 0; i < count; i++) len += lengths && lengths[i] >= 0 ? (size_t)lengths[i] : strlen( strings[i] );
    free( *slot );
    *slot = calloc( 1, len + 1 );
    for (GLsizei i = 0; i < count; i++)
        strncat( *slot, strings[i], lengths && lengths[i] >= 0 ? (size_t)lengths[i] : strlen( strings[i] ) );
}

static int program_index( GLuint id )
{
    for (int i = 0; i < (int)(sizeof(programs) / sizeof(programs[0])); i++)
        if (programs[i].id == id || !programs[i].id)
        {
            programs[i].id = id;
            return i;
        }
    return 0;
}

static void GL_APIENTRY fake_AttachShader( GLuint program, GLuint shader )
{
    int p = program_index( program );
    if (programs[p].count < 4) programs[p].attached[programs[p].count++] = shader;
}

/* a program's active uniforms: the samplers its attached shaders' converted sources declare, as
 * GLES would report them (every one a sampler2D, after the conversion) */
static int program_samplers( GLuint program, char names[][32], int max )
{
    int p = program_index( program ), n = 0;

    for (int s = 0; s < programs[p].count; s++)
    {
        char **src = shader_source( programs[p].attached[s] );
        for (const char *q = src && *src ? *src : ""; (q = strstr( q, "uniform sampler2D " )); )
        {
            int len = 0;
            q += strlen( "uniform sampler2D " );
            while (len < 31 && ((q[len] >= 'a' && q[len] <= 'z') || (q[len] >= '0' && q[len] <= '9') || q[len] == '_')) len++;
            if (n < max && len)
            {
                memcpy( names[n], q, len );
                names[n++][len] = 0;
            }
        }
    }
    return n;
}

static void GL_APIENTRY fake_GetProgramiv( GLuint program, GLenum pname, GLint *value )
{
    char names[8][32];

    switch (pname)
    {
    case GL_LINK_STATUS: *value = 1; break;
    case GL_ACTIVE_UNIFORMS: *value = program_samplers( program, names, 8 ); break;
    case GL_ACTIVE_ATTRIBUTES: *value = 1; break;
    case GL_ACTIVE_UNIFORM_MAX_LENGTH:
    case GL_ACTIVE_ATTRIBUTE_MAX_LENGTH: *value = 32; break;
    default: *value = 0; break;
    }
}

static void GL_APIENTRY fake_GetActiveUniform( GLuint program, GLuint index, GLsizei size, GLsizei *length,
                                               GLint *count, GLenum *type, GLchar *name )
{
    char names[8][32];
    int n = program_samplers( program, names, 8 );

    snprintf( name, size, "%s", (int)index < n ? names[index] : "" );
    if (length) *length = (GLsizei)strlen( name );
    *count = 1;
    *type = GL_SAMPLER_2D;
}

static GLint GL_APIENTRY fake_GetUniformLocation( GLuint program, const GLchar *name )
{
    char names[8][32];
    int n = program_samplers( program, names, 8 );

    for (int i = 0; i < n; i++) if (!strcmp( names[i], name )) return i;
    return -1;
}

static void GL_APIENTRY fake_GetActiveAttrib( GLuint program, GLuint index, GLsizei size, GLsizei *length,
                                              GLint *count, GLenum *type, GLchar *name )
{
    (void)program;
    (void)index;
    snprintf( name, size, "pos" );
    if (length) *length = 3;
    *count = 1;
    *type = GL_FLOAT_VEC4;
}

static GLint GL_APIENTRY fake_GetAttribLocation( GLuint program, const GLchar *name )
{
    (void)program;
    return strcmp( name, "pos" ) ? -1 : 0;
}

/* each unit's GL_TEXTURE_2D at the last draw */
static GLuint drawn_with[8];
static int draws;

static void GL_APIENTRY fake_DrawArrays( GLenum mode, GLint first, GLsizei count )
{
    (void)mode;
    (void)first;
    (void)count;
    if (current) memcpy( drawn_with, current->texture_2d, sizeof(drawn_with) );
    draws++;
}

/* every other GLES function: does nothing, returns 0 (the calls ignore extra arguments on the
 * host's ABI) */
static void *fake_nothing( void )
{
    return NULL;
}

typedef void (*fake_fn)( void );

static const struct { const char *name; fake_fn fn; } fake_gles[] =
{
    { "glGetString", (fake_fn)fake_GetString },
    { "glGetIntegerv", (fake_fn)fake_GetIntegerv },
    { "glGetFloatv", (fake_fn)fake_GetFloatv },
    { "glGetBooleanv", (fake_fn)fake_GetBooleanv },
    { "glGetError", (fake_fn)fake_GetError },
    { "glCreateShader", (fake_fn)fake_Create },
    { "glCreateProgram", (fake_fn)fake_CreateProgram },
    { "glGetShaderiv", (fake_fn)fake_GetObjectiv },
    { "glGetShaderInfoLog", (fake_fn)fake_GetInfoLog },
    { "glGetProgramInfoLog", (fake_fn)fake_GetInfoLog },
    { "glGetShaderPrecisionFormat", (fake_fn)fake_GetShaderPrecisionFormat },
    { "glCheckFramebufferStatus", (fake_fn)fake_CheckFramebufferStatus },
    { "glGenFramebuffers", (fake_fn)fake_GenFramebuffers },
    { "glGenRenderbuffers", (fake_fn)fake_Gen },
    { "glGenTextures", (fake_fn)fake_Gen },
    { "glGenBuffers", (fake_fn)fake_Gen },
    { "glBindFramebuffer", (fake_fn)fake_BindFramebuffer },
    { "glDeleteFramebuffers", (fake_fn)fake_DeleteFramebuffers },
    { "glBindRenderbuffer", (fake_fn)fake_BindRenderbuffer },
    { "glDeleteRenderbuffers", (fake_fn)fake_DeleteRenderbuffers },
    { "glActiveTexture", (fake_fn)fake_ActiveTexture },
    { "glBindTexture", (fake_fn)fake_BindTexture },
    { "glTexImage2D", (fake_fn)fake_TexImage2D },
    { "glShaderSource", (fake_fn)fake_ShaderSource },
    { "glAttachShader", (fake_fn)fake_AttachShader },
    { "glGetProgramiv", (fake_fn)fake_GetProgramiv },
    { "glGetActiveUniform", (fake_fn)fake_GetActiveUniform },
    { "glGetUniformLocation", (fake_fn)fake_GetUniformLocation },
    { "glGetActiveAttrib", (fake_fn)fake_GetActiveAttrib },
    { "glGetAttribLocation", (fake_fn)fake_GetAttribLocation },
    { "glDrawArrays", (fake_fn)fake_DrawArrays },
};

/* ---------------------------------------------------------------- the fake ANGLE's EGL */

static EGLBoolean EGLAPIENTRY fake_QueryDisplayAttribEXT( EGLDisplay dpy, EGLint attribute, EGLAttrib *value )
{
    (void)dpy;
    (void)attribute;
    *value = 1;
    return EGL_TRUE;
}

static const char *EGLAPIENTRY fake_QueryDeviceStringEXT( EGLDeviceEXT device, EGLint name )
{
    (void)device;
    (void)name;
    return "EGL_ANGLE_device_metal";
}

__eglMustCastToProperFunctionPointerType EGLAPIENTRY eglGetProcAddress( const char *name )
{
    if (!strcmp( name, "eglQueryDisplayAttribEXT" )) return (fake_fn)fake_QueryDisplayAttribEXT;
    if (!strcmp( name, "eglQueryDeviceStringEXT" )) return (fake_fn)fake_QueryDeviceStringEXT;
    for (size_t i = 0; i < sizeof(fake_gles) / sizeof(fake_gles[0]); i++)
        if (!strcmp( name, fake_gles[i].name )) return fake_gles[i].fn;
    return (fake_fn)fake_nothing;
}

const char *EGLAPIENTRY eglQueryString( EGLDisplay dpy, EGLint name )
{
    (void)name;
    if (dpy == EGL_NO_DISPLAY) return "EGL_EXT_device_query EGL_EXT_platform_base";
    return "EGL_KHR_create_context EGL_KHR_surfaceless_context EGL_KHR_no_config_context EGL_KHR_image_base "
           "EGL_ANGLE_metal_texture_client_buffer EGL_ANGLE_metal_shared_event_sync";
}

EGLDisplay EGLAPIENTRY eglGetPlatformDisplay( EGLenum platform, void *native, const EGLAttrib *attribs )
{
    (void)platform;
    (void)native;
    (void)attribs;
    return (EGLDisplay)(uintptr_t)1;
}

EGLBoolean EGLAPIENTRY eglInitialize( EGLDisplay dpy, EGLint *major, EGLint *minor )
{
    (void)dpy;
    *major = 1;
    *minor = 5;
    return EGL_TRUE;
}

EGLint EGLAPIENTRY eglGetError( void )
{
    return EGL_SUCCESS;
}

EGLContext EGLAPIENTRY eglCreateContext( EGLDisplay dpy, EGLConfig config, EGLContext share, const EGLint *attribs )
{
    (void)dpy;
    (void)config;
    (void)share;
    (void)attribs;
    return calloc( 1, sizeof(struct fake_context) );
}

EGLBoolean EGLAPIENTRY eglMakeCurrent( EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx )
{
    (void)dpy;
    (void)draw;
    (void)read;
    current = ctx;
    return EGL_TRUE;
}

/* the shells stay (a context destroyed while current elsewhere is still used there) */
EGLBoolean EGLAPIENTRY eglDestroyContext( EGLDisplay dpy, EGLContext ctx )
{
    (void)dpy;
    (void)ctx;
    return EGL_TRUE;
}

EGLBoolean EGLAPIENTRY eglReleaseThread( void )
{
    current = NULL;
    return EGL_TRUE;
}

/* ---------------------------------------------------------------- the fake Metal side */

int pgl_metal_init( EGLDeviceEXT device, char *name, size_t name_size, const char **why )
{
    (void)device;
    (void)why;
    snprintf( name, name_size, "host test GPU" );
    return 0;
}

int pgl_present_swap( pgl_drawable *d, int visible )
{
    (void)d;
    (void)visible;
    return 1;
}

void pgl_present_detach( pgl_drawable *d ) { (void)d; }
void pgl_present_stop( pgl_drawable *d ) { (void)d; }
void pgl_present_destroy( pgl_drawable *d ) { d->present = NULL; }

/* ---------------------------------------------------------------- gl4es, as opengl32 calls it */

static struct
{
    void (*GenFramebuffers)( GLsizei, GLuint * );
    void (*DeleteFramebuffers)( GLsizei, const GLuint * );
    void (*BindFramebuffer)( GLenum, GLuint );
    void (*GetIntegerv)( GLenum, GLint * );
    /* item 17 */
    GLuint (*CreateShader)( GLenum );
    void (*ShaderSource)( GLuint, GLsizei, const GLchar *const *, const GLint * );
    void (*CompileShader)( GLuint );
    void (*GetShaderiv)( GLuint, GLenum, GLint * );
    GLuint (*CreateProgram)( void );
    void (*AttachShader)( GLuint, GLuint );
    void (*LinkProgram)( GLuint );
    void (*UseProgram)( GLuint );
    GLint (*GetUniformLocation)( GLuint, const GLchar * );
    void (*Uniform1i)( GLint, GLint );
    void (*GenTextures)( GLsizei, GLuint * );
    void (*BindTexture)( GLenum, GLuint );
    void (*ActiveTexture)( GLenum );
    void (*TexImage1D)( GLenum, GLint, GLint, GLsizei, GLint, GLenum, GLenum, const void * );
    void (*TexImage2D)( GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void * );
    void (*EnableVertexAttribArray)( GLuint );
    void (*VertexAttribPointer)( GLuint, GLint, GLenum, GLboolean, GLsizei, const void * );
    void (*DrawArrays)( GLenum, GLint, GLsizei );
} gl;

static void load_gl( void )
{
#define LOAD( f ) CHECK( (gl.f = (typeof(gl.f))pgl_get_proc_address( "gl" #f )) != NULL, "no gl" #f )
    LOAD( GenFramebuffers );
    LOAD( DeleteFramebuffers );
    LOAD( BindFramebuffer );
    LOAD( GetIntegerv );
    LOAD( CreateShader );
    LOAD( ShaderSource );
    LOAD( CompileShader );
    LOAD( GetShaderiv );
    LOAD( CreateProgram );
    LOAD( AttachShader );
    LOAD( LinkProgram );
    LOAD( UseProgram );
    LOAD( GetUniformLocation );
    LOAD( Uniform1i );
    LOAD( GenTextures );
    LOAD( BindTexture );
    LOAD( ActiveTexture );
    LOAD( TexImage1D );
    LOAD( TexImage2D );
    LOAD( EnableVertexAttribArray );
    LOAD( VertexAttribPointer );
    LOAD( DrawArrays );
#undef LOAD
}

static GLint get_integer( GLenum pname )
{
    GLint value = -1;
    gl.GetIntegerv( pname, &value );
    return value;
}

/* ---------------------------------------------------------------- 16.1 in gl4es */

static int owner_a;

static void test_delete_bound( void )
{
    struct pgl_context_request req = { 2, 1, 0, 0, 0, 0 };
    pgl_context *ctx = pgl_context_create( NULL, &req, &owner_a );
    GLuint fb = 0;

    CHECK( ctx != NULL, "no context" );
    if (!ctx) return;
    CHECK( pgl_make_current( ctx, NULL ), "make current" );

    /* bound as GL_FRAMEBUFFER */
    gl.GenFramebuffers( 1, &fb );
    gl.BindFramebuffer( GL_FRAMEBUFFER, fb );
    CHECK( get_integer( GL_FRAMEBUFFER_BINDING ) == (GLint)fb, "binding %d, not %u", get_integer( GL_FRAMEBUFFER_BINDING ), fb );
    gl.DeleteFramebuffers( 1, &fb );
    CHECK( get_integer( GL_FRAMEBUFFER_BINDING ) == 0, "after the delete, binding %d", get_integer( GL_FRAMEBUFFER_BINDING ) );
    CHECK( get_integer( T_READ_FRAMEBUFFER_BINDING ) == 0, "after the delete, read binding %d",
           get_integer( T_READ_FRAMEBUFFER_BINDING ) );
    CHECK( current->framebuffer == 0, "GLES still has %u bound", current->framebuffer );

    /* draw and read bound apart, as opengl32's pop_default_fbo binds a drawable's FBO */
    gl.GenFramebuffers( 1, &fb );
    gl.BindFramebuffer( T_DRAW_FRAMEBUFFER, fb );
    gl.BindFramebuffer( T_READ_FRAMEBUFFER, fb );
    CHECK( get_integer( T_DRAW_FRAMEBUFFER_BINDING ) == (GLint)fb, "draw binding" );
    CHECK( get_integer( T_READ_FRAMEBUFFER_BINDING ) == (GLint)fb, "read binding" );
    gl.DeleteFramebuffers( 1, &fb );
    CHECK( get_integer( T_DRAW_FRAMEBUFFER_BINDING ) == 0, "draw binding %d after the delete",
           get_integer( T_DRAW_FRAMEBUFFER_BINDING ) );
    CHECK( get_integer( T_READ_FRAMEBUFFER_BINDING ) == 0, "read binding %d after the delete",
           get_integer( T_READ_FRAMEBUFFER_BINDING ) );

    /* framebuffer 0 binds again, and a new one */
    gl.BindFramebuffer( GL_FRAMEBUFFER, 0 );
    CHECK( get_integer( GL_FRAMEBUFFER_BINDING ) == 0, "binding 0" );
    gl.GenFramebuffers( 1, &fb );
    gl.BindFramebuffer( GL_FRAMEBUFFER, fb );
    CHECK( get_integer( GL_FRAMEBUFFER_BINDING ) == (GLint)fb, "a new framebuffer binds" );
    CHECK( current->framebuffer == fb, "GLES has %u bound, not %u", current->framebuffer, fb );
    gl.BindFramebuffer( GL_FRAMEBUFFER, 0 );
    gl.DeleteFramebuffers( 1, &fb );

    pgl_make_current( NULL, NULL );
    pgl_context_destroy( ctx );
    printf( "PASS-STEP deleting a bound framebuffer in gl4es\n" );
}

/* ---------------------------------------------------------------- 16.1 in pgl */

/* win32u's context_sync_drawables: the driver's make_current, then set_context(private); then
 * opengl32's make_context_current: pop_default_fbo, the program having framebuffer 0 bound */
static GLuint wgl_make_current( pgl_context *ctx, pgl_drawable *d )
{
    GLuint fbo;

    CHECK( pgl_make_current( ctx, d ), "pgl_make_current" );
    fbo = pgl_drawable_attach( d );
    gl.BindFramebuffer( T_DRAW_FRAMEBUFFER, fbo );
    gl.BindFramebuffer( T_READ_FRAMEBUFFER, fbo );
    return fbo;
}

/* win32u's context_unset_current: set_context(NULL) with the context still current, then the
 * driver's make_current(NULL) */
static void wgl_release( pgl_drawable *d )
{
    pgl_drawable_detach( d );
    CHECK( pgl_make_current( NULL, NULL ), "release" );
}

static void test_current_release_current( void )
{
    struct pgl_context_request req = { 2, 1, 0, 0, 0, 0 };
    pgl_context *ctx = pgl_context_create( NULL, &req, &owner_a );
    pgl_drawable *d = pgl_drawable_create( 0x20030, 0, 640, 480, &owner_a );
    GLuint first, second;

    CHECK( ctx && d, "no context or drawable" );
    if (!ctx || !d) return;

    first = wgl_make_current( ctx, d );
    CHECK( first != 0, "no framebuffer at the first make-current" );
    CHECK( get_integer( GL_FRAMEBUFFER_BINDING ) == (GLint)first, "first: binding %d, not %u",
           get_integer( GL_FRAMEBUFFER_BINDING ), first );
    CHECK( current->framebuffer == first, "first: GLES has %u bound", current->framebuffer );

    wgl_release( d );

    /* the second make-current: pgl_drawable_attach reads gl4es's binding first */
    second = wgl_make_current( ctx, d );
    CHECK( second != 0, "no framebuffer at the second make-current" );
    CHECK( get_integer( GL_FRAMEBUFFER_BINDING ) == (GLint)second, "second: binding %d, not %u",
           get_integer( GL_FRAMEBUFFER_BINDING ), second );
    CHECK( current->framebuffer == second, "second: GLES has %u bound", current->framebuffer );

    /* and a third, after a release, to be sure nothing is left behind */
    wgl_release( d );
    CHECK( wgl_make_current( ctx, d ) != 0, "no framebuffer at the third make-current" );
    wgl_release( d );

    pgl_drawable_release( d );
    pgl_context_destroy( ctx );
    printf( "PASS-STEP make-current, release, make-current on one context\n" );
}

/* ---------------------------------------------------------------- 16.2 */

static int owner_b;
static pgl_drawable *faulted;   /* the drawable whose lock the faulting thread leaves held */

/* 1 when pgl_drawable_attach( faulted ) faulted (in gl4es's glGenFramebuffers, its lock held) */
static int attach_faults( void )
{
    if (sigsetjmp( fault_jump, 1 )) return 1;
    fault_armed = 1;
    pgl_drawable_attach( faulted );
    fault_armed = 0;
    return 0;
}

/* the program's thread: its make-current faults in pgl_drawable_attach, its next unix call, a
 * release at its end, and it ends with the lock held */
static void *faulting_thread( void *arg )
{
    struct pgl_context_request req = { 2, 1, 0, 0, 0, 0 };
    pgl_context *ctx = pgl_context_create( NULL, &req, &owner_b );
    struct timespec start;
    long long ms;

    (void)arg;
    CHECK( ctx != NULL, "no context" );
    if (!ctx) return NULL;
    CHECK( pgl_make_current( ctx, faulted ), "make current" );
    CHECK( attach_faults(), "the attach didn't fault" );

    /* its next unix calls (pgl_call_in_pool): the line once */
    pgl_unix_call_begin();
    pgl_unix_call_begin();
    CHECK( log_count( "a unix call faulted in pgl_drawable_attach with drawable" ) == 1,
           "%d lines for the fault", log_count( "a unix call faulted in pgl_drawable_attach with drawable" ) );

    /* a release on the same thread (win32u's set_context(NULL), as at its end): at once */
    clock_gettime( CLOCK_MONOTONIC, &start );
    pgl_drawable_detach( faulted );
    ms = ms_since( &start );
    CHECK( ms < 100, "the detach on the holding thread took %lld ms", ms );
    CHECK( log_count( "pgl_drawable_detach skips drawable" ) == 1, "no line for the detach" );
    CHECK( log_count( "(this one) (0 ms waited)" ) == 1, "the detach's line doesn't name this thread" );
    return NULL;
}

/* another thread holds the lock for a while (a swap): the timed try waits for it */
static void *busy_thread( void *arg )
{
    static const struct timespec hold = { 0, 150000000 };
    pgl_drawable *d = arg;

    pgl_drawable_lock( d, "pgl_drawable_swap" );
    nanosleep( &hold, NULL );
    pgl_drawable_unlock( d );
    return NULL;
}

static void test_fault_with_lock_held( void )
{
    static const struct timespec settle = { 0, 30000000 };
    unsigned int contexts = 0, drawables = 0;
    struct sigaction sa;
    struct timespec start;
    pgl_drawable *busy;
    pthread_t thread;
    long long ms;
    int lines;

    memset( &sa, 0, sizeof(sa) );
    sa.sa_handler = on_fault;
    sigemptyset( &sa.sa_mask );
    sigaction( SIGSEGV, &sa, NULL );

    /* a lock held by a live thread for 150 ms is waited for, and taken: no line */
    busy = pgl_drawable_create( 0x30040, 0, 64, 64, &owner_b );
    pthread_create( &thread, NULL, busy_thread, busy );
    nanosleep( &settle, NULL );
    lines = log_count( "skips drawable" );
    clock_gettime( CLOCK_MONOTONIC, &start );
    pgl_drawable_stop_presenting( busy );
    ms = ms_since( &start );
    pthread_join( thread, NULL );
    CHECK( ms >= 50 && ms < 400, "stop_presenting waited %lld ms for a lock held 150 ms", ms );
    CHECK( log_count( "skips drawable" ) == lines, "a busy lock was skipped" );

    /* the program's thread faults with the lock held and ends */
    faulted = pgl_drawable_create( 0x20030, 0, 640, 480, &owner_b );
    pthread_create( &thread, NULL, faulting_thread, NULL );
    pthread_join( thread, NULL );

    /* the program's end (spec 09 D1, on another thread): completes within the wait, logs */
    clock_gettime( CLOCK_MONOTONIC, &start );
    pgl_process_ended( &owner_b, &contexts, &drawables );
    ms = ms_since( &start );
    CHECK( ms >= 450 && ms < 3000, "the end took %lld ms", ms );
    CHECK( contexts == 1 && drawables == 2, "the end counted %u contexts and %u drawables", contexts, drawables );
    CHECK( log_count( "pgl_process_ended skips drawable" ) == 1, "no line for the end" );
    CHECK( log_count( "its lock is held by pgl_drawable_attach on thread" ) == 2,
           "the lines don't name pgl_drawable_attach" );

    /* the drawable's last reference goes (win32u's release): skipped too, never freed */
    clock_gettime( CLOCK_MONOTONIC, &start );
    pgl_drawable_release( faulted );
    ms = ms_since( &start );
    CHECK( ms >= 450 && ms < 3000, "the release took %lld ms", ms );
    CHECK( log_count( "pgl_drawable_release skips drawable" ) == 1, "no line for the release" );

    /* the drawable a live thread held goes normally */
    pgl_drawable_release( busy );
    CHECK( log_count( "skips drawable" ) == 3, "%d skip lines", log_count( "skips drawable" ) );
    CHECK( log_count( "a unix call faulted" ) == 1, "the fault line not once" );
    signal( SIGSEGV, SIG_DFL );
    printf( "PASS-STEP a fault with a drawable's lock held; the end and release paths\n" );
}

/* ---------------------------------------------------------------- item 17 */

#define T_TEXTURE_1D 0x0DE0

static GLuint compile( GLenum type, const char *source )
{
    GLuint shader = gl.CreateShader( type );
    GLint ok = 0;

    gl.ShaderSource( shader, 1, &source, NULL );
    gl.CompileShader( shader );
    gl.GetShaderiv( shader, GL_COMPILE_STATUS, &ok );
    CHECK( ok, "a shader didn't compile" );
    return shader;
}

/* the converted source gl4es gave GLES for the last shader compiled (fake_ShaderSource) */
static const char *last_converted( void )
{
    const char *last = "";
    for (size_t i = 0; i < sizeof(shaders) / sizeof(shaders[0]) && shaders[i].id; i++)
        if (shaders[i].source) last = shaders[i].source;
    return last;
}

static GLuint link( GLuint vertex, GLuint fragment )
{
    GLuint program = gl.CreateProgram();

    gl.AttachShader( program, vertex );
    gl.AttachShader( program, fragment );
    gl.LinkProgram( program );
    return program;
}

static void test_shader_1d( void )
{
    static const char vertex_src[] =
        "attribute vec4 pos;\n"
        "void main() { gl_Position = pos; }\n";
    /* wined3d's palette look-up, as before spec 19 A26: the index from a 2D texture, the colour
     * from a 1D one */
    static const char palette_src[] =
        "uniform sampler2D img;\n"
        "uniform sampler1D pal;\n"
        "void main() { gl_FragColor = texture1D(pal, texture2D(img, vec2(0.5)).r); }\n";
    static const char plain_src[] =
        "uniform sampler2D other;\n"
        "void main() { gl_FragColor = texture2D(other, vec2(0.5)); }\n";
    static const char shadow_src[] =
        "uniform sampler1DShadow depth;\n"
        "void main() { gl_FragColor = shadow1D(depth, vec3(0.5)); }\n";
    static const GLfloat triangle[12] = { 0 };
    struct pgl_context_request req = { 2, 1, 0, 0, 0, 0 };
    pgl_context *ctx = pgl_context_create( NULL, &req, &owner_a );
    GLuint vertex, fragment, palette, plain, textures[3];
    const char *converted;

    CHECK( ctx != NULL, "no context" );
    if (!ctx) return;
    CHECK( pgl_make_current( ctx, NULL ), "make current" );

    /* the rewrite, as GLES gets it */
    vertex = compile( GL_VERTEX_SHADER, vertex_src );
    fragment = compile( GL_FRAGMENT_SHADER, palette_src );
    converted = last_converted();
    CHECK( !strstr( converted, "sampler1D" ), "GLES got sampler1D:\n%s", converted );
    CHECK( strstr( converted, "uniform sampler2D pal;" ) != NULL, "pal isn't a sampler2D:\n%s", converted );
    /* (gl4es's preprocessor writes the program's 0.5 as 0.500000) */
    CHECK( strstr( converted, "_gl4es_texture1D(pal, texture2D(img, vec2(" ) != NULL, "the call:\n%s", converted );
    CHECK( strstr( converted, "vec4 _gl4es_texture1D(sampler2D s, float c) {" ) != NULL, "no helper:\n%s", converted );
    palette = link( vertex, fragment );

    /* sampler1DShadow: left, and the line once */
    compile( GL_FRAGMENT_SHADER, shadow_src );
    CHECK( strstr( last_converted(), "uniform sampler1DShadow depth;" ) != NULL, "the shadow sampler changed" );
    compile( GL_FRAGMENT_SHADER, shadow_src );
    CHECK( log_count( "[gl4es] a fragment shader uses sampler1DShadow: left as it is" ) == 1,
           "%d lines for sampler1DShadow", log_count( "[gl4es] a fragment shader uses sampler1DShadow" ) );

    /* unit 1 has a 1D texture (256 x 1) and a 2D one (4 x 4), unit 0 the index image (8 x 8) */
    gl.GenTextures( 3, textures );
    gl.ActiveTexture( GL_TEXTURE1 );
    gl.BindTexture( T_TEXTURE_1D, textures[0] );
    gl.TexImage1D( T_TEXTURE_1D, 0, GL_RGBA, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL );
    gl.BindTexture( GL_TEXTURE_2D, textures[1] );
    gl.TexImage2D( GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL );
    gl.ActiveTexture( GL_TEXTURE0 );
    gl.BindTexture( GL_TEXTURE_2D, textures[2] );
    gl.TexImage2D( GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL );
    CHECK( stored_256x1 && stored_4x4 && stored_8x8 && stored_256x1 != stored_4x4,
           "storage: 1D %u, 2D %u, index %u", stored_256x1, stored_4x4, stored_8x8 );

    gl.EnableVertexAttribArray( 0 );
    gl.VertexAttribPointer( 0, 4, GL_FLOAT, GL_FALSE, 0, triangle );

    /* the palette program: unit 1 draws with its 1D texture, unit 0 with the image */
    gl.UseProgram( palette );
    gl.Uniform1i( gl.GetUniformLocation( palette, "img" ), 0 );
    gl.Uniform1i( gl.GetUniformLocation( palette, "pal" ), 1 );
    draws = 0;
    gl.DrawArrays( GL_TRIANGLES, 0, 3 );
    CHECK( draws == 1, "%d draws reached GLES", draws );
    CHECK( drawn_with[1] == stored_256x1, "unit 1 drew with %u, not the 1D texture %u (the 2D one is %u)",
           drawn_with[1], stored_256x1, stored_4x4 );
    CHECK( drawn_with[0] == stored_8x8, "unit 0 drew with %u, not %u", drawn_with[0], stored_8x8 );

    /* a program sampling unit 1 as 2D next: the 2D texture again */
    plain = link( vertex, compile( GL_FRAGMENT_SHADER, plain_src ) );
    gl.UseProgram( plain );
    gl.Uniform1i( gl.GetUniformLocation( plain, "other" ), 1 );
    gl.DrawArrays( GL_TRIANGLES, 0, 3 );
    CHECK( draws == 2, "%d draws reached GLES", draws );
    CHECK( drawn_with[1] == stored_4x4, "unit 1 then drew with %u, not the 2D texture %u", drawn_with[1], stored_4x4 );

    /* and the palette program again */
    gl.UseProgram( palette );
    gl.DrawArrays( GL_TRIANGLES, 0, 3 );
    CHECK( drawn_with[1] == stored_256x1, "unit 1 drew with %u the second time, not %u", drawn_with[1], stored_256x1 );

    gl.UseProgram( 0 );
    pgl_make_current( NULL, NULL );
    pgl_context_destroy( ctx );
    printf( "PASS-STEP sampler1D and texture1D: the rewrite and the unit's 1D texture\n" );
}

/* with arguments, only the steps named (delete, current, fault, shader1d) */
static int wanted( int argc, char **argv, const char *name )
{
    if (argc < 2) return 1;
    for (int i = 1; i < argc; i++) if (!strcmp( argv[i], name )) return 1;
    return 0;
}

int main( int argc, char **argv )
{
    setvbuf( stdout, NULL, _IONBF, 0 );
    pgl_set_log( capture );
    CHECK( pgl_init() == 0, "pgl_init failed" );
    if (failures) return 1;
    load_gl();
    if (failures) return 1;

    if (wanted( argc, argv, "delete" )) test_delete_bound();
    if (wanted( argc, argv, "current" )) test_current_release_current();
    if (wanted( argc, argv, "shader1d" )) test_shader_1d();
    if (wanted( argc, argv, "fault" )) test_fault_with_lock_held();

    printf( "%d checks, %d failures\n", checks, failures );
    return failures ? 1 : 0;
}
