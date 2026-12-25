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
static int write_commands(int w, int h) {
    char name[256], path[1024];
    const rt_ios_game *game = rt_ios_current_game();
    snprintf(name, sizeof(name), "%s/%s/cfg/" COMMANDS ".cfg", game->userdata, game->mod);
    data_path(path, sizeof(path), name);
    FILE *f = fopen(path, "w");
    if (!f) { fprintf(stderr, "sharp HUD: cannot write %s\n", path); return 0; }
    if (w) fprintf(f, "mat_setvideomode %d %d 0\nmat_savechanges\n", w, h);
    fclose(f);
    return 1;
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

// Game thread, guest lock held, from SDL_PollEvent (sdl_android.c).
void rt_android_display_poll(void) {
    static uint64_t next;
    uint64_t now = SDL_GetTicks64();
    if (now < next) return;
    next = now + 100;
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
// From android/main_android.c, before the engine starts.
void rt_android_display_init(void) {
    write_commands(0, 0);   // the file exists before the engine looks at the folder
    JNIEnv *env = SDL_AndroidGetJNIEnv();
    jobject activity = SDL_AndroidGetActivity();
    if (!env || !activity) return;
    static const JNINativeMethod methods[] = {{"sharpHud", "(Z)Ljava/lang/String;", (void *)sharp_hud}};
    jclass type = (*env)->GetObjectClass(env, activity);
    if (!type || (*env)->RegisterNatives(env, type, methods, 1)) {
        (*env)->ExceptionClear(env);
        fprintf(stderr, "sharp HUD: no button (RegisterNatives failed)\n");
    }
    if (type) (*env)->DeleteLocalRef(env, type);
    (*env)->DeleteLocalRef(env, activity);
}
