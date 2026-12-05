// Appels GL directs du runtime (gl.c, sdl_video.c, fps_overlay.c) vers gl4es, sur Android.
//
// Sous Darwin les en-têtes de gl4es renomment tout appel glX en gl4es_glX : le runtime appelle ainsi
// l'implémentation de gl4es, jamais un pilote. Ailleurs, les en-têtes ne renomment rien, ne déclarent
// pas tout (le GL 1.5 est dans glext.h, derrière GL_GLEXT_PROTOTYPES) et la bibliothèque exporte
// des alias dont l'existence dépend de sa compilation. Ces enveloppes obtiennent chaque fonction
// par gl4es_GetProcAddress (le même chemin que les appels de l'invité), sans rien supposer des
// en-têtes ni des symboles. Inclus par ios/gl_ios.h après <GL/gl.h> et <GL/glext.h>.
#pragma once
#include <stdio.h>
#include <stdlib.h>

void *gl4es_GetProcAddress(const char *name);
// Définies par runtime/android/gl_android.c (gl4es n'a ni glDeleteSync ni glUnmapBufferARB).
void gl4es_glDeleteSync(struct __GLsync *sync);
GLboolean gl4es_glUnmapBufferARB(GLenum target);

static inline void *rt_gl4es_lookup(const char *name) {
    void *function = gl4es_GetProcAddress(name);
    if (!function) { fprintf(stderr, "[gl-android] gl4es n'a pas %s\n", name); abort(); }
    return function;
}
#define RT_GL4ES_VOID(NAME, PARAMS, ARGS) \
    static inline void rt_gl4es_##NAME PARAMS { \
        static void (*function) PARAMS; \
        if (!function) *(void **)&function = rt_gl4es_lookup(#NAME); \
        function ARGS; }
#define RT_GL4ES_RET(RET, NAME, PARAMS, ARGS) \
    static inline RET rt_gl4es_##NAME PARAMS { \
        static RET (*function) PARAMS; \
        if (!function) *(void **)&function = rt_gl4es_lookup(#NAME); \
        return function ARGS; }

RT_GL4ES_VOID(glBufferSubData, (GLenum t, GLintptr o, GLsizeiptr s, const void *d), (t, o, s, d))
RT_GL4ES_VOID(glGetBufferParameteriv, (GLenum t, GLenum p, GLint *v), (t, p, v))
RT_GL4ES_VOID(glGetIntegerv, (GLenum p, GLint *v), (p, v))
RT_GL4ES_VOID(glGetTexLevelParameteriv, (GLenum t, GLint l, GLenum p, GLint *v), (t, l, p, v))
RT_GL4ES_VOID(glBindBuffer, (GLenum t, GLuint b), (t, b))
RT_GL4ES_RET(void *, glMapBuffer, (GLenum t, GLenum a), (t, a))
RT_GL4ES_RET(GLboolean, glUnmapBuffer, (GLenum t), (t))
RT_GL4ES_VOID(glBeginQuery, (GLenum t, GLuint id), (t, id))
RT_GL4ES_VOID(glEndQuery, (GLenum t), (t))
RT_GL4ES_VOID(glGenQueries, (GLsizei n, GLuint *ids), (n, ids))
RT_GL4ES_VOID(glGetQueryObjectiv, (GLuint id, GLenum p, GLint *v), (id, p, v))
RT_GL4ES_VOID(glPixelStorei, (GLenum p, GLint v), (p, v))
RT_GL4ES_VOID(glReadBuffer, (GLenum m), (m))
RT_GL4ES_VOID(glReadPixels, (GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *d), (x, y, w, h, f, t, d))
RT_GL4ES_VOID(glBindFramebuffer, (GLenum t, GLuint f), (t, f))
RT_GL4ES_VOID(glClear, (GLbitfield m), (m))
RT_GL4ES_VOID(glClearColor, (GLfloat r, GLfloat g, GLfloat b, GLfloat a), (r, g, b, a))
RT_GL4ES_VOID(glColorMask, (GLboolean r, GLboolean g, GLboolean b, GLboolean a), (r, g, b, a))
RT_GL4ES_VOID(glDisable, (GLenum c), (c))
RT_GL4ES_VOID(glEnable, (GLenum c), (c))
RT_GL4ES_VOID(glPopAttrib, (void), ())
RT_GL4ES_VOID(glPushAttrib, (GLbitfield m), (m))
RT_GL4ES_VOID(glScissor, (GLint x, GLint y, GLsizei w, GLsizei h), (x, y, w, h))

// From here on, glX in the runtime files means the wrapper (or our own gl4es_ definition).
#undef glBufferSubData
#undef glGetBufferParameteriv
#undef glGetIntegerv
#undef glGetTexLevelParameteriv
#undef glBindBuffer
#undef glMapBuffer
#undef glUnmapBuffer
#undef glBeginQuery
#undef glEndQuery
#undef glGenQueries
#undef glGetQueryObjectiv
#undef glPixelStorei
#undef glReadBuffer
#undef glReadPixels
#undef glBindFramebuffer
#undef glClear
#undef glClearColor
#undef glColorMask
#undef glDisable
#undef glEnable
#undef glPopAttrib
#undef glPushAttrib
#undef glScissor
#undef glDeleteSync
#undef glUnmapBufferARB
#define glBufferSubData rt_gl4es_glBufferSubData
#define glGetBufferParameteriv rt_gl4es_glGetBufferParameteriv
#define glGetIntegerv rt_gl4es_glGetIntegerv
#define glGetTexLevelParameteriv rt_gl4es_glGetTexLevelParameteriv
#define glBindBuffer rt_gl4es_glBindBuffer
#define glMapBuffer rt_gl4es_glMapBuffer
#define glUnmapBuffer rt_gl4es_glUnmapBuffer
#define glBeginQuery rt_gl4es_glBeginQuery
#define glEndQuery rt_gl4es_glEndQuery
#define glGenQueries rt_gl4es_glGenQueries
#define glGetQueryObjectiv rt_gl4es_glGetQueryObjectiv
#define glPixelStorei rt_gl4es_glPixelStorei
#define glReadBuffer rt_gl4es_glReadBuffer
#define glReadPixels rt_gl4es_glReadPixels
#define glBindFramebuffer rt_gl4es_glBindFramebuffer
#define glClear rt_gl4es_glClear
#define glClearColor rt_gl4es_glClearColor
#define glColorMask rt_gl4es_glColorMask
#define glDisable rt_gl4es_glDisable
#define glEnable rt_gl4es_glEnable
#define glPopAttrib rt_gl4es_glPopAttrib
#define glPushAttrib rt_gl4es_glPushAttrib
#define glScissor rt_gl4es_glScissor
#define glDeleteSync gl4es_glDeleteSync
#define glUnmapBufferARB gl4es_glUnmapBufferARB
