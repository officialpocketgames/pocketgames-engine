// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 19 follow-up A14, test driver: compiles one HLSL file with vkd3d-shader as Wine's
// D3DCompile does (vkd3d-utils' D3DCompile2VKD3D: HLSL source, the API version option, entry
// "main"), prints the compiler's messages to stderr and the disassembly of the result to stdout.
//   hlslc [-p profile] file.hlsl     (default profile ps_5_0; exit status 1 on a failed compile)
// Profiles below 4.0 (A15's ps_2_0 check) compile to and disassemble Direct3D 9 bytecode.
// -s (A16) also prints the input and output signatures (".param" lines) before the code.
// -b (A17) compiles as D3DCompile does with D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY (0x1000):
// vkd3d-utils passes it on as the backward-compatibility option mapping semantic names.
// -c (A19) also prints the constant table of Direct3D 9 bytecode as d3dcompiler's dump writes it
// (compile_failure_dump.h), before the code.
// -D name=value (A27) passes a macro as D3D_SHADER_MACRO does (vkd3d-utils hands them to the
// preprocessor as they are); in the value, \n is a newline, \t a tab and \\ a backslash, and name=@path
// takes the value from the file's bytes exactly. -E only
// preprocesses and prints the result. #include files are opened next to the main file.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vkd3d_shader.h>
#include "compile_failure_dump.h"

#define MAX_MACROS 32

static char include_dir[4096];

static char *read_file(const char *path, size_t *size);

static int open_include(const char *filename, bool local, const char *parent_data, void *context,
        struct vkd3d_shader_code *code)
{
    char path[8192];
    size_t size;
    char *data;

    (void)local;
    (void)parent_data;
    (void)context;
    snprintf(path, sizeof(path), "%s%s", include_dir, filename);
    if (!(data = read_file(path, &size)))
        return VKD3D_ERROR;
    code->code = data;
    code->size = size;
    return VKD3D_OK;
}

static void close_include(const struct vkd3d_shader_code *code, void *context)
{
    (void)context;
    free((void *)code->code);
}

/* "name=value" as a macro; \n and \\ in the value are a newline and a backslash */
static int parse_macro(const char *arg, struct vkd3d_shader_macro *macro)
{
    const char *eq = strchr(arg, '=');
    char *name, *value, *out;

    if (!eq || eq == arg || !(name = malloc((size_t)(eq - arg) + 1)))
        return 0;
    memcpy(name, arg, (size_t)(eq - arg));
    name[eq - arg] = 0;
    /* name=@path: the value is the file's bytes exactly */
    if (eq[1] == '@')
    {
        size_t size;

        if (!(value = read_file(eq + 2, &size)))
            return 0;
        macro->name = name;
        macro->value = value;
        return 1;
    }
    if (!(value = malloc(strlen(eq) + 1)))
        return 0;
    for (out = value, ++eq; *eq; ++eq)
    {
        if (eq[0] == '\\' && eq[1] == 'n')
            *out++ = '\n', ++eq;
        else if (eq[0] == '\\' && eq[1] == 't')
            *out++ = '\t', ++eq;
        else if (eq[0] == '\\' && eq[1] == '\\')
            *out++ = '\\', ++eq;
        else
            *out++ = *eq;
    }
    *out = 0;
    macro->name = name;
    macro->value = value;
    return 1;
}

static char *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    char *data;
    long n;

    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) || (n = ftell(f)) < 0 || fseek(f, 0, SEEK_SET))
    {
        fclose(f);
        return NULL;
    }
    if (!(data = malloc((size_t)n + 1)) || fread(data, 1, (size_t)n, f) != (size_t)n)
    {
        free(data);
        fclose(f);
        return NULL;
    }
    fclose(f);
    data[n] = 0;
    *size = (size_t)n;
    return data;
}

int main(int argc, char **argv)
{
    struct vkd3d_shader_compile_option options[2] =
    {
        {VKD3D_SHADER_COMPILE_OPTION_API_VERSION, VKD3D_SHADER_API_VERSION_1_19},
        {VKD3D_SHADER_COMPILE_OPTION_BACKWARD_COMPATIBILITY, VKD3D_SHADER_COMPILE_OPTION_BACKCOMPAT_MAP_SEMANTIC_NAMES},
    };
    unsigned int option_count = 1;
    struct vkd3d_shader_compile_option formatting = {VKD3D_SHADER_COMPILE_OPTION_FORMATTING,
            VKD3D_SHADER_COMPILE_OPTION_FORMATTING_INDENT | VKD3D_SHADER_COMPILE_OPTION_FORMATTING_HEADER
            | VKD3D_SHADER_COMPILE_OPTION_FORMATTING_IO_SIGNATURES};
    int signatures = 0, ctab = 0, preprocess_only = 0;
    struct vkd3d_shader_macro macros[MAX_MACROS];
    struct vkd3d_shader_preprocess_info pp_info;
    unsigned int macro_count = 0;
    const char *slash;
    struct vkd3d_shader_hlsl_source_info hlsl_info;
    struct vkd3d_shader_compile_info info;
    struct vkd3d_shader_code dxbc, text;
    const char *profile = "ps_5_0", *path = NULL;
    enum vkd3d_shader_target_type target = VKD3D_SHADER_TARGET_DXBC_TPF;
    char *messages = NULL, *src;
    size_t size;
    int i, ret;

    for (i = 1; i < argc; ++i)
    {
        if (!strcmp(argv[i], "-p") && i + 1 < argc)
            profile = argv[++i];
        else if (!strcmp(argv[i], "-s"))
            signatures = 1;
        else if (!strcmp(argv[i], "-b"))
            option_count = 2;
        else if (!strcmp(argv[i], "-c"))
            ctab = 1;
        else if (!strcmp(argv[i], "-E"))
            preprocess_only = 1;
        else if (!strcmp(argv[i], "-D") && i + 1 < argc && macro_count < MAX_MACROS)
        {
            if (!parse_macro(argv[++i], &macros[macro_count++]))
            {
                fprintf(stderr, "bad macro %s\n", argv[i]);
                return 2;
            }
        }
        else
            path = argv[i];
    }
    if (!path || !(src = read_file(path, &size)))
    {
        fprintf(stderr, "usage: hlslc [-s] [-b] [-c] [-E] [-D name=value]... [-p profile] file.hlsl\n");
        return 2;
    }
    if ((slash = strrchr(path, '/')) && (size_t)(slash - path) + 2 <= sizeof(include_dir))
    {
        memcpy(include_dir, path, (size_t)(slash - path) + 1);
        include_dir[slash - path + 1] = 0;
    }

    memset(&pp_info, 0, sizeof(pp_info));
    pp_info.type = VKD3D_SHADER_STRUCTURE_TYPE_PREPROCESS_INFO;
    pp_info.macros = macros;
    pp_info.macro_count = macro_count;
    pp_info.pfn_open_include = open_include;
    pp_info.pfn_close_include = close_include;

    memset(&hlsl_info, 0, sizeof(hlsl_info));
    hlsl_info.type = VKD3D_SHADER_STRUCTURE_TYPE_HLSL_SOURCE_INFO;
    hlsl_info.next = &pp_info;
    hlsl_info.profile = profile;
    hlsl_info.entry_point = "main";

    memset(&info, 0, sizeof(info));
    info.type = VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;
    info.next = &hlsl_info;
    info.source.code = src;
    info.source.size = size;
    info.source_type = VKD3D_SHADER_SOURCE_HLSL;
    if (strlen(profile) > 3 && profile[3] >= '1' && profile[3] <= '3')
        target = VKD3D_SHADER_TARGET_D3D_BYTECODE;
    info.target_type = target;
    info.options = options;
    info.option_count = option_count;
    info.log_level = VKD3D_SHADER_LOG_INFO;
    info.source_name = path;

    if (preprocess_only)
    {
        info.next = &pp_info;
        info.target_type = VKD3D_SHADER_TARGET_NONE;
        ret = vkd3d_shader_preprocess(&info, &text, &messages);
        if (messages)
            fputs(messages, stderr);
        vkd3d_shader_free_messages(messages);
        free(src);
        if (ret < 0)
            return 1;
        fwrite(text.code, 1, text.size, stdout);
        vkd3d_shader_free_shader_code(&text);
        return 0;
    }

    ret = vkd3d_shader_compile(&info, &dxbc, &messages);
    if (messages)
        fputs(messages, stderr);
    vkd3d_shader_free_messages(messages);
    free(src);
    if (ret < 0)
        return 1;

    if (ctab && target == VKD3D_SHADER_TARGET_D3D_BYTECODE)
    {
        struct compile_dump_out out = {NULL, 0, 0};

        compile_dump_ctab(&out, dxbc.code, dxbc.size);
        if ((out.buf = malloc(out.len)))
        {
            out.size = out.len;
            out.len = 0;
            compile_dump_ctab(&out, dxbc.code, dxbc.size);
            fwrite(out.buf, 1, out.len, stdout);
            free(out.buf);
        }
    }

    memset(&info, 0, sizeof(info));
    info.type = VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;
    info.source = dxbc;
    info.source_type = target == VKD3D_SHADER_TARGET_D3D_BYTECODE
            ? VKD3D_SHADER_SOURCE_D3D_BYTECODE : VKD3D_SHADER_SOURCE_DXBC_TPF;
    info.target_type = VKD3D_SHADER_TARGET_D3D_ASM;
    if (signatures)
    {
        info.options = &formatting;
        info.option_count = 1;
    }
    info.log_level = VKD3D_SHADER_LOG_INFO;
    messages = NULL;
    ret = vkd3d_shader_compile(&info, &text, &messages);
    if (messages)
        fputs(messages, stderr);
    vkd3d_shader_free_messages(messages);
    vkd3d_shader_free_shader_code(&dxbc);
    if (ret < 0)
        return 1;
    fwrite(text.code, 1, text.size, stdout);
    vkd3d_shader_free_shader_code(&text);
    return 0;
}
