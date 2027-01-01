// MS-PL. Writes kmd/hw/gen4/gen4_gdi_shaders.hxx: the programs that the kernel driver draws GDI
// operations with on Gen 4. Mesa's compiler for the chip makes them from the NIR below, so this
// links with a finished build of mesa-fri915. gen4-gdi-shaders.ps1 does that.
//
// Every program gets four inputs that are the same for all pixels:
//   v[0] scale x, y and the place of the first pixel in the source
//   v[1] left and top of the drawing on the screen, 1 / width and 1 / height of texture 1
//   v[2] and v[3] colors, or numbers
// Surface 0 is the target, the others are textures. All of them have to be read at the exact texel. The chip has a message for
// that, which takes whole numbers, but it is less than half as fast as an ordinary sample on a Q45. So the programs compute the
// texel themselves and then sample its center, without a filter. The sampler clamps what lies past the end.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "util/ralloc.h"
#include "compiler/glsl_types.h"
#include "compiler/nir/nir_builder.h"
#include "dev/intel_debug.h"
#include "dev/intel_device_info.h"
#include "compiler/elk/elk_compiler.h"
#include "compiler/elk/elk_nir.h"

// Nothing here talks to a driver.
int i915_wddm_ioctl(int fd, unsigned long request, void *arg);
int i915_wddm_ioctl(int fd, unsigned long request, void *arg) { return -1; }

#define INPUTS 4

struct shader
{
    nir_builder b;
    nir_def *v[INPUTS];
    nir_variable *out;
};

// At counts texels and has no fraction. Part is 1 / size of the texture.
static nir_def *fetch(nir_builder *b, unsigned surface, nir_def *at, nir_def *part)
{
    nir_tex_instr *tex = nir_tex_instr_create(b->shader, 1);
    tex->op = nir_texop_tex;
    tex->sampler_dim = GLSL_SAMPLER_DIM_2D;
    tex->dest_type = nir_type_float32;
    tex->coord_components = 2;
    tex->texture_index = surface;
    tex->sampler_index = 0;
    tex->src[0] = nir_tex_src_for_ssa(nir_tex_src_coord, nir_fmul(b, nir_fadd_imm(b, at, 0.5), part));
    nir_def_init(&tex->instr, &tex->def, 4, 32);
    nir_builder_instr_insert(b, &tex->instr);
    return &tex->def;
}

static nir_def *x(nir_builder *b, nir_def *v) { return nir_channel(b, v, 0); }
static nir_def *y(nir_builder *b, nir_def *v) { return nir_channel(b, v, 1); }

// The pixel in the drawing, a whole number
static nir_def *place(struct shader *s)
{
    nir_builder *b = &s->b;
    return nir_fsub(b, nir_u2f32(b, nir_load_pixel_coord(b)), nir_trim_vector(b, s->v[1], 2));
}

// The nearest texel of a source drawn at any scale. From is a place in the drawing.
static nir_def *scaled_from(struct shader *s, nir_def *from)
{
    nir_builder *b = &s->b;
    nir_def *at = nir_fadd(b, nir_fmul(b, from, nir_channels(b, s->v[0], 3)), nir_channels(b, s->v[0], 12));
    return fetch(b, 1, nir_ffloor(b, at), nir_channels(b, s->v[1], 12));
}

static nir_def *scaled(struct shader *s) { return scaled_from(s, place(s)); }

// The table has one row for every gamma. The left half leads to linear values, the right half back.
static nir_def *table(struct shader *s, nir_def *color, float half)
{
    nir_builder *b = &s->b;
    nir_def *c[3], *row = x(b, s->v[0]), *part = nir_imm_vec2(b, 1.0f / 512.0f, 1.0f / 16.0f);
    for (int i = 0; i < 3; ++i)
    {
        nir_def *at = nir_ffloor(b, nir_fadd_imm(b, nir_fmul_imm(b, nir_channel(b, color, i), 255.0), half + 0.5f));
        c[i] = x(b, fetch(b, 3, nir_vec2(b, at, row), part));
    }
    return nir_vec3(b, c[0], c[1], c[2]);
}

static nir_def *copy(struct shader *s) { return scaled(s); }

// The desktop is turned, so the rows of the source become columns. The scales still belong to the source.
static nir_def *copy_turned(struct shader *s)
{
    return scaled_from(s, nir_swizzle(&s->b, place(s), (unsigned[]){ 1, 0 }, 2));
}

static nir_def *blend(struct shader *s) { return nir_fmul(&s->b, scaled(s), nir_replicate(&s->b, x(&s->b, s->v[2]), 4)); }

// Drop pixels whose squared distance from the key is below half a step.
static nir_def *keyed(struct shader *s, unsigned channels)
{
    nir_builder *b = &s->b;
    nir_def *color = scaled(s);
    nir_def *away = nir_trim_vector(b, nir_fsub(b, color, s->v[2]), channels);
    nir_discard_if(b, nir_flt(b, nir_fdot(b, away, away), x(b, s->v[3])));
    return color;
}

static nir_def *key(struct shader *s) { return keyed(s, 3); }
static nir_def *key_alpha(struct shader *s) { return keyed(s, 4); }

// v[2] is the text color in linear values, v[3] the plain one.
static nir_def *text(struct shader *s)
{
    nir_builder *b = &s->b;
    nir_def *at = place(s), *size = nir_channels(b, s->v[1], 12); // Both textures have the size of the drawing.
    nir_def *old = nir_trim_vector(b, fetch(b, 1, at, size), 3), *cover = nir_trim_vector(b, fetch(b, 2, at, size), 3);
    nir_def *from = table(s, old, 0.0f);
    nir_def *mixed = nir_fadd(b, nir_fmul(b, nir_fsub(b, nir_trim_vector(b, s->v[2], 3), from), cover), from);
    nir_def *color = table(s, mixed, 256.0f);
    // No coverage keeps the target, full coverage gives the plain color.
    color = nir_bcsel(b, nir_fge_imm(b, cover, 511.0 / 512.0), nir_trim_vector(b, s->v[3], 3), color);
    color = nir_bcsel(b, nir_fge(b, nir_imm_float(b, 1.0f / 512.0f), cover), old, color);
    return nir_vec4(b, nir_channel(b, color, 0), nir_channel(b, color, 1), nir_channel(b, color, 2), nir_imm_float(b, 1.0f));
}

// Without a gamma table the coverage has one value for brighter and one for darker text.
static nir_def *text_plain(struct shader *s)
{
    nir_builder *b = &s->b;
    nir_def *at = place(s), *size = nir_channels(b, s->v[1], 12);
    nir_def *old = fetch(b, 1, at, size), *cover = fetch(b, 2, at, size);
    nir_def *way = nir_fsub(b, s->v[2], old);
    nir_def *part = nir_bcsel(b, nir_fge_imm(b, way, 0.0), nir_replicate(b, x(b, cover), 4), nir_replicate(b, y(b, cover), 4));
    return nir_fadd(b, nir_fmul(b, way, part), old);
}

static void words(FILE *f, const unsigned *w, unsigned bytes)
{
    for (unsigned i = 0; i < bytes / 4; ++i)
        fprintf(f, "%s0x%08X,", i % 8 ? " " : "\n    ", w[i]);
    fprintf(f, "\n};\n");
}

static void program(FILE *f, const struct elk_compiler *compiler, const char *chip, const char *name,
                    nir_def *(*body)(struct shader *), char *list, size_t room)
{
    void *mem = ralloc_context(NULL);
    struct shader s;
    s.b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, compiler->nir_options[MESA_SHADER_FRAGMENT], "%s", name);
    nir_shader *nir = s.b.shader;
    ralloc_steal(mem, nir);
    nir->info.internal = false; // INTEL_DEBUG=fs shows what comes out
    nir->info.fs.origin_upper_left = true;
    for (int i = 0; i < INPUTS; ++i)
    {
        nir_variable *v = nir_variable_create(nir, nir_var_shader_in, glsl_vec4_type(), "v");
        v->data.location = VARYING_SLOT_VAR0 + i;
        v->data.interpolation = INTERP_MODE_FLAT;
        s.v[i] = nir_load_var(&s.b, v);
    }
    s.out = nir_variable_create(nir, nir_var_shader_out, glsl_vec4_type(), "color");
    s.out->data.location = FRAG_RESULT_COLOR;
    nir_store_var(&s.b, s.out, body(&s), 15);

    struct elk_nir_compiler_opts opts = {0};
    elk_preprocess_nir(compiler, nir, &opts);
    nir_remove_dead_variables(nir, nir_var_shader_in, NULL);
    nir_shader_gather_info(nir, nir_shader_get_entrypoint(nir));

    struct elk_fs_prog_data *data = rzalloc(mem, struct elk_fs_prog_data);
    struct elk_fs_prog_key key;
    memset(&key, 0, sizeof(key));
    key.nr_color_regions = 1;
    if (nir->info.fs.uses_discard) key.iz_lookup |= ELK_WM_IZ_PS_KILL_ALPHATEST_BIT;
    // The same four in every program, read or not, so that one setup program does for all.
    key.input_slots_valid = VARYING_BIT_POS | (((1ull << INPUTS) - 1) << VARYING_SLOT_VAR0);
    struct elk_compile_fs_params params = {
        .base = { .mem_ctx = mem, .nir = nir }, .key = &key, .prog_data = data, .max_polygons = 1
    };
    const unsigned *kernel = elk_compile_fs(compiler, &params);
    // The position comes before the inputs.
    if (!kernel || data->base.total_scratch || data->num_varying_inputs != INPUTS + 1 || data->dispatch_8 == data->dispatch_16)
    {
        fprintf(stderr, "%s %s: %s\n", chip, name, params.base.error_str ? params.base.error_str : "not what the driver expects");
        exit(1);
    }
    fprintf(f, "\nstatic const ULONG %s%s[] = {", chip, name);
    words(f, kernel, data->base.program_size);
    const size_t used = strlen(list);
    snprintf(list + used, room - used, "    { %s%s, sizeof(%s%s), %u, %u, %s, %s },\n", chip, name, chip, name,
             data->dispatch_16 ? data->reg_blocks_16 : data->reg_blocks_8, data->base.dispatch_grf_start_reg,
             data->dispatch_16 ? "true" : "false", data->uses_kill ? "true" : "false");
    ralloc_free(mem);
}

static void quiet(void *data, unsigned *id, const char *format, ...) { }

static void setup(FILE *f, const struct elk_compiler *compiler, const char *chip)
{
    void *mem = ralloc_context(NULL);
    struct elk_sf_prog_key key;
    memset(&key, 0, sizeof(key));
    key.attrs = VARYING_BIT_POS | (((1ull << INPUTS) - 1) << VARYING_SLOT_VAR0);
    key.primitive = ELK_SF_PRIM_TRIANGLES;
    struct intel_vue_map map = {0};
    elk_compute_vue_map(compiler->devinfo, &map, key.attrs, INTEL_VUE_LAYOUT_FIXED, 1);
    // All three vertices have the same values, so none has to be copied from another.
    for (int i = 0; i < INPUTS; ++i) key.interp_mode[map.varying_to_slot[VARYING_SLOT_VAR0 + i]] = INTERP_MODE_FLAT;
    struct elk_sf_prog_data data = {0};
    unsigned bytes = 0;
    const unsigned *kernel = elk_compile_sf(compiler, mem, &key, &data, &map, &bytes);
    fprintf(f, "\nstatic const ULONG %sSetup[] = {", chip);
    words(f, kernel, bytes);
    fprintf(f, "\nstatic const GEN4_GDI_SETUP %sSetupInfo = { %sSetup, sizeof(%sSetup), %u, %u, %u };\n", chip, chip, chip,
            (data.total_grf + 15) / 16 - 1, data.urb_read_length, data.urb_entry_size);
    ralloc_free(mem);
}

int main(int argc, char **argv)
{
    static const struct { const char *name; int pci; } chips[] = { { "Gen4Gdi965", 0x29A2 }, { "Gen4Gdi4Series", 0x2E12 } };
    // In the order of INTEL_GDI_SHADER
    static const struct { const char *name; nir_def *(*body)(struct shader *); } shaders[] = {
        { "Copy", copy }, { "Blend", blend }, { "Key", key }, { "KeyAlpha", key_alpha }, { "Text", text }, { "TextPlain", text_plain },
        { "CopyTurned", copy_turned }
    };
    FILE *f = argc == 2 ? fopen(argv[1], "wb") : NULL;
    if (!f) { fprintf(stderr, "usage: gen4-gdi-shaders <header>\n"); return 1; }
    fprintf(f, "// MS-PL. Written by tools/gen4-gdi-shaders.c. Do not edit.\n"
               "// Programs for the 965 family and the 4 series, compiled by Mesa (MIT) from the source there.\n#pragma once\n");
    fprintf(f, "\nstruct GEN4_GDI_PROGRAM\n{\n    const ULONG* Words;\n    ULONG Bytes, RegisterBlocks, FirstRegister;\n    bool Wide, Kills;\n};\n");
    fprintf(f, "\nstruct GEN4_GDI_SETUP\n{\n    const ULONG* Words;\n    ULONG Bytes, RegisterBlocks, ReadLength, EntrySize;\n};\n");
    process_intel_debug_variable(); // Else no width of programs is allowed
    glsl_type_singleton_init_or_ref();
    for (unsigned c = 0; c < ARRAY_SIZE(chips); ++c)
    {
        void *mem = ralloc_context(NULL);
        struct intel_device_info devinfo;
        if (!intel_get_device_info_from_pci_id(chips[c].pci, &devinfo)) return 1;
        struct elk_compiler *compiler = elk_compiler_create(mem, &devinfo);
        compiler->shader_debug_log = compiler->shader_perf_log = quiet;
        char list[2048] = "";
        for (unsigned i = 0; i < ARRAY_SIZE(shaders); ++i)
            program(f, compiler, chips[c].name, shaders[i].name, shaders[i].body, list, sizeof(list));
        fprintf(f, "\nstatic const GEN4_GDI_PROGRAM %sPrograms[] = {\n%s};\n", chips[c].name, list);
        setup(f, compiler, chips[c].name);
        ralloc_free(mem);
    }
    glsl_type_singleton_decref();
    return fclose(f) ? 1 : 0;
}
