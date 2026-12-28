// OpenGL hôte sur Android : port en C de runtime/ios/gl_ios.m (voir runtime/android/README.md).
// gl4es fournit l'OpenGL 2.1 de bureau qu'attend togl, au-dessus d'OpenGL ES 3
// (libGLESv3.so du téléphone, ou le pilote Turnip chargé à sa place).
// Différences avec iOS : le framebuffer 0 est le vrai tampon par défaut (pas de FBO
// système), le contexte vient de SDL (EGL), pas d'EAGL ni de CADisplayLink.
//
// Les en-têtes de gl4es (GL/gl.h) et ceux d'ES (GLES3/gl3.h) déclarent tous deux
// glX hors Darwin : ce fichier n'inclut que ceux d'ES et déclare à la main
// les quelques fonctions de gl4es qu'il utilise.
#include <GLES3/gl3.h>
#include <GLES3/gl3ext.h>
#include <SDL.h>
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "env_ios.h"
#include "lifecycle_ios.h"
#include "power_ios.h"

void initialize_gl4es(void);
void set_getprocaddress(void *(*new_proc_address)(const char *));
void set_getmainfbsize(void (*new_get_main_fb_size)(int *w, int *h));
void *gl4es_GetProcAddress(const char *name);

// Appels directs de ce fichier qui visent le pilote ES. Sur iOS, l'en-tête d'Apple les
// résout vers OpenGLES.framework (ceux de gl4es y sont renommés gl4es_glX). Sur Android
// gl4es exporte aussi glX : un appel direct irait chez lui (et pourrait boucler).
// On passe donc par dlsym sur libGLESv3.so, chargé par start_gl4es.
static struct {
    void (*GetShaderiv)(GLuint, GLenum, GLint *);
    void (*GetShaderInfoLog)(GLuint, GLsizei, GLsizei *, GLchar *);
    void (*GetShaderSource)(GLuint, GLsizei, GLsizei *, GLchar *);
    void (*GetProgramiv)(GLuint, GLenum, GLint *);
    void (*GetProgramInfoLog)(GLuint, GLsizei, GLsizei *, GLchar *);
    void (*ActiveTexture)(GLenum);
    void (*BindTexture)(GLenum, GLuint);
    void (*TexParameteri)(GLenum, GLenum, GLint);
    void (*TexParameterf)(GLenum, GLenum, GLfloat);
    void (*TexParameterfv)(GLenum, GLenum, const GLfloat *);
    void (*TexImage3D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
    void (*TexSubImage3D)(GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void *);
} es_fn;
#define glGetShaderiv es_fn.GetShaderiv
#define glGetShaderInfoLog es_fn.GetShaderInfoLog
#define glGetShaderSource es_fn.GetShaderSource
#define glGetProgramiv es_fn.GetProgramiv
#define glGetProgramInfoLog es_fn.GetProgramInfoLog
#define glActiveTexture es_fn.ActiveTexture
#define glBindTexture es_fn.BindTexture
#define glTexParameteri es_fn.TexParameteri
#define glTexParameterf es_fn.TexParameterf
#define glTexParameterfv es_fn.TexParameterfv
#define glTexImage3D es_fn.TexImage3D
#define glTexSubImage3D es_fn.TexSubImage3D
static void load_es_direct(void *library) {
#define LOAD(field, name) do { *(void **)&es_fn.field = dlsym(library, name); if (!es_fn.field) fprintf(stderr, "[gl-android] %s absent du pilote ES\n", name); } while (0)
    LOAD(GetShaderiv, "glGetShaderiv"); LOAD(GetShaderInfoLog, "glGetShaderInfoLog"); LOAD(GetShaderSource, "glGetShaderSource");
    LOAD(GetProgramiv, "glGetProgramiv"); LOAD(GetProgramInfoLog, "glGetProgramInfoLog"); LOAD(ActiveTexture, "glActiveTexture");
    LOAD(BindTexture, "glBindTexture"); LOAD(TexParameteri, "glTexParameteri"); LOAD(TexParameterf, "glTexParameterf");
    LOAD(TexParameterfv, "glTexParameterfv"); LOAD(TexImage3D, "glTexImage3D"); LOAD(TexSubImage3D, "glTexSubImage3D");
#undef LOAD
}

void gl4es_pre_swap(void);
void gl4es_post_swap(void);

static void *gles;
static const GLuint system_framebuffer = 0;   // Android : le tampon par défaut d'EGL
static int drawable_width, drawable_height;
static void (*real_bind_framebuffer)(GLenum, GLuint);
static void (*real_get_integerv)(GLenum, GLint *);

// Sur iOS il n'y a pas de framebuffer par défaut : SDL dessine dans son FBO.
// togl lie 0 pour le tampon arrière ; gl4es transmet tel quel, d'où cette
// traduction au niveau des fonctions ES qu'il appelle.
static void bind_framebuffer(GLenum target, GLuint framebuffer) {
    real_bind_framebuffer(target, framebuffer ? framebuffer : system_framebuffer);
}
static void get_integerv(GLenum name, GLint *values) {
    real_get_integerv(name, values);
    if (name == GL_FRAMEBUFFER_BINDING && (GLuint)values[0] == system_framebuffer) values[0] = 0;
}
// gl4es détecte les capacités par la liste d'extensions, à la manière d'ES 2.
// Dans un contexte ES 3, celles devenues standard n'y figurent plus : il les
// croit absentes (profondeur 16 bits, stencil séparé que iOS refuse, RGBA4,
// textures redimensionnées en puissances de deux). On les lui rend.
static const GLubyte *(*real_get_string)(GLenum);
static const GLubyte *es_get_string(GLenum name) {
    static char *extensions;
    const GLubyte *s = real_get_string(name);
    if (name != GL_EXTENSIONS || !s) return s;
    const char *version = (const char *)real_get_string(GL_VERSION);
    if (!version || !strstr(version, "OpenGL ES 3")) return s;
    if (!extensions && asprintf(&extensions, "%s GL_OES_packed_depth_stencil GL_OES_depth24 GL_OES_depth_texture "
            "GL_OES_rgb8_rgba8 GL_OES_element_index_uint GL_OES_texture_npot GL_EXT_blend_minmax GL_EXT_texture_rg "
            "GL_OES_texture_half_float GL_OES_texture_float GL_OES_fbo_render_mipmap", s) < 0) return s;
    return (const GLubyte *)extensions;
}
// P2_IOS_GL_TRACE=1 : échecs de compilation et d'édition de liens des shaders
// ES que gl4es produit à partir du GLSL de togl (journal + source, 20 premiers),
// paramètres de texture notables et combinaisons d'envoi de texture (plus bas).
// Build de débogage seulement (RT_IOS_DEBUG_BUILD, env_ios.h), comme les autres diagnostics de ce fichier.
// Android : P2_GL_TRACE=1 l'active aussi dans un build normal (lu une fois).
static int trace_enabled(void) {
    static int release = -1;
    if (release < 0) release = getenv("P2_GL_TRACE") != NULL;
    return release || (RT_IOS_DEBUG_BUILD && RT_IOS_ENV_FLAG("P2_IOS_GL_TRACE", 0));
}
static void (*es_compile_shader)(GLuint);
static void (*es_link_program)(GLuint);
static void es_compile(GLuint shader) {
    es_compile_shader(shader);
    GLint ok = 1; glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok) return;
    char log[2048] = {0};
    glGetShaderInfoLog(shader, sizeof(log), NULL, log);
    // Clé : première ligne ERROR (sans numéro de ligne), comptée ; source
    // journalisée pour la première occurrence de chaque erreur distincte.
    const char *error = strstr(log, "ERROR:");
    char key[160] = "?";
    if (error) {
        const char *colon = strchr(error + 6, ':'); colon = colon ? strchr(colon + 1, ':') : NULL;
        snprintf(key, sizeof(key), "%s", colon ? colon + 1 : error);
        key[strcspn(key, "\n")] = 0;
    }
    static struct { char key[160]; int count; } seen[64];
    static int distinct, total;
    ++total;
    for (int i = 0; i < distinct; ++i)
        if (!strcmp(seen[i].key, key)) {
            if (++seen[i].count % 50 == 0) fprintf(stderr, "[gl-shader] %d× : %s (total %d)\n", seen[i].count, key, total);
            return;
        }
    if (distinct < 64) { snprintf(seen[distinct].key, sizeof(seen[0].key), "%s", key); seen[distinct++].count = 1; }
    char *source = malloc(65536);
    if (source) glGetShaderSource(shader, 65536, NULL, source);
    fprintf(stderr, "[gl-shader] nouvelle erreur (total %d) : %s\n%s\n--- source ---\n%s\n--- fin ---\n", total, key, log,
            source ? source : "");
    free(source);
}
static void es_link(GLuint program) {
    es_link_program(program);
    static int failures;
    GLint ok = 1; glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok || failures++ >= 20) return;
    char log[2048] = {0};
    glGetProgramInfoLog(program, sizeof(log), NULL, log);
    fprintf(stderr, "[gl-shader] échec d'édition de liens %u : %s\n", program, log);
}
// Contexte ES 3 : le GLSL ES 1.00 produit par gl4es est réécrit en 3.00
// (textures 3D, échantillonneurs d'ombre ; voir essl3.c).
char *rt_essl1_to_essl3(const char *source, int is_fragment, int srgb);
int rt_ios_srgb_enabled(void);
void rt_ios_srgb_bind_texture(GLenum target, GLuint name);
void rt_ios_srgb_tex_image(GLenum target, GLint level, GLint internal);
void rt_ios_srgb_decode(GLenum target, GLint value);
void rt_ios_srgb_wrap_mode(GLenum target, GLenum name, GLint value);
void *rt_ios_srgb_wrap(const char *name, void *fn);
static void (*es_shader_source)(GLuint, GLsizei, const GLchar *const *, const GLint *);
// Comptage de pixels (requêtes GL_SAMPLES_PASSED, plus bas) : ES 3.1 et un compteur atomique
// dans les nuanceurs de fragments. P2_GL_OCCLUSION=0 : pas de comptage, exposition fixe.
static int counting(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("P2_GL_OCCLUSION");
        GLint major = 0, minor = 0, counters = 0;
        real_get_integerv(GL_MAJOR_VERSION, &major); real_get_integerv(GL_MINOR_VERSION, &minor);
        if (major > 3 || (major == 3 && minor >= 1)) real_get_integerv(0x92D6 /* MAX_FRAGMENT_ATOMIC_COUNTERS */, &counters);
        on = counters > 0 && !(e && *e == '0');
        fprintf(stderr, "[gl-android] pixel counts: %s (ES %d.%d, %d fragment counters)\n", on ? "yes" : "no", major, minor, counters);
    }
    return on;
}
// Le moteur mesure l'exposition avec luminance_compare_ps20b : le pixel vaut 1 si sa luminance est
// dans l'intervalle demandé, 0 sinon. ES ne compte pas les pixels d'une requête (oui ou non
// seulement) : le nuanceur les compte lui-même, dans une petite cible à part (pixel_redirect). Reconnu par son texte (gl4es retire les commentaires).
static char *count_pixels(char *shader) {
    static const char entry[] = "\nvoid main() {\n    p2_main();\n";
    char *head = strstr(shader, "precision highp float;\n"), *body = strstr(shader, entry), *out;
    if (!head || !body || !strstr(shader, "0.7154") || !strstr(shader, "FragDepth") || !strstr(shader, "gl4es_FragData[0]") ||
        !strstr(shader, "r0.xxxx * r0.yyyy")) return shader;
    size_t after = (size_t)(body - shader) + sizeof(entry) - 1;
    if (asprintf(&out, "%.*slayout(binding = 0, offset = 0) uniform highp atomic_uint p2_pixels;\n%.*s"
                 "    if (gl4es_FragData[0].w > 0.5) atomicCounterIncrement(p2_pixels);\n%s", (int)(head - shader), shader,
                 (int)(after - (size_t)(head - shader)), head, shader + after) < 0) return shader;
    static int logged; if (!logged++) fprintf(stderr, "[gl-android] exposure shader counts its pixels\n");
    free(shader);
    return out;
}
static void shader_source(GLuint shader, GLsizei count, const GLchar *const *strings, const GLint *lengths) {
    const char *version = (const char *)real_get_string(GL_VERSION);
    if (!version || !strstr(version, "OpenGL ES 3") || count <= 0) { es_shader_source(shader, count, strings, lengths); return; }
    size_t total = 0;
    for (GLsizei i = 0; i < count; ++i) total += lengths && lengths[i] >= 0 ? (size_t)lengths[i] : strlen(strings[i]);
    char *joined = malloc(total + 1), *at = joined;
    if (!joined) { es_shader_source(shader, count, strings, lengths); return; }
    for (GLsizei i = 0; i < count; ++i) {
        size_t n = lengths && lengths[i] >= 0 ? (size_t)lengths[i] : strlen(strings[i]);
        memcpy(at, strings[i], n); at += n;
    }
    *at = 0;
    GLint type = 0; glGetShaderiv(shader, GL_SHADER_TYPE, &type);
    char *converted = rt_essl1_to_essl3(joined, type == GL_FRAGMENT_SHADER, rt_ios_srgb_enabled());
    // Compteurs atomiques : GLSL ES 3.10, le même pour tous (un programme ne mélange pas les versions).
    if (converted && counting() && !strncmp(converted, "#version 300 es", 15)) {
        converted[10] = '1';
        if (type == GL_FRAGMENT_SHADER) converted = count_pixels(converted);
    }
    // P2_IOS_DEBUG_UV=1 : chaque shader de fragments qui reçoit oT0 affiche
    // fract(oT0.xy) (diagnostic des coordonnées de texture).
    if (RT_IOS_DEBUG_BUILD && converted && type == GL_FRAGMENT_SHADER && getenv("P2_IOS_DEBUG_UV") && strstr(converted, "in vec4 oT0;")) {
        const char *output = strstr(converted, "out vec4 gl4es_FragColor;") ? "gl4es_FragColor" :
                             strstr(converted, "gl4es_FragData[4];") ? "gl4es_FragData[0]" : NULL;
        char *last = output ? strrchr(converted, '}') : NULL;
        if (last) {
            size_t head = (size_t)(last - converted);
            char *debug = malloc(strlen(converted) + 160);
            if (debug) {
                memcpy(debug, converted, head);
                sprintf(debug + head, "%s = vec4(fract(oT0.xy), 0.0, 1.0) + 0.0001 * %s;\n}\n", output, output);
                free(converted); converted = debug;
            }
        }
    }
    const GLchar *one = converted ? converted : joined;
    // dossier : un fichier par source ; P2_SHADER_DUMP aussi en release
    const char *dump = getenv("P2_SHADER_DUMP");
    if (!dump && RT_IOS_DEBUG_BUILD) dump = getenv("P2_IOS_SHADER_DUMP");
    if (dump && *dump) {
        static int counter;
        char path[1024];
        snprintf(path, sizeof(path), "%s/%05d_%s.glsl", dump, counter++, type == GL_FRAGMENT_SHADER ? "fs" : "vs");
        FILE *f = fopen(path, "w");
        if (f) { fputs(one, f); fclose(f); }
    }
    es_shader_source(shader, 1, &one, NULL);
    free(converted); free(joined);
}
// gl4es (pensé pour ES 2) envoie des formats internes non dimensionnés, valides
// avec les extensions d'ES 2 (OES_depth_texture, OES_packed_depth_stencil,
// OES_texture_half_float) mais refusés par un contexte ES 3 (INVALID_OPERATION) :
// tampons de profondeur/stencil des cibles de rendu, cubemaps HDR RGBA16F.
// Formats dimensionnés équivalents d'ES 3.
#define HALF_FLOAT_OES 0x8D61
static GLenum es3_type(GLenum type) { return type == HALF_FLOAT_OES ? GL_HALF_FLOAT : type; }
static GLint es3_internal(GLint internal, GLenum type) {
    switch (internal) {
    case GL_DEPTH_COMPONENT:
        return type == GL_UNSIGNED_INT ? GL_DEPTH_COMPONENT24 : type == GL_FLOAT ? GL_DEPTH_COMPONENT32F : GL_DEPTH_COMPONENT16;
    case GL_DEPTH_STENCIL: return type == GL_FLOAT_32_UNSIGNED_INT_24_8_REV ? GL_DEPTH32F_STENCIL8 : GL_DEPTH24_STENCIL8;
    case GL_RGBA: case GL_RGB: case GL_RG: case GL_RED:
        if (type != HALF_FLOAT_OES && type != GL_HALF_FLOAT && type != GL_FLOAT) return internal;
        return internal == GL_RGBA ? GL_RGBA16F : internal == GL_RGB ? GL_RGB16F : internal == GL_RG ? GL_RG16F : GL_R16F;
    default: return internal;
    }
}
static void (*es_tex_image_2d)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
static void (*es_tex_sub_image_2d)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);
static void es3_tex_image_2d(GLenum t, GLint l, GLint i, GLsizei w, GLsizei h, GLint b, GLenum f, GLenum ty, const void *d) {
    es_tex_image_2d(t, l, es3_internal(i, ty), w, h, b, f, es3_type(ty), d);
}
static void es3_tex_sub_image_2d(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum ty, const void *d) {
    es_tex_sub_image_2d(t, l, x, y, w, h, f, es3_type(ty), d);
}
// Écriture sans synchronisation (runtime/gl.c, stream_subdata) : le pilote ES
// d'Apple attend que le GPU ait fini avec le tampon avant un glBufferSubData
// (gldFinishObject, ~30 % du thread principal en jeu). gl.c ne la demande que
// pour un ajout au-delà de tout ce qui a été écrit dans le stockage courant :
// aucune commande en attente ne peut lire cette plage.
_Thread_local int rt_ios_gl_unsync_next;
static void (*es_buffer_sub_data)(GLenum, GLintptr, GLsizeiptr, const void *);
static void *(*es_map_buffer_range)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
static GLboolean (*es_unmap_buffer)(GLenum);
static void es3_buffer_sub_data(GLenum t, GLintptr offset, GLsizeiptr size, const void *data) {
    static int stats = -1; static unsigned long long seen, flagged, mapped, unmapped;
    if (stats < 0) stats = getenv("P2_STREAM_STATS") != NULL;
    if (stats && ++seen % 5000 == 0)
        fprintf(stderr, "[stream-es] %llu glBufferSubData ES : drapeau %llu, projetés %llu, démappés %llu\n",
                seen, flagged, mapped, unmapped);
    if (rt_ios_gl_unsync_next && size > 0) {
        int first = rt_ios_gl_unsync_next == 2;
        rt_ios_gl_unsync_next = 0;
        ++flagged;
        // Adreno : avec INVALIDATE_RANGE, chaque projection alloue puis libère un tampon
        // intermédiaire (ioctl kgsl, munmap, copie ; ~9000 ajouts/s en jeu). La plage est
        // entièrement réécrite de toute façon. P2_MAP_INVALIDATE=1 rétablit l'ancien drapeau.
        static GLbitfield flags;
        if (!flags) flags = GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT |
                            (getenv("P2_MAP_INVALIDATE") ? GL_MAP_INVALIDATE_RANGE_BIT : 0);
        // Premier ajout après glBufferData : invalider tout le tampon force un nouveau
        // stockage (le GPU peut encore lire l'ancien contenu si gl4es n'a pas réalloué
        // côté ES) ; les ajouts suivants restent sans invalidation.
        void *p = es_map_buffer_range(t, offset, size, flags | (first ? GL_MAP_INVALIDATE_BUFFER_BIT : 0));
        if (p) {
            ++mapped;
            memcpy(p, data, (size_t)size);
            if (es_unmap_buffer(t)) { ++unmapped; return; }
        } else if (stats) {
            static int reported;
            GLenum (*get_error)(void) = dlsym(gles, "glGetError");
            if (reported++ < 5) fprintf(stderr, "[stream-es] glMapBufferRange(%#x, %ld, %ld) refusé : erreur %#x\n",
                                        t, (long)offset, (long)size, get_error ? get_error() : 0);
        }
        // Projection refusée ou contenu perdu : chemin synchronisé (réécrit la plage).
    }
    es_buffer_sub_data(t, offset, size, data);
}
// Couleurs BGRA lues dans le tampon (correctif de gl4es, realize_glenv) : le
// nuanceur de sommets les permute selon l'uniforme p2_bgra (essl3.c). Par
// programme ES : emplacement de l'uniforme et dernière valeur envoyée, oubliés
// à chaque édition de liens.
typedef struct { GLuint program; GLint location; unsigned value; unsigned generation; } BgraEntry;
static BgraEntry bgra_cache[1024];
static unsigned bgra_generation = 1;
static GLint (*es_get_uniform_location)(GLuint, const GLchar *);
static void (*es_uniform1i)(GLint, GLint);
static void (*es_link_program_always)(GLuint);
static void link_program_always(GLuint program) { ++bgra_generation; es_link_program_always(program); }
// Adressage ouvert, sondage linéaire sur 8 cases : deux programmes de même
// case d'origine ne s'évincent plus à chaque tracé. Une case périmée
// (génération d'avant) ou vide est reprise ; sinon la case d'origine.
static BgraEntry *bgra_entry(GLuint program) {
    if (!program || !es_get_uniform_location) return NULL;
    unsigned home = (program * 2654435761u) % 1024;
    BgraEntry *victim = NULL;
    for (unsigned i = 0; i < 8; ++i) {
        BgraEntry *e = &bgra_cache[(home + i) % 1024];
        if (e->program == program && e->generation == bgra_generation) return e;
        if (!victim && (!e->program || e->generation != bgra_generation)) victim = e;
    }
    if (!victim) victim = &bgra_cache[home];
    *victim = (BgraEntry){program, es_get_uniform_location(program, "p2_bgra"), ~0u, bgra_generation};
    return victim;
}
static GLuint pixel_query;   // requête GL_SAMPLES_PASSED ouverte
static void pixel_redirect(GLuint program);
int gl4es_p2_bgra_program(GLuint program) {
    if (__builtin_expect(pixel_query != 0, 0)) pixel_redirect(program);   // appelé par gl4es juste avant chaque tracé
    BgraEntry *e = bgra_entry(program); return e && e->location >= 0;
}
void gl4es_p2_bgra_mask(GLuint program, unsigned mask) {
    BgraEntry *e = bgra_entry(program);
    if (!e || e->location < 0 || e->value == mask) return;
    e->value = mask;
    es_uniform1i(e->location, (GLint)mask);   // programme courant : celui du dessin
}
static void *gles_function(const char *name) {
    if (!strcmp(name, "glBufferSubData")) {
        es_buffer_sub_data = dlsym(gles, name);
        es_map_buffer_range = dlsym(gles, "glMapBufferRange");
        es_unmap_buffer = dlsym(gles, "glUnmapBuffer");
        return (void *)es3_buffer_sub_data;
    }
    if (!strcmp(name, "glTexImage2D")) { es_tex_image_2d = dlsym(gles, name); return (void *)es3_tex_image_2d; }
    if (!strcmp(name, "glTexSubImage2D")) { es_tex_sub_image_2d = dlsym(gles, name); return (void *)es3_tex_sub_image_2d; }
    if (!strcmp(name, "glGetString")) return (void *)es_get_string;
    if (!strcmp(name, "glShaderSource")) { es_shader_source = dlsym(gles, name); return (void *)shader_source; }
    if (trace_enabled()) {
        if (!strcmp(name, "glCompileShader")) { es_compile_shader = dlsym(gles, name); return (void *)es_compile; }
        if (!strcmp(name, "glLinkProgram")) {   // trace + même chemin que sans trace (cache p2_bgra)
            es_link_program_always = dlsym(gles, name);
            es_get_uniform_location = dlsym(gles, "glGetUniformLocation");
            es_uniform1i = dlsym(gles, "glUniform1i");
            es_link_program = link_program_always;
            return (void *)es_link;
        }
    }
    if (!strcmp(name, "glLinkProgram")) {
        es_link_program_always = dlsym(gles, name);
        es_get_uniform_location = dlsym(gles, "glGetUniformLocation");
        es_uniform1i = dlsym(gles, "glUniform1i");
        return (void *)link_program_always;
    }
    if (!strcmp(name, "glBindFramebuffer")) return (void *)bind_framebuffer;
    if (!strcmp(name, "glGetIntegerv")) return (void *)get_integerv;
    return dlsym(gles, name);
}
static void main_framebuffer_size(int *width, int *height) { *width = drawable_width; *height = drawable_height; }

static void load_extras(void);
static pthread_once_t once = PTHREAD_ONCE_INIT;
static void start_gl4es(void) {
    gles = dlopen("libGLESv3.so", RTLD_NOW | RTLD_LOCAL);
    if (!gles) gles = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);
    if (!gles) { fprintf(stderr, "[gl-android] ni libGLESv3.so ni libGLESv2.so : %s\n", dlerror()); abort(); }
    load_es_direct(gles);
    real_bind_framebuffer = dlsym(gles, "glBindFramebuffer");
    real_get_integerv = dlsym(gles, "glGetIntegerv");
    real_get_string = dlsym(gles, "glGetString");
    // Surcharges int/float de clamp/min/max/pow/mod ajoutées par gl4es pour
    // GLSL ES 1.00 : interdites en 3.00 (surcharge d'une fonction intégrée) et
    // inutiles pour togl, qui écrit ses littéraux en flottants.
    setenv("LIBGL_NOINTOVLHACK", "1", 0);
    // La réduction de moitié des textures DXT décompressées (défaut de gl4es)
    // produit des données corrompues sur les textures du jeu (bruit de blocs).
    // Coût : textures décompressées en pleine taille (mémoire sur l'appareil).
    setenv("LIBGL_NODOWNSAMPLING", "1", 0);
    set_getprocaddress(gles_function);
    set_getmainfbsize(main_framebuffer_size);
    initialize_gl4es();
    load_extras();
}

// ---- ajouts à gl4es pour togl ----
// togl exige des fences (NV, ARB ou APPLE), S3TC et EXT_texture_sRGB_decode.
// gl4es n'a ni fences ni sRGB_decode : ARB_sync est servi par APPLE_sync
// d'OpenGL ES (mêmes constantes), après vidage des commandes que gl4es tient
// encore en tampon ; sRGB_decode est annoncé seulement (le paramètre de
// texture est ignoré : gamma approximatif, rendu correct par ailleurs).
typedef struct __GLsync *SyncObject;
static SyncObject (*es_fence_sync)(GLenum, GLbitfield);
static GLenum (*es_client_wait_sync)(SyncObject, GLbitfield, uint64_t);
static void (*es_wait_sync)(SyncObject, GLbitfield, uint64_t);
static void (*es_delete_sync)(SyncObject);
static void (*es_get_synciv)(SyncObject, GLenum, GLsizei, GLsizei *, GLint *);
static void (*gl4es_flush_fn)(void);
static const GLubyte *(*gl4es_get_string)(GLenum);
static GLenum (*gl4es_check_status)(GLenum);
static void (*gl4es_bind_texture)(GLenum, GLuint);
static void (*gl4es_tex_parameterf)(GLenum, GLenum, GLfloat);
static void (*gl4es_tex_parameterfv)(GLenum, GLenum, const GLfloat *);
static void (*gl4es_get_integerv)(GLenum, GLint *);
static void (*gl4es_tex_parameteri)(GLenum, GLenum, GLint);
static void (*gl4es_tex_parameteriv)(GLenum, GLenum, const GLint *);
static void *es_symbol(const char *name) {
    char apple[96];
    snprintf(apple, sizeof(apple), "%sAPPLE", name);
    void *fn = dlsym(gles, apple);
    return fn ? fn : dlsym(gles, name);
}
static void load_extras(void) {
    es_fence_sync = es_symbol("glFenceSync");
    es_client_wait_sync = es_symbol("glClientWaitSync");
    es_wait_sync = es_symbol("glWaitSync");
    es_delete_sync = es_symbol("glDeleteSync");
    es_get_synciv = es_symbol("glGetSynciv");
    gl4es_flush_fn = gl4es_GetProcAddress("glFlush");
    gl4es_get_string = gl4es_GetProcAddress("glGetString");
    gl4es_check_status = gl4es_GetProcAddress("glCheckFramebufferStatus");
    gl4es_tex_parameteri = gl4es_GetProcAddress("glTexParameteri");
    gl4es_tex_parameteriv = gl4es_GetProcAddress("glTexParameteriv");
    gl4es_tex_parameterf = gl4es_GetProcAddress("glTexParameterf");
    gl4es_tex_parameterfv = gl4es_GetProcAddress("glTexParameterfv");
    gl4es_bind_texture = gl4es_GetProcAddress("glBindTexture");
    gl4es_get_integerv = gl4es_GetProcAddress("glGetIntegerv");
    if (!es_fence_sync) fprintf(stderr, "[gl-ios] OpenGL ES sans APPLE_sync : fences indisponibles\n");
}
static SyncObject fence_sync(GLenum condition, GLbitfield flags) {
    gl4es_flush_fn();   // la fence doit suivre les tracés que gl4es diffère
    return es_fence_sync(condition, flags);
}
static GLenum client_wait_sync(SyncObject sync, GLbitfield flags, uint64_t timeout) {
    return es_client_wait_sync(sync, flags, timeout);
}
static void wait_sync(SyncObject sync, GLbitfield flags, uint64_t timeout) { es_wait_sync(sync, flags, timeout); }
static void delete_sync(SyncObject sync) { if (sync) es_delete_sync(sync); }
static void get_synciv(SyncObject sync, GLenum name, GLsizei size, GLsizei *length, GLint *values) {
    es_get_synciv(sync, name, size, length, values);
}
static const GLubyte *get_string(GLenum name) {
    static char *extensions;
    const GLubyte *s = gl4es_get_string(name);
    if (name != GL_EXTENSIONS || !s) return s;
    if (!extensions) {
        // EXT_direct_state_access de gl4es : togl en prendrait un chemin de liaison
        // des textures que l'OpenGL d'Apple (référence du portage Mac) n'a jamais
        // emprunté ; retiré, togl garde le même chemin que sur Mac.
        char *copy = strdup((const char *)s), *hit;
        while (copy && (hit = strstr(copy, "GL_EXT_direct_state_access")))
            memset(hit, ' ', strlen("GL_EXT_direct_state_access"));
        if (!copy || asprintf(&extensions, "%s%s%s%s", copy, es_fence_sync ? " GL_ARB_sync" : "",
                              " GL_EXT_texture_sRGB_decode", counting() ? " GL_ARB_occlusion_query" : "") < 0) { free(copy); return s; }
        free(copy);
    }
    return (const GLubyte *)extensions;
}
// Diagnostic : un FBO refusé par OpenGL ES est décrit attachement par attachement.
static GLenum check_framebuffer_status(GLenum target) {
    GLenum status = gl4es_check_status(target);
    if (status == GL_FRAMEBUFFER_COMPLETE) return status;
    static int reported;
    if (reported++ < 8) {
        void (*attachment)(GLenum, GLenum, GLenum, GLint *) = dlsym(gles, "glGetFramebufferAttachmentParameteriv");
        void (*rb)(GLenum, GLenum, GLint *) = dlsym(gles, "glGetRenderbufferParameteriv");
        void (*bind_rb)(GLenum, GLuint) = dlsym(gles, "glBindRenderbuffer");
        GLint fbo = 0, previous_rb = 0;
        real_get_integerv(GL_FRAMEBUFFER_BINDING, &fbo);
        real_get_integerv(GL_RENDERBUFFER_BINDING, &previous_rb);
        fprintf(stderr, "[gl-ios] FBO %d incomplet : %#x\n", fbo, status);
        const struct { GLenum point; const char *name; } points[] = {
            {GL_COLOR_ATTACHMENT0, "couleur0"}, {GL_DEPTH_ATTACHMENT, "profondeur"}, {GL_STENCIL_ATTACHMENT, "stencil"}};
        for (size_t i = 0; i < 3; ++i) {
            GLint type = 0, name = 0, format = 0, width = 0, height = 0;
            attachment(GL_FRAMEBUFFER, points[i].point, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type);
            attachment(GL_FRAMEBUFFER, points[i].point, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &name);
            if (type == GL_RENDERBUFFER) {
                bind_rb(GL_RENDERBUFFER, (GLuint)name);
                rb(GL_RENDERBUFFER, GL_RENDERBUFFER_INTERNAL_FORMAT, &format);
                rb(GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &width);
                rb(GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &height);
            }
            fprintf(stderr, "[gl-ios]   %s : %s %d format %#x %dx%d\n", points[i].name,
                    type == GL_TEXTURE ? "texture" : type == GL_RENDERBUFFER ? "renderbuffer" : type ? "?" : "aucun",
                    name, format, width, height);
        }
        bind_rb(GL_RENDERBUFFER, (GLuint)previous_rb);
    }
    return status;
}

// EXT_texture_sRGB_decode est annoncé à togl : son paramètre de texture est
// absorbé ici au lieu d'atteindre gl4es/OpenGL ES (GL_INVALID_ENUM).
#define TEXTURE_SRGB_DECODE 0x8A48
// Niveaux et LOD de mipmaps : gl4es (pensé pour ES 2) les garde pour lui sans
// les transmettre ; en ES 3 ils existent. Sans eux, une chaîne de mipmaps
// partielle (MAX_LEVEL réglé par togl) rend la texture incomplète : noire.
// De même pour la comparaison des textures de profondeur (COMPARE_MODE, COMPARE_FUNC) : sans
// elle, une carte d'ombre lue par un sampler2DShadow ne compare rien et tout est éclairé.
static int compare_parameter(GLenum name) { return name == GL_TEXTURE_COMPARE_MODE || name == GL_TEXTURE_COMPARE_FUNC; }
static int level_parameter(GLenum name) { return (name >= 0x813A && name <= 0x813D) || compare_parameter(name); }
static void es_level_parameter(GLenum target, GLenum name, GLfloat value) {
    if (target != GL_TEXTURE_2D && target != GL_TEXTURE_CUBE_MAP) return;
    GLint unit = GL_TEXTURE0, name_bound = 0, real_unit = GL_TEXTURE0, real_bound = 0;
    gl4es_get_integerv(GL_ACTIVE_TEXTURE, &unit);
    gl4es_get_integerv(target == GL_TEXTURE_2D ? GL_TEXTURE_BINDING_2D : GL_TEXTURE_BINDING_CUBE_MAP, &name_bound);
    if (!name_bound) return;
    real_get_integerv(GL_ACTIVE_TEXTURE, &real_unit);
    if (real_unit != unit) glActiveTexture((GLenum)unit);
    real_get_integerv(target == GL_TEXTURE_2D ? GL_TEXTURE_BINDING_2D : GL_TEXTURE_BINDING_CUBE_MAP, &real_bound);
    if (real_bound != name_bound) glBindTexture(target, (GLuint)name_bound);
    if (name == 0x813C || name == 0x813D || compare_parameter(name)) glTexParameteri(target, name, (GLint)value);
    else glTexParameterf(target, name, value);
    if (real_bound != name_bound) glBindTexture(target, (GLuint)real_bound);
    if (real_unit != unit) glActiveTexture((GLenum)real_unit);
}
static void trace_parameter(GLenum target, GLenum name, GLfloat v0, const GLfloat *v) {
    int border = name == 0x1004 && v && (v[0] || v[1] || v[2] || v[3]);
    if (!trace_enabled() || (v0 != 0x812D && !border)) return;
    static int count;
    if (count++ > 60) return;
    GLint bound = 0; gl4es_get_integerv(GL_TEXTURE_BINDING_2D, &bound);
    fprintf(stderr, "[gl-trace] paramètre %#x cible %#x texture %d = %g %g %g %g\n", name, target, bound, v0,
            v ? v[1] : 0, v ? v[2] : 0, v ? v[3] : 0);
}
// P2_IOS_GL_TRACE=1 : chaque combinaison distincte d'envoi de texture
// (fonction, cible, niveau, formats) est journalisée une fois, avec l'erreur GL.
static void trace_upload(const char *fn, GLenum target, GLint level, GLenum internal, GLsizei w, GLsizei h,
                         GLenum format, GLenum type, const void *data) {
    static struct { const char *fn; GLenum target, internal, format, type; GLint level; int data; } seen[256];
    static int count;
    GLenum (*error)(void) = gl4es_GetProcAddress("glGetError");
    GLenum e = error();
    for (int i = 0; i < count; ++i)
        if (seen[i].fn == fn && seen[i].target == target && seen[i].internal == internal && seen[i].format == format &&
            seen[i].type == type && seen[i].level == (level > 0) && seen[i].data == (data != NULL) && !e) return;
    if (count < 256) seen[count++] = (typeof(seen[0])){fn, target, internal, format, type, level > 0, data != NULL};
    GLint unpack = 0; gl4es_get_integerv(0x88EF /* PIXEL_UNPACK_BUFFER_BINDING */, &unpack);
    fprintf(stderr, "[gl-trace] %s cible %#x niveau %d interne %#x %dx%d format %#x type %#x données %p PBO %d -> erreur %#x\n",
            fn, target, level, internal, w, h, format, type, data, unpack, e);
}
static void clear_errors(void) {
    GLenum (*error)(void) = gl4es_GetProcAddress("glGetError");
    for (int i = 0; i < 8 && error(); ++i) {}
}
static void (*g4_tex_image_2d)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
static void (*g4_tex_sub_image_2d)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);
static void (*g4_compressed_tex_image_2d)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void *);
static void (*g4_compressed_tex_sub_image_2d)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const void *);
static void tr_tex_image_2d(GLenum t, GLint l, GLint i, GLsizei w, GLsizei h, GLint b, GLenum f, GLenum ty, const void *d) { clear_errors();
    g4_tex_image_2d(t, l, i, w, h, b, f, ty, d); trace_upload("glTexImage2D", t, l, (GLenum)i, w, h, f, ty, d);
}
static void tr_tex_sub_image_2d(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum ty, const void *d) { clear_errors();
    g4_tex_sub_image_2d(t, l, x, y, w, h, f, ty, d); trace_upload("glTexSubImage2D", t, l, 0, w, h, f, ty, d);
}
static void tr_compressed_tex_image_2d(GLenum t, GLint l, GLenum i, GLsizei w, GLsizei h, GLint b, GLsizei n, const void *d) { clear_errors();
    g4_compressed_tex_image_2d(t, l, i, w, h, b, n, d); trace_upload("glCompressedTexImage2D", t, l, i, w, h, 0, (GLenum)n, d);
}
static void tr_compressed_tex_sub_image_2d(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLsizei n, const void *d) { clear_errors();
    g4_compressed_tex_sub_image_2d(t, l, x, y, w, h, f, n, d); trace_upload("glCompressedTexSubImage2D", t, l, 0, w, h, f, (GLenum)n, d);
}
static void *traced(const char *name) {
    if (!trace_enabled()) return NULL;
    static const struct { const char *name; void **real; void *wrapper; } table[] = {
        {"glTexImage2D", (void **)&g4_tex_image_2d, (void *)tr_tex_image_2d},
        {"glTexSubImage2D", (void **)&g4_tex_sub_image_2d, (void *)tr_tex_sub_image_2d},
        {"glCompressedTexImage2D", (void **)&g4_compressed_tex_image_2d, (void *)tr_compressed_tex_image_2d},
        {"glCompressedTexImage2DARB", (void **)&g4_compressed_tex_image_2d, (void *)tr_compressed_tex_image_2d},
        {"glCompressedTexSubImage2D", (void **)&g4_compressed_tex_sub_image_2d, (void *)tr_compressed_tex_sub_image_2d},
        {"glCompressedTexSubImage2DARB", (void **)&g4_compressed_tex_sub_image_2d, (void *)tr_compressed_tex_sub_image_2d},
    };
    for (size_t i = 0; i < sizeof(table) / sizeof(*table); ++i)
        if (!strcmp(name, table[i].name)) {
            if (!*table[i].real) *table[i].real = gl4es_GetProcAddress(name);
            return *table[i].real ? table[i].wrapper : NULL;
        }
    return NULL;
}

// ---- textures 3D : directement en OpenGL ES 3 ----
// gl4es simule GL_TEXTURE_3D par une texture 2D (première tranche). Les
// shaders en GLSL ES 3.00 (essl3.c) échantillonnent un vrai sampler3D : la
// table de correction colorimétrique de togl (sampler15) donnait du noir. Les
// noms de textures de gl4es sont ceux d'OpenGL ES ; seule l'unité active est
// à reprendre de gl4es (il en diffère l'envoi), puis à rétablir.
#define TARGET_3D 0x806F
#define BGRA 0x80E1
#define UNSIGNED_INT_8_8_8_8_REV 0x8367
static GLint with_unit_begin(void) {
    GLint unit = GL_TEXTURE0, previous = GL_TEXTURE0;
    gl4es_get_integerv(GL_ACTIVE_TEXTURE, &unit);
    real_get_integerv(GL_ACTIVE_TEXTURE, &previous);
    if (unit != previous) glActiveTexture((GLenum)unit);
    return previous;
}
static void with_unit_end(GLint previous) {
    GLint current = 0; real_get_integerv(GL_ACTIVE_TEXTURE, &current);
    if (current != previous) glActiveTexture((GLenum)previous);
}
static void bind_texture(GLenum target, GLuint name) {
    rt_ios_srgb_bind_texture(target, name);
    if (target != TARGET_3D) { gl4es_bind_texture(target, name); return; }
    GLint previous = with_unit_begin();
    glBindTexture(TARGET_3D, name);
    with_unit_end(previous);
}
// Un PBO d'envoi lié : le pointeur de données est un décalage dans ce tampon,
// pas une adresse (rt_gl_unpack le transmet tel quel). Les conversions sur le
// processeur ne peuvent pas le lire : l'envoi passe sans conversion (couleurs
// ou format faux, signalés une fois) plutôt que de déréférencer le décalage.
static int unpack_pbo(const char *fn) {
    GLint buffer = 0; gl4es_get_integerv(0x88EF /* PIXEL_UNPACK_BUFFER_BINDING */, &buffer);
    static int warned;
    if (buffer && !warned) { warned = 1; fprintf(stderr, "[gl-ios] %s : PBO d'envoi lié, conversion sautée\n", fn); }
    return buffer != 0;
}
// BGRA (et 8_8_8_8_REV, le même ordre d'octets) n'existe pas pour les textures
// 3D en ES : recopie en RGBA.
static const void *rgba_copy(GLenum *format, GLenum *type, const void *data, size_t texels, void **owned) {
    *owned = NULL;
    if (*format == BGRA && unpack_pbo("glTexImage3D")) return data;
    if (*format != BGRA || (*type != GL_UNSIGNED_BYTE && *type != UNSIGNED_INT_8_8_8_8_REV)) return data;
    *format = GL_RGBA; *type = GL_UNSIGNED_BYTE;
    if (!data) return NULL;
    unsigned char *copy = malloc(texels * 4);
    if (!copy) return data;
    const unsigned char *src = data;
    for (size_t i = 0; i < texels; ++i) {
        copy[4 * i] = src[4 * i + 2]; copy[4 * i + 1] = src[4 * i + 1];
        copy[4 * i + 2] = src[4 * i]; copy[4 * i + 3] = src[4 * i + 3];
    }
    *owned = copy;
    return copy;
}
static GLint sized_rgba(GLint internal) {
    switch (internal) { case GL_RGBA: case 4: case 0x8058 /* RGBA8 */: return 0x8058; default: return internal; }
}
static void tex_image_3d(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLsizei d, GLint border,
                         GLenum format, GLenum type, const void *data) {
    rt_ios_srgb_tex_image(target, level, internal);
    void *owned; const void *pixels = rgba_copy(&format, &type, data, (size_t)w * h * d, &owned);
    GLint previous = with_unit_begin();
    glTexImage3D(target, level, sized_rgba(internal), w, h, d, border, format, type, pixels);
    with_unit_end(previous);
    free(owned);
}
static void tex_sub_image_3d(GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d,
                             GLenum format, GLenum type, const void *data) {
    void *owned; const void *pixels = rgba_copy(&format, &type, data, (size_t)w * h * d, &owned);
    GLint previous = with_unit_begin();
    glTexSubImage3D(target, level, x, y, z, w, h, d, format, type, pixels);
    with_unit_end(previous);
    free(owned);
}
// Paramètres de texture : les quatre entrées (i, iv, f, fv) suivent le même
// chemin. Le paramètre EXT_texture_sRGB_decode est absorbé (srgb.c) ; une
// texture 3D va directement à OpenGL ES ; sinon gl4es, puis les niveaux et LOD
// de mipmaps qu'il ne transmet pas.
enum { PARAM_I, PARAM_IV, PARAM_F, PARAM_FV };
static void tex_parameter(int kind, GLenum target, GLenum name, GLint i, const GLint *iv, GLfloat f, const GLfloat *fv) {
    GLfloat value = kind == PARAM_I ? (GLfloat)i : kind == PARAM_IV ? (GLfloat)iv[0] : kind == PARAM_F ? f : fv[0];
    GLint ivalue = kind == PARAM_I ? i : kind == PARAM_IV ? iv[0] : (GLint)value;
    trace_parameter(target, name, value, kind == PARAM_FV && name == 0x1004 ? fv : NULL);
    rt_ios_srgb_wrap_mode(target, name, ivalue);
    if (name == TEXTURE_SRGB_DECODE) { rt_ios_srgb_decode(target, ivalue); return; }
    int es = target == TARGET_3D;
    GLint previous = es ? with_unit_begin() : 0;
    switch (kind) {
    case PARAM_I: if (es) glTexParameteri(target, name, i); else gl4es_tex_parameteri(target, name, i); break;
    case PARAM_IV: if (es) glTexParameteri(target, name, iv[0]); else gl4es_tex_parameteriv(target, name, iv); break;
    case PARAM_F: if (es) glTexParameterf(target, name, f); else gl4es_tex_parameterf(target, name, f); break;
    default: if (es) glTexParameterfv(target, name, fv); else gl4es_tex_parameterfv(target, name, fv); break;
    }
    if (es) with_unit_end(previous);
    else if (level_parameter(name)) es_level_parameter(target, name, value);
}
static void tex_parameteri(GLenum t, GLenum n, GLint v) { tex_parameter(PARAM_I, t, n, v, NULL, 0, NULL); }
static void tex_parameteriv(GLenum t, GLenum n, const GLint *v) { tex_parameter(PARAM_IV, t, n, 0, v, 0, NULL); }
static void tex_parameterf(GLenum t, GLenum n, GLfloat v) { tex_parameter(PARAM_F, t, n, 0, NULL, v, NULL); }
static void tex_parameterfv(GLenum t, GLenum n, const GLfloat *v) { tex_parameter(PARAM_FV, t, n, 0, NULL, 0, v); }

// ---- textures 16 bits normalisées (UNSIGNED_SHORT) ----
// OpenGL ES n'a pas de RGBA16 normalisé et gl4es le rend noir (mesuré) : c'est
// le format des pages de lightmaps HDR de Source, d'où des murs noirs. Les
// envois RGBA16/RGB16 deviennent des demi-flottants (RGBA16F/RGB16F, même
// valeur v / 65535, filtrables en ES 3) ; en 8 bits, les lightmaps sombres
// n'avaient que quelques niveaux par canal, d'où des aplats irisés sur les
// murs. Autres formats 16 bits : réduits à 8 bits (octet de poids fort).
static void (*g4_tex_image_2d_plain)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
static void (*g4_tex_sub_image_2d_plain)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);
static void (*g4_pixel_storei)(GLenum, GLint);
static int channels(GLenum format) {
    switch (format) {
    case GL_RGBA: case 0x80E1 /* BGRA */: return 4;
    case GL_RGB: case 0x80E0 /* BGR */: return 3;
    case GL_LUMINANCE_ALPHA: return 2;
    case GL_LUMINANCE: case GL_ALPHA: case 0x1903 /* RED */: return 1;
    default: return 0;
    }
}
static unsigned char *narrow_u16(const void *data, GLsizei w, GLsizei h, int n) {
    if (!data || w <= 0 || h <= 0) return NULL;
    GLint alignment = 4; gl4es_get_integerv(GL_UNPACK_ALIGNMENT, &alignment);
    if (alignment < 1) alignment = 1;
    size_t row = (size_t)w * n * 2, stride = (row + (size_t)alignment - 1) / (size_t)alignment * (size_t)alignment;
    unsigned char *out = malloc((size_t)w * h * n);
    if (!out) return NULL;
    for (GLsizei y = 0; y < h; ++y) {
        const unsigned short *src = (const unsigned short *)((const unsigned char *)data + (size_t)y * stride);
        unsigned char *dst = out + (size_t)y * w * n;
        for (size_t i = 0; i < (size_t)w * n; ++i) dst[i] = (unsigned char)(src[i] >> 8);
    }
    return out;
}
// v / 65535 en demi-flottant, BGRA remis en RGBA (format à passer : *format).
static unsigned short *half_u16(const void *data, GLsizei w, GLsizei h, int n, GLenum *format) {
    if (!data || w <= 0 || h <= 0) return NULL;
    GLint alignment = 4; gl4es_get_integerv(GL_UNPACK_ALIGNMENT, &alignment);
    if (alignment < 1) alignment = 1;
    size_t row = (size_t)w * n * 2, stride = (row + (size_t)alignment - 1) / (size_t)alignment * (size_t)alignment;
    __fp16 *out = malloc((size_t)w * h * n * sizeof(*out));
    if (!out) return NULL;
    int swap = *format == 0x80E1 /* BGRA */ || *format == 0x80E0 /* BGR */;
    if (swap) *format = *format == 0x80E1 ? GL_RGBA : GL_RGB;
    for (GLsizei y = 0; y < h; ++y) {
        const unsigned short *src = (const unsigned short *)((const unsigned char *)data + (size_t)y * stride);
        __fp16 *dst = out + (size_t)y * w * n;
        for (GLsizei x = 0; x < w; ++x)
            for (int c = 0; c < n; ++c) {
                int from = swap && c < 3 ? 2 - c : c;
                dst[(size_t)x * n + c] = (__fp16)(src[(size_t)x * n + from] / 65535.0f);
            }
    }
    return (unsigned short *)out;
}
static GLint half_internal(GLint internal) {
    switch (internal) { case 0x805B /* RGBA16 */: return 0x881A; case 0x8054 /* RGB16 */: return 0x881B; default: return 0; }
}
// Format interne de chaque texture 2D convertie en demi-flottants : les mises à
// jour partielles (glTexSubImage2D) doivent suivre la même conversion.
static unsigned char *half_textures; static size_t half_size;
static GLuint bound_2d(void) { GLint t = 0; gl4es_get_integerv(GL_TEXTURE_BINDING_2D, &t); return (GLuint)t; }
static void mark_half(GLuint texture, int on) {
    if (texture >= half_size) {
        size_t size = half_size ? half_size : 1024;
        while (size <= texture) size *= 2;
        unsigned char *grown = realloc(half_textures, size);
        if (!grown) return;
        memset(grown + half_size, 0, size - half_size); half_textures = grown; half_size = size;
    }
    half_textures[texture] = (unsigned char)on;
}
static void *traced(const char *name);
// Envoi avec un GL_UNPACK_ALIGNMENT donné, l'alignement d'avant rétabli.
static GLint unpack_alignment_push(GLint alignment) {
    GLint previous = 4; gl4es_get_integerv(GL_UNPACK_ALIGNMENT, &previous);
    g4_pixel_storei(GL_UNPACK_ALIGNMENT, alignment);
    return previous;
}
static void unpack_alignment_pop(GLint previous) { g4_pixel_storei(GL_UNPACK_ALIGNMENT, previous); }
static void narrow_init(void) {
    if (g4_tex_image_2d_plain) return;
    void *t = traced("glTexImage2D"), *u = traced("glTexSubImage2D");   // traces si P2_IOS_GL_TRACE
    g4_tex_image_2d_plain = t ? t : gl4es_GetProcAddress("glTexImage2D");
    g4_tex_sub_image_2d_plain = u ? u : gl4es_GetProcAddress("glTexSubImage2D");
    g4_pixel_storei = gl4es_GetProcAddress("glPixelStorei");
}
static GLint narrow_internal(GLint internal) {
    switch (internal) { case 0x805B /* RGBA16 */: return 0x8058; case 0x8054 /* RGB16 */: return 0x8051; default: return internal; }
}
// Taille d'un texel pour les formats couleur courants ; 0 si inconnue.
static size_t texel_bytes(GLenum format, GLenum type) {
    int n = channels(format);
    if (!n) return 0;
    switch (type) {
    case GL_UNSIGNED_BYTE: return (size_t)n;
    case 0x8367 /* 8_8_8_8_REV */: case 0x8035 /* 8_8_8_8 */: return 4;
    case GL_UNSIGNED_SHORT_5_6_5: case GL_UNSIGNED_SHORT_4_4_4_4: case GL_UNSIGNED_SHORT_5_5_5_1: return 2;
    case 0x140B /* HALF_FLOAT */: case 0x8D61 /* HALF_FLOAT_OES */: return (size_t)n * 2;
    case GL_FLOAT: return (size_t)n * 4;
    default: return 0;
    }
}
// P2_LIGHTMAP_LOG=1 : chaque envoi 16 bits (cartes de lumière) : texture, chemin pris,
// PBO lié, moyenne du premier canal, erreur GL après l'envoi (300 lignes au plus).
static void u16_log(const char *fn, GLuint texture, GLint level, GLsizei w, GLsizei h, GLenum f, const char *path, int pbo, const void *d, int n) {
    static int on = -1, lines;
    if (on < 0) on = getenv("P2_LIGHTMAP_LOG") != NULL;
    if (!on || lines >= 300) return;
    ++lines;
    double mean = -1; unsigned max = 0;
    if (d && !pbo && n > 0) {
        const unsigned short *p = d; size_t count = (size_t)w * h; double sum = 0;
        for (size_t k = 0; k < count; k += 7) { sum += p[k * n]; if (p[k * n] > max) max = p[k * n]; }
        mean = sum / ((count + 6) / 7);
    }
    GLenum (*error)(void) = gl4es_GetProcAddress("glGetError");
    fprintf(stderr, "[u16] %s tex %u lvl %d %dx%d fmt %#x path %s pbo %d mean %.0f max %u err %#x\n",
            fn, texture, level, w, h, f, path, pbo, mean, max, error ? error() : 0);
}
static void tex_image_2d(GLenum t, GLint l, GLint i, GLsizei w, GLsizei h, GLint b, GLenum f, GLenum ty, const void *d) {
    narrow_init();
    rt_ios_srgb_tex_image(t, l, i);
    int n = channels(f);
    // Cible de rendu créée sans données : OpenGL de bureau (Mac) la donne à
    // zéro, OpenGL ES/gl4es laissent son contenu indéfini, que les passes
    // plein écran (bloom, HDR) relisaient : voile de bruit. Remise à zéro.
    void *zeros = NULL;
    int pbo = unpack_pbo("glTexImage2D");
    if (pbo && ty == GL_UNSIGNED_SHORT) n = 0;   // envoi tel quel (voir unpack_pbo)
    if (!d && !pbo && w > 0 && h > 0 && ty != GL_UNSIGNED_SHORT) {
        size_t bytes = texel_bytes(f, ty);
        size_t row = ((size_t)w * bytes + 7) & ~(size_t)7;   // marge pour tout alignement de lignes
        if (bytes && (zeros = calloc(row, (size_t)h))) d = zeros;
    }
    GLint half = ty == GL_UNSIGNED_SHORT && n >= 3 ? half_internal(i) : 0;
    if (t == GL_TEXTURE_2D) mark_half(bound_2d(), half != 0);
    if (ty != GL_UNSIGNED_SHORT || !n) {
        g4_tex_image_2d_plain(t, l, i, w, h, b, f, ty, d); free(zeros);
        if (ty == GL_UNSIGNED_SHORT) u16_log("image", bound_2d(), l, w, h, f, pbo ? "raw-pbo" : "raw", pbo, d, channels(f));
        return;
    }
    if (half) {
        unsigned short *data = half_u16(d, w, h, n, &f);
        { GLint previous = unpack_alignment_push(2); g4_tex_image_2d_plain(t, l, half, w, h, b, f, GL_HALF_FLOAT, d ? data : NULL); unpack_alignment_pop(previous); }
        free(data);
        u16_log("image", bound_2d(), l, w, h, f, "half", pbo, d, n);
        return;
    }
    unsigned char *narrow = narrow_u16(d, w, h, n);
    { GLint previous = unpack_alignment_push(1); g4_tex_image_2d_plain(t, l, narrow_internal(i), w, h, b, f, GL_UNSIGNED_BYTE, d ? narrow : NULL); unpack_alignment_pop(previous); }
    free(narrow);
}
static void tex_sub_image_2d(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum ty, const void *d) {
    narrow_init();
    int n = channels(f), n0 = n, pbo = 0;
    if (ty == GL_UNSIGNED_SHORT && (pbo = unpack_pbo("glTexSubImage2D"))) n = 0;   // voir unpack_pbo
    if (ty != GL_UNSIGNED_SHORT || !n) {
        g4_tex_sub_image_2d_plain(t, l, x, y, w, h, f, ty, d);
        if (ty == GL_UNSIGNED_SHORT) u16_log("sub", bound_2d(), l, w, h, f, "raw", pbo, d, n0);
        return;
    }
    GLuint texture = t == GL_TEXTURE_2D ? bound_2d() : 0;
    if (texture && texture < half_size && half_textures[texture]) {
        unsigned short *data = half_u16(d, w, h, n, &f);
        if (!data) { u16_log("sub", texture, l, w, h, f, "half-nodata", pbo, d, n0); return; }
        { GLint previous = unpack_alignment_push(2); g4_tex_sub_image_2d_plain(t, l, x, y, w, h, f, GL_HALF_FLOAT, data); unpack_alignment_pop(previous); }
        free(data);
        u16_log("sub", texture, l, w, h, f, "half", pbo, d, n0);
        return;
    }
    unsigned char *narrow = narrow_u16(d, w, h, n);
    if (!narrow) { u16_log("sub", texture, l, w, h, f, "narrow-nodata", pbo, d, n0); return; }
    { GLint previous = unpack_alignment_push(1); g4_tex_sub_image_2d_plain(t, l, x, y, w, h, f, GL_UNSIGNED_BYTE, narrow); unpack_alignment_pop(previous); }
    free(narrow);
    u16_log("sub", texture, l, w, h, f, "narrow", pbo, d, n0);
}

// ---- requêtes GL_SAMPLES_PASSED ----
// Celles de gl4es rendent toujours 0. Ici : le compteur de count_pixels quand le nuanceur
// d'exposition a tracé, sinon la réponse oui/non du pilote (1 ou 0), qui suffit aux tests de
// visibilité (le moteur compare deux requêtes). Le compteur est dans un tampon projeté en permanence
// (EXT_buffer_storage), lu en mémoire sans appel au pilote ni attente du GPU. Un résultat
// est annoncé prêt PIXEL_DELAY images après la requête, le GPU a fini depuis longtemps. (Une fence
// interrogée sans vidage ne se signalait jamais sur Adreno.)
#define PIXEL_DELAY 4
#define SAMPLES_PASSED 0x8914
#define ATOMIC_COUNTER_BUFFER 0x92C0
typedef struct { GLuint buffer, any, result, scale; volatile GLuint *count; unsigned frame; int pending, exposure; } PixelQuery;
static unsigned swaps;   // images présentées
static PixelQuery pixel_queries[4096];
static struct {
    void (*GenBuffers)(GLsizei, GLuint *); void (*BindBuffer)(GLenum, GLuint); void (*BindBufferBase)(GLenum, GLuint, GLuint);
    void (*BufferData)(GLenum, GLsizeiptr, const void *, GLenum); void *(*MapBufferRange)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
    GLboolean (*UnmapBuffer)(GLenum); void (*MemoryBarrier)(GLbitfield); void (*GenQueries)(GLsizei, GLuint *);
    void (*BufferStorage)(GLenum, GLsizeiptr, const void *, GLbitfield);
    void (*BeginQuery)(GLenum, GLuint); void (*EndQuery)(GLenum); void (*GetQueryObjectuiv)(GLuint, GLenum, GLuint *);
} px;
static void (*g4_begin_query)(GLenum, GLuint), (*g4_end_query)(GLenum), (*g4_query_iv)(GLuint, GLenum, GLint *),
            (*g4_query_uiv)(GLuint, GLenum, GLuint *);
static int pixel_queries_ready(void) {
    static int ready = -1;
    if (ready >= 0) return ready;
    g4_begin_query = gl4es_GetProcAddress("glBeginQuery"); g4_end_query = gl4es_GetProcAddress("glEndQuery");
    g4_query_iv = gl4es_GetProcAddress("glGetQueryObjectiv"); g4_query_uiv = gl4es_GetProcAddress("glGetQueryObjectuiv");
    ready = counting();
#define PX(name) do { *(void **)&px.name = dlsym(gles, "gl" #name); if (!px.name) ready = 0; } while (0)
    PX(GenBuffers); PX(BindBuffer); PX(BindBufferBase); PX(BufferData); PX(MapBufferRange); PX(UnmapBuffer); PX(MemoryBarrier);
    PX(GenQueries); PX(BeginQuery); PX(EndQuery); PX(GetQueryObjectuiv);
#undef PX
    const char *extensions = (const char *)real_get_string(GL_EXTENSIONS);
    if (extensions && strstr(extensions, "GL_EXT_buffer_storage")) *(void **)&px.BufferStorage = dlsym(gles, "glBufferStorageEXT");
    if (!px.BufferStorage && ready) fprintf(stderr, "[gl-android] no EXT_buffer_storage: pixel counts read through the driver (slower)\n");
    return ready;
}
// Le tracé qui compte part dans une cible de PIXEL_W x PIXEL_H. Dans celle du moteur (l'image entière),
// il obligerait un GPU à tuiles à l'écrire en mémoire et à la relire. Il n'y dessine rien de visible, et le moteur n'utilise que des proportions.
#define PIXEL_W 256
#define PIXEL_H 160
static struct { GLuint fbo; int on, scissor; GLint draw, viewport[4]; } pixel_target;
static void pixel_redirect(GLuint program) {
    static void (*viewport)(GLint, GLint, GLsizei, GLsizei), (*disable)(GLenum), (*gen_fbo)(GLsizei, GLuint *), (*gen_rb)(GLsizei, GLuint *),
                (*bind_rb)(GLenum, GLuint), (*rb_storage)(GLenum, GLenum, GLsizei, GLsizei), (*fbo_rb)(GLenum, GLenum, GLenum, GLuint);
    static GLboolean (*is_enabled)(GLenum);
    GLint counters = 0;
    if (pixel_target.on) return;
    glGetProgramiv(program, 0x92D9 /* ACTIVE_ATOMIC_COUNTER_BUFFERS */, &counters);
    if (counters <= 0) return;
    if (!viewport) {
        *(void **)&viewport = dlsym(gles, "glViewport"); *(void **)&disable = dlsym(gles, "glDisable");
        *(void **)&is_enabled = dlsym(gles, "glIsEnabled"); *(void **)&gen_fbo = dlsym(gles, "glGenFramebuffers");
        *(void **)&gen_rb = dlsym(gles, "glGenRenderbuffers"); *(void **)&bind_rb = dlsym(gles, "glBindRenderbuffer");
        *(void **)&rb_storage = dlsym(gles, "glRenderbufferStorage"); *(void **)&fbo_rb = dlsym(gles, "glFramebufferRenderbuffer");
    }
    real_get_integerv(GL_DRAW_FRAMEBUFFER_BINDING, &pixel_target.draw);
    real_get_integerv(GL_VIEWPORT, pixel_target.viewport);
    pixel_target.scissor = is_enabled(GL_SCISSOR_TEST);
    if (!pixel_target.fbo) {
        GLint bound = 0; GLuint rb = 0;
        real_get_integerv(GL_RENDERBUFFER_BINDING, &bound);
        gen_rb(1, &rb); bind_rb(GL_RENDERBUFFER, rb); rb_storage(GL_RENDERBUFFER, GL_RGBA8, PIXEL_W, PIXEL_H);
        bind_rb(GL_RENDERBUFFER, (GLuint)bound);
        gen_fbo(1, &pixel_target.fbo); real_bind_framebuffer(GL_DRAW_FRAMEBUFFER, pixel_target.fbo);
        fbo_rb(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
    } else real_bind_framebuffer(GL_DRAW_FRAMEBUFFER, pixel_target.fbo);
    viewport(0, 0, PIXEL_W, PIXEL_H);
    if (pixel_target.scissor) disable(GL_SCISSOR_TEST);
    pixel_target.on = 1;
}
static void pixel_restore(void) {
    static void (*viewport)(GLint, GLint, GLsizei, GLsizei), (*enable)(GLenum);
    if (!pixel_target.on) return;
    if (!viewport) { *(void **)&viewport = dlsym(gles, "glViewport"); *(void **)&enable = dlsym(gles, "glEnable"); }
    real_bind_framebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)pixel_target.draw);
    viewport(pixel_target.viewport[0], pixel_target.viewport[1], pixel_target.viewport[2], pixel_target.viewport[3]);
    if (pixel_target.scissor) enable(GL_SCISSOR_TEST);
    pixel_target.on = 0;
}
static PixelQuery *pixel_query_of(GLuint id) { return id && id < 4096 && pixel_queries_ready() ? &pixel_queries[id] : NULL; }
static void begin_query(GLenum target, GLuint id) {
    PixelQuery *q = target == SAMPLES_PASSED ? pixel_query_of(id) : NULL;
    if (!q) { pixel_queries_ready(); g4_begin_query(target, id); return; }
    static const GLuint zero;
    if (!q->buffer) {
        px.GenBuffers(1, &q->buffer); px.GenQueries(1, &q->any);
        px.BindBuffer(ATOMIC_COUNTER_BUFFER, q->buffer);
        if (px.BufferStorage) {
            const GLbitfield flags = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | 0x40 /* PERSISTENT */ | 0x80 /* COHERENT */;
            px.BufferStorage(ATOMIC_COUNTER_BUFFER, sizeof(zero), &zero, flags);
            q->count = px.MapBufferRange(ATOMIC_COUNTER_BUFFER, 0, sizeof(zero), flags);
        }
    }
    if (q->count) *q->count = 0;   // le GPU n'y touche plus : la requête précédente est lue ou périmée
    else {
        px.BindBuffer(ATOMIC_COUNTER_BUFFER, q->buffer);
        px.BufferData(ATOMIC_COUNTER_BUFFER, sizeof(zero), &zero, GL_DYNAMIC_READ);
    }
    px.BindBufferBase(ATOMIC_COUNTER_BUFFER, 0, q->buffer);
    px.BeginQuery(GL_ANY_SAMPLES_PASSED, q->any);
    q->pending = 1; pixel_query = id;
}
static void end_query(GLenum target) {
    PixelQuery *q = target == SAMPLES_PASSED ? pixel_query_of(pixel_query) : NULL;
    if (!q) { pixel_queries_ready(); g4_end_query(target); return; }
    px.EndQuery(GL_ANY_SAMPLES_PASSED);
    px.MemoryBarrier(q->count ? 0x4000 /* CLIENT_MAPPED_BUFFER_BARRIER_BIT */ : 0x200 /* BUFFER_UPDATE_BARRIER_BIT */);
    // Le nuanceur d'exposition a tracé : c'est son compteur qui répond, sans interroger le pilote.
    q->exposure = pixel_target.on;
    unsigned area = (unsigned)pixel_target.viewport[2] * (unsigned)pixel_target.viewport[3] / (PIXEL_W * PIXEL_H);
    q->scale = area ? area : 1;
    pixel_restore();
    px.BindBufferBase(ATOMIC_COUNTER_BUFFER, 0, 0);
    q->frame = swaps;
    pixel_query = 0;
}
// 1 si le résultat est là (attendu si wait).
static int pixel_query_finish(PixelQuery *q, int wait) {
    if (!q->pending) return 1;
    if (!wait && swaps - q->frame < PIXEL_DELAY) return 0;
    q->pending = 0; q->result = 0;
    if (!q->exposure) {
        GLuint any = 0;
        px.GetQueryObjectuiv(q->any, GL_QUERY_RESULT, &any);
        q->result = any != 0;
    } else if (q->count) q->result = *q->count * q->scale;
    else {
        px.BindBuffer(ATOMIC_COUNTER_BUFFER, q->buffer);
        const GLuint *count = px.MapBufferRange(ATOMIC_COUNTER_BUFFER, 0, sizeof(*count), GL_MAP_READ_BIT);
        if (count) { q->result = *count * q->scale; px.UnmapBuffer(ATOMIC_COUNTER_BUFFER); }
        px.BindBuffer(ATOMIC_COUNTER_BUFFER, 0);
    }
    return 1;
}
static int pixel_query_get(GLuint id, GLenum name, GLuint *value) {
    PixelQuery *q = pixel_query_of(id);
    if (!q || !q->buffer) return 0;
    if (name == GL_QUERY_RESULT_AVAILABLE) *value = (GLuint)pixel_query_finish(q, 0);
    else if (name == GL_QUERY_RESULT) { pixel_query_finish(q, 1); *value = q->result; }
    else return 0;
    return 1;
}
static void query_iv(GLuint id, GLenum name, GLint *value) {
    GLuint v; if (pixel_query_get(id, name, &v)) *value = (GLint)v; else { pixel_queries_ready(); g4_query_iv(id, name, value); }
}
static void query_uiv(GLuint id, GLenum name, GLuint *value) {
    if (!pixel_query_get(id, name, value)) { pixel_queries_ready(); g4_query_uiv(id, name, value); }
}

// Diagnostic (P2_PASS_DUMP, runtime/gl.c) : état réel du pilote ES pour chaque échantillonneur du programme courant.
void rt_android_gl_dump_textures(FILE *out) {
    // Par dlsym : un appel direct irait chez gl4es (voir es_fn).
#define ES(name) static __typeof__(&name) name##_; if (!name##_) *(void **)&name##_ = dlsym(gles, #name); if (!name##_) return
    ES(glGetIntegerv);    ES(glGetActiveUniform);    ES(glGetUniformiv);    ES(glGetUniformLocation);
    ES(glGetTexParameteriv);    ES(glGenFramebuffers);    ES(glBindFramebuffer);    ES(glFramebufferTexture2D);
    ES(glCheckFramebufferStatus);    ES(glReadPixels);    ES(glDeleteFramebuffers);    ES(glGetError);
#undef ES
    while (glGetError_()) {}
    GLint program = 0, active = GL_TEXTURE0, count = 0;
    glGetIntegerv_(GL_CURRENT_PROGRAM, &program); glGetIntegerv_(GL_ACTIVE_TEXTURE, &active);
    if (!program) return;
    glGetProgramiv((GLuint)program, GL_ACTIVE_UNIFORMS, &count);
    for (GLint i = 0; i < count; ++i) {
        char name[64]; GLint size = 0, unit = 0, tex = 0; GLenum type = 0;
        glGetActiveUniform_((GLuint)program, (GLuint)i, sizeof(name), NULL, &size, &type, name);
        int cube = type == GL_SAMPLER_CUBE, flat = type == GL_SAMPLER_2D || type == GL_SAMPLER_2D_SHADOW;
        if (!strncmp(name, "p2_", 3)) { glGetUniformiv_((GLuint)program, glGetUniformLocation_((GLuint)program, name), &unit); fprintf(out, "  %s=%#x\n", name, (unsigned)unit); continue; }
        if (!cube && !flat) continue;
        glGetUniformiv_((GLuint)program, glGetUniformLocation_((GLuint)program, name), &unit);
        glActiveTexture(GL_TEXTURE0 + (GLenum)unit);
        GLenum target = cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D; GLint minf = 0, magf = 0, base = 0, max = 0, wrap = 0, compare = 0;
        glGetIntegerv_(cube ? GL_TEXTURE_BINDING_CUBE_MAP : GL_TEXTURE_BINDING_2D, &tex);
        glGetTexParameteriv_(target, GL_TEXTURE_MIN_FILTER, &minf); glGetTexParameteriv_(target, GL_TEXTURE_MAG_FILTER, &magf);
        glGetTexParameteriv_(target, GL_TEXTURE_BASE_LEVEL, &base); glGetTexParameteriv_(target, GL_TEXTURE_MAX_LEVEL, &max);
        glGetTexParameteriv_(target, GL_TEXTURE_WRAP_S, &wrap); glGetTexParameteriv_(target, GL_TEXTURE_COMPARE_MODE, &compare);
        fprintf(out, "  %s unit %d %s tex %d min %#x mag %#x base %d max %d wrap %#x compare %#x", name, unit, cube ? "cube" : "2d", tex, minf, magf, base, max, wrap, compare);
        if (cube && tex) {   // un texel au centre de chaque face
            GLint draw = 0, read = 0; GLuint fbo; glGetIntegerv_(GL_DRAW_FRAMEBUFFER_BINDING, &draw); glGetIntegerv_(GL_READ_FRAMEBUFFER_BINDING, &read);
            glGenFramebuffers_(1, &fbo); glBindFramebuffer_(GL_READ_FRAMEBUFFER, fbo);
            for (int f = 0; f < 6; ++f) {
                unsigned char texel[4] = {0};
                glFramebufferTexture2D_(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + (GLenum)f, (GLuint)tex, 0);
                if (glCheckFramebufferStatus_(GL_READ_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(out, " face%d ?", f); continue; }
                glReadPixels_(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, texel);
                fprintf(out, " face%d %d,%d,%d,%d", f, texel[0], texel[1], texel[2], texel[3]);
            }
            glBindFramebuffer_(GL_READ_FRAMEBUFFER, (GLuint)read); glDeleteFramebuffers_(1, &fbo); (void)draw;
        }
        fputc('\n', out);
    }
    glActiveTexture((GLenum)active);
    GLenum error = glGetError_(); if (error) fprintf(out, "  erreur GL %#x\n", error);
}

// Références directes de gl.c, que gl4es n'exporte pas sous ces noms.
void gl4es_glDeleteSync(SyncObject sync) { delete_sync(sync); }
GLboolean gl4es_glUnmapBuffer(GLenum target);
GLboolean gl4es_glUnmapBufferARB(GLenum target) { return gl4es_glUnmapBuffer(target); }

void *rt_host_gl_open(void) { return (void *)1; }   // gl4es est lié statiquement
void *rt_host_gl_symbol(void *library, const char *name) {
    (void)library;
    static const struct { const char *name; void *fn; } extras[] = {
        {"glFenceSync", (void *)fence_sync}, {"glClientWaitSync", (void *)client_wait_sync},
        {"glWaitSync", (void *)wait_sync}, {"glDeleteSync", (void *)delete_sync},
        {"glGetSynciv", (void *)get_synciv}, {"glGetString", (void *)get_string},
        {"glCheckFramebufferStatus", (void *)check_framebuffer_status},
        {"glTexParameteri", (void *)tex_parameteri}, {"glTexParameteriv", (void *)tex_parameteriv},
        {"glTexParameterf", (void *)tex_parameterf}, {"glTexParameterfv", (void *)tex_parameterfv},
        {"glBindTexture", (void *)bind_texture}, {"glBindTextureEXT", (void *)bind_texture},
        {"glTexImage3D", (void *)tex_image_3d}, {"glTexImage3DEXT", (void *)tex_image_3d},
        {"glTexImage2D", (void *)tex_image_2d}, {"glTexSubImage2D", (void *)tex_sub_image_2d},
        {"glTexSubImage3D", (void *)tex_sub_image_3d}, {"glTexSubImage3DEXT", (void *)tex_sub_image_3d},
        {"glCheckFramebufferStatusEXT", (void *)check_framebuffer_status},
        {"glBeginQuery", (void *)begin_query}, {"glBeginQueryARB", (void *)begin_query},
        {"glEndQuery", (void *)end_query}, {"glEndQueryARB", (void *)end_query},
        {"glGetQueryObjectiv", (void *)query_iv}, {"glGetQueryObjectivARB", (void *)query_iv},
        {"glGetQueryObjectuiv", (void *)query_uiv}, {"glGetQueryObjectuivARB", (void *)query_uiv},
    };
    for (size_t i = 0; i < sizeof(extras) / sizeof(*extras); ++i) {
        if (strcmp(name, extras[i].name)) continue;
        if (!gl4es_get_string) return NULL;   // avant le premier contexte : rien
        int sync = strstr(name, "Sync") != NULL;
        return sync && !es_fence_sync ? NULL : rt_ios_srgb_wrap(name, extras[i].fn);
    }
    void *wrapper = gl4es_get_string ? traced(name) : NULL;
    if (wrapper) return rt_ios_srgb_wrap(name, wrapper);
    return gl4es_get_string ? rt_ios_srgb_wrap(name, gl4es_GetProcAddress(name)) : gl4es_GetProcAddress(name);
}

// ---- contexte, présentation (partie propre à Android) ----------------------------

// Contexte et groupe de partage : SDL ne crée ici qu'un contexte ; un seul groupe.
void *rt_ios_gl_current_context(void) { return SDL_GL_GetCurrentContext(); }
void *rt_ios_gl_share_group(void *context) {
    static char group;
    return context ? (void *)&group : NULL;
}

// Attributs du tampon par défaut. SDL choisit la configuration EGL à la création
// de la fenêtre (SDL_CreateWindow, runtime/android/sdl_android.c), donc avant le
// contexte : les deux appellent cette fonction. togl dessine dans le tampon 0 de
// SDL (couleur 8888, profondeur 24, stencil 8) comme sur macOS.
void rt_android_gl_attributes(void) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);   // ES 3 : 16 unités de texture (togl en utilise 16)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
}

SDL_GLContext rt_ios_gl_create_context(SDL_Window *window) {
    rt_android_gl_attributes();
    SDL_GLContext context = SDL_GL_CreateContext(window);
    if (!context) {
        fprintf(stderr, "[gl-android] SDL_GL_CreateContext : %s\n", SDL_GetError());
        return NULL;
    }
    SDL_GL_GetDrawableSize(window, &drawable_width, &drawable_height);
    pthread_once(&once, start_gl4es);
    fprintf(stderr, "[gl-android] contexte ES 3, tampon par défaut %dx%d, GL_RENDERER = %s\n", drawable_width, drawable_height,
            real_get_string ? (const char *)real_get_string(GL_RENDERER) : "?");
    // Portal views need a stencil buffer in the default framebuffer: log what EGL really gave.
    int depth_bits = -1, stencil_bits = -1;
    SDL_GL_GetAttribute(SDL_GL_DEPTH_SIZE, &depth_bits);
    SDL_GL_GetAttribute(SDL_GL_STENCIL_SIZE, &stencil_bits);
    fprintf(stderr, "[gl-android] default framebuffer: depth %d bits, stencil %d bits\n", depth_bits, stencil_bits);
    return context;
}

// Compatibilité avec ios/metal_ios.m : sans objet ici (pas de fréquence d'écran à demander).
void rt_ios_request_frame_rate(void) {}

// P2_IOS_PROBE_FRAMES=1 : toutes les 120 images, quelques pixels du tampon par défaut
// juste avant la présentation (noir partout = rien n'y est dessiné).
static void probe_frame(void) {
    static int frame;
    if (!RT_IOS_DEBUG_BUILD || !RT_IOS_ENV_FLAG("P2_IOS_PROBE_FRAMES", 0) || ++frame % 120) return;
    void (*read)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *) = dlsym(gles, "glReadPixels");
    GLint bound = 0; real_get_integerv(GL_FRAMEBUFFER_BINDING, &bound);
    real_bind_framebuffer(GL_FRAMEBUFFER, system_framebuffer);
    unsigned char p[5][4] = {{0}};
    int xs[5] = {drawable_width / 2, drawable_width / 4, 3 * drawable_width / 4, drawable_width / 2, drawable_width / 2};
    int ys[5] = {drawable_height / 2, drawable_height / 2, drawable_height / 2, drawable_height / 4, 3 * drawable_height / 4};
    for (int i = 0; i < 5; ++i) read(xs[i], ys[i], 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p[i]);
    real_bind_framebuffer(GL_FRAMEBUFFER, (GLuint)bound);
    fprintf(stderr, "[gl-android] image %d, FBO lié %d : pixels %02x%02x%02x %02x%02x%02x %02x%02x%02x %02x%02x%02x %02x%02x%02x\n",
            frame, bound, p[0][0], p[0][1], p[0][2], p[1][0], p[1][1], p[1][2], p[2][0], p[2][1], p[2][2],
            p[3][0], p[3][1], p[3][2], p[4][0], p[4][1], p[4][2]);
}

// Avant l'arrière-plan (lifecycle) : le travail GPU déjà soumis par le contexte
// courant de ce thread est terminé.
void rt_ios_gl_finish(void) {
    if (!gles || !SDL_GL_GetCurrentContext()) return;
    static void (*finish)(void);
    if (!finish) finish = dlsym(gles, "glFinish");
    if (finish) finish();
}

static double now_seconds(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

// Plafond sous 60 i/s (P2_IOS_MAX_FPS=30, 40) : l'écran ne cadence qu'à 60 ou 120 Hz,
// la présentation attend donc l'échéance de l'image. Appelé verrou invité relâché.
static void limit_frame_rate(void) {
    static double next;
    int fps = rt_ios_max_fps();
    if (fps <= 0 || fps >= 60) { next = 0; return; }
    double now = now_seconds(), period = 1.0 / fps;
    if (next > now) {
        struct timespec wait = {0, (long)((next - now) * 1e9)};
        nanosleep(&wait, NULL);
        now = now_seconds();
    }
    next = next > 0 && now - next < period ? next + period : now + period;   // en retard d'une image : on repart
}

void rt_ios_draws_frame_end(void);   // runtime/ios/srgb.c
_Atomic unsigned long rt_ios_frames;   // images présentées
void rt_ios_gl_swap_window(SDL_Window *window) {
    ++swaps;
    // En arrière-plan : aucun appel GL (le contexte peut ne plus avoir de surface).
    if (rt_ios_app_state() == 2) return;
    ++rt_ios_frames;
    rt_ios_draws_frame_end();
    gl4es_pre_swap();
    probe_frame();
    // P2_IOS_NO_PRESENT=1 (banc) : images rendues mais jamais présentées.
    if (RT_IOS_ENV_FLAG("P2_IOS_NO_PRESENT", 0)) {
        static void (*flush)(void);
        if (!flush) flush = dlsym(gles, "glFlush");
        flush();
        gl4es_post_swap();
        return;
    }
    limit_frame_rate();
    SDL_GL_SwapWindow(window);   // ce fichier n'inclut pas gl_ios.h : l'appel SDL est le vrai
    gl4es_post_swap();
}
