// SDL sur Android : port de runtime/ios/sdl_ios.m. Sur Android les points sont des
// pixels (SDL donne la taille réelle de la surface), donc les enveloppes de
// sdl_ios.h sont des identités ; il reste le cycle de vie, la fenêtre (attributs EGL
// posés avant sa création) et la boucle d'événements.
#include <SDL.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lifecycle_ios.h"
#include "settings.h"

// Voir compat.h et mach-o/dyld.h : le thread du jeu (SDL_main) et le chemin de libmain.so.
pthread_t rt_android_main_thread;
char rt_android_exe[PATH_MAX];

void rt_android_gl_attributes(void);          // gl_android.c
void rt_ios_touch_controls_attach(SDL_Window *window);   // touch_android.c
void rt_android_display_poll(void);           // display_android.c
void rt_ios_game_state_poll(void);            // runtime/ios/game_state.c

float rt_ios_render_scale(void) { return 1.0f; }
void rt_ios_view_set_scale(void *view, float wanted) { (void)view; (void)wanted; }

// Taille de rendu en paysage : l'écran (android/main_android.c la passe en -w/-h).
// P2_ANDROID_RENDER_HEIGHT=1080 : hauteur voulue, largeur au même rapport ; elle ne
// change la résolution du jeu que si la surface suit (voir README-ANDROID.md).
void rt_ios_render_size(int *w, int *h) {
    *w = *h = 0;
    if (SDL_InitSubSystem(SDL_INIT_VIDEO)) return;
    SDL_Rect bounds;
    if (SDL_GetDisplayBounds(0, &bounds)) return;
    int width = bounds.w > bounds.h ? bounds.w : bounds.h, height = bounds.w > bounds.h ? bounds.h : bounds.w;
    const char *e = getenv("P2_ANDROID_RENDER_HEIGHT");
    int wanted = e && *e ? atoi(e) : 0;
    if (wanted > 0 && wanted < height) { width = (int)((long long)width * wanted / height); height = wanted; }
    *w = width; *h = height;
}

SDL_Window *rt_ios_create_window(const char *title, int x, int y, int w, int h, Uint32 flags) {
    rt_ios_lifecycle_init();
    if (flags & SDL_WINDOW_OPENGL) rt_android_gl_attributes();   // la configuration EGL se choisit ici
    SDL_Window *window = SDL_CreateWindow(title, x, y, w, h, flags);
    if (!window) fprintf(stderr, "[sdl-android] SDL_CreateWindow : %s\n", SDL_GetError());
    else rt_ios_touch_controls_attach(window);
    return window;
}
void rt_ios_get_window_size(SDL_Window *window, int *w, int *h) { SDL_GetWindowSize(window, w, h); }
void rt_ios_set_window_size(SDL_Window *window, int w, int h) { SDL_SetWindowSize(window, w, h); }
int rt_ios_set_window_display_mode(SDL_Window *window, const SDL_DisplayMode *mode) { return SDL_SetWindowDisplayMode(window, mode); }
int rt_ios_get_window_display_mode(SDL_Window *window, SDL_DisplayMode *mode) { return SDL_GetWindowDisplayMode(window, mode); }
int rt_ios_get_current_display_mode(int display, SDL_DisplayMode *mode) { return SDL_GetCurrentDisplayMode(display, mode); }
int rt_ios_get_desktop_display_mode(int display, SDL_DisplayMode *mode) { return SDL_GetDesktopDisplayMode(display, mode); }
int rt_ios_get_display_bounds(int display, SDL_Rect *rect) { return SDL_GetDisplayBounds(display, rect); }
Uint32 rt_ios_get_mouse_state(int *x, int *y) { return SDL_GetMouseState(x, y); }
void rt_ios_warp_mouse_in_window(SDL_Window *window, int x, int y) { SDL_WarpMouseInWindow(window, x, y); }

int rt_ios_poll_event(SDL_Event *event) {
    rt_ios_pause_while_inactive();
    rt_android_display_poll();
    rt_ios_game_state_poll();   // menus/chargement ou partie (game_state.c)
    return SDL_PollEvent(event);
}
