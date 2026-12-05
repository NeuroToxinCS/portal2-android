// Pas de Metal sur Android : le jeu reste sur OpenGL (gl4es). Voir README-ANDROID.md
// pour la voie Vulkan (Turnip).
#include <stdio.h>
#include "metal_ios.h"
int rt_ios_metal_usable(char *why, size_t size) { if (size) snprintf(why, size, "pas de Metal sur Android"); return 0; }
void rt_ios_metal_config(char *out, size_t size) { if (size) out[0] = 0; }
int rt_ios_metal_prepare(void) { return 0; }
void rt_ios_metal_view_created(void *metal_view) { (void)metal_view; }
