// Sharp HUD switch, in the game's menus (button of P2Activity, tools/android_apk.py).
//
// On: the game runs at the size of the screen and DXVK renders the scene at the
// size chosen in Options > Video (render scale, dxvk_android.c), so the HUD, menus
// and text have full resolution. Off: the game runs at the chosen size and the
// whole picture is enlarged.
//
// Switching live is a video mode change of the engine: the new scale applies when
// the back buffer is created again. The commands go through `exec`, which queues
// them for the engine's next frame instead of changing the mode in SDL_PollEvent.
//
// State: sharp_hud.txt in the data folder ("on 1480 924"). P2_RENDER_SCALE sets it
// for one launch.
#include <SDL.h>
#include <jni.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "game_ios.h"

int rt_dxvk_sizes(int back[2], int screen[2]);   // dxvk_android.c, 0 without DXVK
void rt_dxvk_set_render_scale(float scale);
int rt_ios_game_ui_visible(void);                // runtime/ios/game_state.c
void rt_ios_run_command(const char *line);

#define COMMANDS "p2_sharp_hud"
#define FPS_COMMANDS "p2_fps_limit"
static int loaded, on, scene_w, scene_h;         // scene 0: size of the screen
static int target_w, target_h, failures;         // mode change under way
static uint64_t target_time;
static atomic_int wanted, available, shown_on, shown_w, shown_h;

static void data_path(char *path, size_t size, const char *name) {
    const char *data = getenv("HOME");           // set by android/main_android.c
    snprintf(path, size, "%s/%s", data ? data : ".", name);
}
static void save(void) {
    char path[1024];
    data_path(path, sizeof(path), "sharp_hud.txt");
    FILE *f = fopen(path, "w");
    if (!f) { fprintf(stderr, "sharp HUD: cannot write %s\n", path); return; }
    fprintf(f, "%s %d %d\n", on ? "on" : "off", scene_w, scene_h);
    fclose(f);
}
// Settings and mode changes go through a cfg file and `exec`: rt_ios_run_command runs commands only.
static int write_cfg(const char *cfg, const char *text) {
    char name[256], path[1024];
    const rt_ios_game *game = rt_ios_current_game();
    snprintf(name, sizeof(name), "%s/%s/cfg/%s.cfg", game->userdata, game->mod, cfg);
    data_path(path, sizeof(path), name);
    FILE *f = fopen(path, "w");
    if (!f) { fprintf(stderr, "display: cannot write %s\n", path); return 0; }
    fputs(text, f);
    fclose(f);
    return 1;
}
static int write_commands(int w, int h) {
    char text[96] = "";
    if (w) snprintf(text, sizeof(text), "mat_setvideomode %d %d 0\nmat_savechanges\n", w, h);
    return write_cfg(COMMANDS, text);
}
// Smaller than the screen, same shape (within 1%).
static int scaled_size(int w, int h, const int screen[2]) {
    long long skew = (long long)w * screen[1] - (long long)h * screen[0];
    if (skew < 0) skew = -skew;
    return w > 0 && h > 0 && w < screen[0] && w * 4 >= screen[0] && skew * 100 <= (long long)w * screen[1];
}

// Scale of the scene for a game that starts now; 1: no render scale.
float rt_android_render_scale(int screen_w) {
    if (!loaded) {
        loaded = 1;
        char path[1024], word[8] = "";
        data_path(path, sizeof(path), "sharp_hud.txt");
        FILE *f = fopen(path, "r");
        if (f) {
            if (fscanf(f, "%7s %d %d", word, &scene_w, &scene_h) == 3) on = !strcmp(word, "on");
            else scene_w = scene_h = 0;
            fclose(f);
        }
        const char *value = getenv("P2_RENDER_SCALE");
        float scale = value ? strtof(value, NULL) : 0;
        if (scale >= 0.25f && scale < 1.0f) { on = 1; scene_w = -(int)(scale * 10000); scene_h = 0; }
    }
    if (!on || !scene_w || screen_w <= 0) return 1.0f;
    float scale = scene_w < 0 ? (float)-scene_w / 10000 : (float)scene_w / (float)screen_w;
    return scale >= 0.25f && scale < 1.0f ? scale : 1.0f;
}

static void change_mode(int w, int h) {
    if (!write_commands(w, h)) return;
    target_w = w; target_h = h; target_time = SDL_GetTicks64();
    fprintf(stderr, "sharp HUD: %s, scene %dx%d, game %dx%d\n", on ? "on" : "off", scene_w, scene_h, w, h);
    rt_ios_run_command("exec " COMMANDS);
}

// ---------------------------------------------------------- frame rate limit
// The game's own fps_max, 60 unless changed: a 120 Hz screen would otherwise run the
// game at up to 120. The second button goes through 30, 40, 60, the rate of the
// screen when higher, and Off (fps_max 0: vsync still holds it at that rate); the choice is kept in fps_limit.txt. fps_max in the console works as usual,
// until the next start. P2_IOS_MAX_FPS sets the limit for one launch.
static atomic_int fps_limit = -1, fps_wanted, fps_ready;   // -1: not read yet, 0: off

static int screen_rate(void) {
    SDL_DisplayMode mode;
    return !SDL_GetCurrentDisplayMode(0, &mode) && mode.refresh_rate > 60 ? mode.refresh_rate : 60;
}
int rt_android_fps_limit(void) {
    int fps = atomic_load(&fps_limit);
    if (fps >= 0) return fps;
    fps = 60;
    char path[1024];
    const char *value = getenv("P2_IOS_MAX_FPS");
    if (value) fps = atoi(value);
    data_path(path, sizeof(path), "fps_limit.txt");
    FILE *f = value ? NULL : fopen(path, "r");
    if (f) {
        if (fscanf(f, "%d", &fps) != 1) fps = 60;
        fclose(f);
    }
    if (fps && (fps < 20 || fps > 500)) fps = 60;
    atomic_store(&fps_limit, fps);
    return fps;
}
static void fps_poll(void) {
    atomic_store(&fps_ready, 1);
    if (!atomic_exchange(&fps_wanted, 0)) return;
    int now = rt_android_fps_limit(), top = screen_rate();
    const int steps[] = {30, 40, 60, top};
    int next = now ? 0 : steps[0];   // Off after the last step, then the first again
    for (unsigned i = 0; i < sizeof(steps) / sizeof(*steps); ++i)
        if (now && steps[i] > now) { next = steps[i]; break; }
    atomic_store(&fps_limit, next);
    char path[1024], line[32];
    data_path(path, sizeof(path), "fps_limit.txt");
    FILE *f = fopen(path, "w");
    if (f) { fprintf(f, "%d\n", next); fclose(f); }
    snprintf(line, sizeof(line), "fps_max %d\n", next);
    fprintf(stderr, "frame rate limit: %d\n", next);
    if (write_cfg(FPS_COMMANDS, line)) rt_ios_run_command("exec " FPS_COMMANDS);
}

// Game thread, guest lock held, from SDL_PollEvent (sdl_android.c).
void rt_android_display_poll(void) {
    static uint64_t next;
    uint64_t now = SDL_GetTicks64();
    if (now < next) return;
    next = now + 100;
    fps_poll();
    int back[2], screen[2];
    if (!rt_dxvk_sizes(back, screen)) return;

    if (scene_w < 0) {   // P2_RENDER_SCALE
        scene_h = (int)((long long)screen[1] * -scene_w / 10000) & ~1;
        scene_w = (int)((long long)screen[0] * -scene_w / 10000) & ~1;
    }
    if (target_w) {
        if (back[0] == target_w && back[1] == target_h) failures = 0;
        else if (now - target_time < 5000) return;
        else {
            fprintf(stderr, "sharp HUD: the game stayed at %dx%d instead of %dx%d\n", back[0], back[1], target_w, target_h);
            ++failures;
        }
        target_w = 0;
    }

    int smaller = scaled_size(back[0], back[1], screen);
    if (atomic_exchange(&wanted, 0)) {
        failures = 0;
        if (on) {
            on = 0;
            rt_dxvk_set_render_scale(1.0f);
            if (scaled_size(scene_w, scene_h, screen)) change_mode(scene_w, scene_h);
        } else {
            on = 1;
            if (!smaller) scene_w = scene_h = 0;   // already at the size of the screen
        }
        save();
    }
    // Just switched on, or another size chosen in Options > Video: it becomes the
    // size of the scene, and the game goes back to the size of the screen.
    if (on && smaller && !target_w && failures < 2) {
        scene_w = back[0]; scene_h = back[1];
        rt_dxvk_set_render_scale((float)scene_w / (float)screen[0]);
        save();
        change_mode(screen[0], screen[1]);
    }
    int scaled = scaled_size(scene_w, scene_h, screen);
    atomic_store(&shown_w, on && scaled ? scene_w : back[0]);
    atomic_store(&shown_h, on && scaled ? scene_h : back[1]);
    atomic_store(&shown_on, on);
    atomic_store(&available, 1);
}

// Text of the button, or null while it should be hidden. UI thread.
static jstring JNICALL sharp_hud(JNIEnv *env, jobject activity, jboolean toggle) {
    (void)activity;
    if (!atomic_load(&available)) return NULL;
    if (toggle) atomic_store(&wanted, 1);
    if (!rt_ios_game_ui_visible()) return NULL;
    char text[96];
    snprintf(text, sizeof(text), "Sharp HUD: %s\nScene: %d x %d", atomic_load(&shown_on) ? "On" : "Off",
             atomic_load(&shown_w), atomic_load(&shown_h));
    return (*env)->NewStringUTF(env, text);
}
static jstring JNICALL fps_button(JNIEnv *env, jobject activity, jboolean toggle) {
    (void)activity;
    if (!atomic_load(&fps_ready)) return NULL;
    if (toggle) atomic_store(&fps_wanted, 1);
    if (!rt_ios_game_ui_visible()) return NULL;
    char text[48];
    int fps = atomic_load(&fps_limit);
    if (fps) snprintf(text, sizeof(text), "FPS limit: %d", fps);
    else snprintf(text, sizeof(text), "FPS limit: Off");
    return (*env)->NewStringUTF(env, text);
}
// From android/main_android.c, before the engine starts.
void rt_android_display_init(void) {
    write_commands(0, 0);   // the files exist before the engine looks at the folder
    write_cfg(FPS_COMMANDS, "");
    JNIEnv *env = SDL_AndroidGetJNIEnv();
    jobject activity = SDL_AndroidGetActivity();
    if (!env || !activity) return;
    static const JNINativeMethod methods[] = {{"sharpHud", "(Z)Ljava/lang/String;", (void *)sharp_hud},
                                              {"fpsLimit", "(Z)Ljava/lang/String;", (void *)fps_button}};
    jclass type = (*env)->GetObjectClass(env, activity);
    if (!type || (*env)->RegisterNatives(env, type, methods, 2)) {
        (*env)->ExceptionClear(env);
        fprintf(stderr, "sharp HUD: no button (RegisterNatives failed)\n");
    }
    if (type) (*env)->DeleteLocalRef(env, type);
    (*env)->DeleteLocalRef(env, activity);
}
