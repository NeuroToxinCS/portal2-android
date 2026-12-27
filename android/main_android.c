// Point d'entrée Android : SDLActivity (SDL2) charge libmain.so et appelle SDL_main
// sur un thread natif dédié. Ce fichier prépare l'environnement puis appelle le main
// du runtime (src/main.c, compilé avec -Dmain=p2_main). C'est l'équivalent de
// ios/main_ios.c.
//
// Dossier de données = Android/data/<paquet>/files (SDL_AndroidGetExternalStoragePath) ;
// ce qui est copié dans /sdcard/Portal2 y est déplacé au lancement (import_tree, plus bas).
// P2_DATA force un dossier.
// avec les mêmes sous-dossiers que sur iOS : prep, linux, game (et <jeu>-userdata,
// créé). Copiez-les avec tools/android_data.py. Fichiers optionnels du même dossier :
//   env.txt      lignes VARIABLE=valeur (P2_RENDERER=opengl, P2_IOS_MAX_FPS=30, ...)
//   launch.args  un argument du jeu par ligne (# pour commenter), ajoutés après « -- »
// Journal : game.log dans ce dossier (stderr n'est pas visible sur Android).
#include <SDL_main.h>
#include <SDL.h>
#include <android/log.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <jni.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include "game_ios.h"
#include "settings.h"

extern pthread_t rt_android_main_thread;   // runtime/android/sdl_android.c (via compat.h)
extern char rt_android_exe[PATH_MAX];      // idem (via mach-o/dyld.h)
int p2_main(int argc, char **argv);

#define TAG "p2"
static char *arguments[256];
static int count;
// Values of the -w/-h added below (screen size), or NULL if launch.args gave its own.
static char *auto_width, *auto_height;
static void push(const char *value) { if (count < 255) arguments[count++] = strdup(value); }

static void read_lines(const char *text, void (*each)(const char *line)) {
    char *copy = strdup(text), *save = NULL;
    for (char *line = strtok_r(copy, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save))
        if (line[0] && line[0] != '#') each(line);
    free(copy);
}
static void set_variable(const char *line) {
    const char *equals = strchr(line, '=');
    if (!equals || equals == line) return;
    char name[128];
    size_t n = (size_t)(equals - line);
    if (n >= sizeof(name)) return;
    memcpy(name, line, n); name[n] = 0;
    setenv(name, equals + 1, 1);
}
// Why a file could not be read, or "" (printed once the log is open): the files adb pushes belong to the
// `shell` user and the app is denied them unless they were made readable (tools/android_data.py does).
static char *read_file_note(const char *path, char *note, size_t size);
static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
    char *text = malloc((size_t)size + 1);
    if (!text) { fclose(f); return NULL; }
    size_t got = fread(text, 1, (size_t)size, f); text[got] = 0;
    fclose(f);
    return text;
}

static char *read_file_note(const char *path, char *note, size_t size) {
    char *text = read_file(path);
    if (text) snprintf(note, size, "%s: read (%zu bytes)", path, strlen(text));
    else if (access(path, F_OK) == 0) snprintf(note, size, "%s: EXISTS BUT CANNOT BE READ (%s): run tools/android_data.py perms", path, strerror(errno));
    else snprintf(note, size, "%s: absent", path);
    return text;
}

// Import : le jeu lit ses données dans Android/data/<paquet>/files (accès direct, sans le
// FUSE de MediaProvider : depuis /sdcard/Portal2 directement, vaudio_miles finit en SIGBUS).
// Les fichiers copiés dans /sdcard/Portal2 (gestionnaire de fichiers, câble USB) y sont donc
// déplacés à chaque lancement : renommage, ou copie puis suppression (autre système de
// fichiers). Un fichier déjà présent est remplacé. Un fichier copié à moitié (.p2part) est
// repris au lancement suivant.
#define IMPORT_DIR "/storage/emulated/0/Portal2"
static long long imported_files, imported_bytes;
static int move_file(const char *from, const char *to) {
    if (!rename(from, to)) return 0;
    int in = open(from, O_RDONLY);
    if (in < 0) return -1;
    char part[PATH_MAX];
    snprintf(part, sizeof(part), "%s.p2part", to);
    int out = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (out < 0) { close(in); return -1; }
    static char buffer[1 << 20];
    ssize_t got; int failed = 0;
    while ((got = read(in, buffer, sizeof(buffer))) > 0)
        if (write(out, buffer, (size_t)got) != got) { failed = 1; break; }
    if (got < 0) failed = 1;
    struct stat st; if (!failed && !fstat(in, &st)) imported_bytes += st.st_size;
    close(in);
    if (close(out) || failed || rename(part, to)) { unlink(part); return -1; }
    unlink(from);
    return 0;
}
static void import_tree(const char *from, const char *to) {
    DIR *dir = opendir(from);
    if (!dir) return;
    mkdir(to, 0777);
    struct dirent *e;
    while ((e = readdir(dir))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char a[PATH_MAX], b[PATH_MAX];
        snprintf(a, sizeof(a), "%s/%s", from, e->d_name);
        snprintf(b, sizeof(b), "%s/%s", to, e->d_name);
        struct stat st;
        if (stat(a, &st)) continue;
        if (S_ISDIR(st.st_mode)) { import_tree(a, b); rmdir(a); continue; }
        if (!S_ISREG(st.st_mode)) continue;
        if (move_file(a, b)) __android_log_print(ANDROID_LOG_ERROR, TAG, "import : échec %s (%s)", a, strerror(errno));
        else if (++imported_files % 100 == 0) __android_log_print(ANDROID_LOG_INFO, TAG, "import : %lld fichiers, %lld Mo", imported_files, imported_bytes >> 20);
    }
    closedir(dir);
}

// Called by src/main.c once Direct3D 9 (DXVK) is the renderer: start at the
// resolution saved by Options > Video if it is a scaled-down screen size, which
// DXVK then upscales. OpenGL keeps the screen size (it would draw in a corner).
void rt_android_use_saved_size(void) {
    if (!auto_width || !auto_height) return;
    float rt_android_render_scale(int screen_w);   // runtime/android/display_android.c
    if (rt_android_render_scale(atoi(auto_width)) < 1.0f) return;   // sharp HUD: DXVK scales the scene instead
    const char *user = NULL;
    for (int i = 1; i + 1 < count; ++i) if (!strcmp(arguments[i], "--user-dir")) user = arguments[i + 1];
    char path[PATH_MAX], line[256];
    snprintf(path, sizeof(path), "%s/update/cfg/video.txt", user ? user : "");
    FILE *f = user ? fopen(path, "r") : NULL;
    if (!f) return;
    int w = 0, h = 0, screen_w = atoi(auto_width), screen_h = atoi(auto_height);
    while (fgets(line, sizeof(line), f)) {
        sscanf(line, " \"setting.defaultres\" \"%d\"", &w);
        sscanf(line, " \"setting.defaultresheight\" \"%d\"", &h);
    }
    fclose(f);
    // Same shape as the screen (within 1%), smaller, at least a third of it: anything
    // else (video.txt copied from a PC, another device) is ignored.
    long long skew = (long long)w * screen_h - (long long)h * screen_w;
    if (skew < 0) skew = -skew;
    if (w >= screen_w || w * 3 < screen_w || h <= 0 || skew * 100 > (long long)w * screen_h) return;
    snprintf(auto_width, strlen(auto_width) + 1, "%d", w);
    snprintf(auto_height, strlen(auto_height) + 1, "%d", h);
    fprintf(stderr, "[android] saved resolution %dx%d, upscaled to %dx%d\n", w, h, screen_w, screen_h);
}

int main(int argc, char **argv) {
    rt_android_main_thread = pthread_self();   // « thread du jeu » pour pthread_main_np (compat.h)
    Dl_info info;
    if (dladdr((void *)p2_main, &info) && info.dli_fname) snprintf(rt_android_exe, sizeof(rt_android_exe), "%s", info.dli_fname);

    const char *root = getenv("P2_DATA");
    if (!root || !*root) {
        root = SDL_AndroidGetExternalStoragePath();
        // Dossier d'import : on attend la permission (écran ouvert par P2Activity) au plus
        // 60 s tant que /sdcard/Portal2 existe mais reste illisible, puis on déplace son contenu.
        for (int i = 0; i < 600 && access(IMPORT_DIR, F_OK) == 0 && access(IMPORT_DIR, R_OK | X_OK) != 0; ++i) usleep(100000);
        if (root && access(IMPORT_DIR, R_OK | X_OK) == 0) import_tree(IMPORT_DIR, root);
    }
    if (!root) root = SDL_AndroidGetInternalStoragePath();
    if (!root) { __android_log_print(ANDROID_LOG_ERROR, TAG, "pas de dossier de données"); return 2; }
    char data[PATH_MAX];
    snprintf(data, sizeof(data), "%s", root);
#ifdef RT_PGO_GENERATE
    // build_android.py --pgo-generate: runtime/profile.c writes this file every 20 s.
    extern void __llvm_profile_set_filename(const char *);
    static char profile_path[PATH_MAX];   // LLVM keeps the pointer
    snprintf(profile_path, sizeof(profile_path), "%s/pgo.profraw", root);
    __llvm_profile_set_filename(profile_path);
#endif
    setenv("HOME", data, 1);   // les chemins relatifs (P2_LOG_FILE) sont relatifs à ce dossier

    // env.txt d'abord : il peut régler P2_LOG_FILE, P2_GAME, P2_RENDERER...
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/env.txt", data);
    char env_note[PATH_MAX + 128], args_note[PATH_MAX + 128];
    char *env_text = read_file_note(path, env_note, sizeof(env_note));
    if (env_text) { read_lines(env_text, set_variable); free(env_text); }
    args_note[0] = 0;
    // One APK per game (tools/android_apk.py): the data folder holds the package name.
    setenv("P2_GAME", strstr(data, "/com.p2recomp.mel/") ? "mel" : "portal2", 0);
    setenv("P2_FONT_DIRS", "/system/fonts", 0);
    setenv("P2_LOG_FILE", "game.log", 0);

    const char *log = getenv("P2_LOG_FILE");
    char log_path[PATH_MAX];
    if (log && *log && *log != '/') { snprintf(log_path, sizeof(log_path), "%s/%s", data, log); log = log_path; }
    if (log && *log && freopen(log, "w", stderr)) {
        dup2(fileno(stderr), fileno(stdout));
        setvbuf(stderr, NULL, _IONBF, 0);
        setvbuf(stdout, NULL, _IONBF, 0);   // stdout shares the file: unbuffered too, or a crash loses the last lines
    }
    __android_log_print(ANDROID_LOG_INFO, TAG, "données : %s ; journal : %s ; libmain : %s", data, log ? log : "(aucun)", rt_android_exe);
    fprintf(stderr, "[android] données : %s\n[android] libmain : %s\n[android] %s\n", data, rt_android_exe, env_note);

    struct rlimit files;   // le moteur garde ouvertes ses 172 archives VPK
    if (!getrlimit(RLIMIT_NOFILE, &files)) {
        rlim_t wanted = files.rlim_max == RLIM_INFINITY || files.rlim_max > 10240 ? 10240 : files.rlim_max;
        if (files.rlim_cur < wanted) { files.rlim_cur = wanted; setrlimit(RLIMIT_NOFILE, &files); }
        getrlimit(RLIMIT_NOFILE, &files);
        fprintf(stderr, "[android] descripteurs de fichiers : %llu\n", (unsigned long long)files.rlim_cur);
    }
    const rt_ios_game *game = rt_ios_current_game();
    fprintf(stderr, "[android] jeu : %s (mod %s, %s)\n", game->name, game->mod, game->userdata);
    setenv("P2_BACKTAP", "0", 0);   // pas de capteur de tapes au dos
    // Stub Steam hors ligne (runtime/ios/steam_stub.c) : lié dans libmain.so, que le pont
    // runtime/steam.c retrouve par dlopen/dlsym de ce chemin.
    setenv("P2_STEAM_API_DYLIB", rt_android_exe, 0);
    setenv("SteamAppId", game->app_id, 0);
    setenv("SteamGameId", game->app_id, 0);

    push(argc > 0 ? argv[0] : game->name);
    if (argc > 1) for (int i = 1; i < argc; ++i) push(argv[i]);
    else {
        // launch.args du paquet (assets/, écrit par tools/android_apk.py), puis celui du dossier de données.
        size_t size = 0;
        char *packaged = SDL_LoadFile("launch.args", &size);
        if (packaged) { read_lines(packaged, push); SDL_free(packaged); }
        snprintf(path, sizeof(path), "%s/launch.args", data);
        char *local = read_file_note(path, args_note, sizeof(args_note));
        if (local) { read_lines(local, push); free(local); }
        fprintf(stderr, "[android] %s\n", args_note);
    }
    // Options du runtime absentes : dossiers de données (en tête : elles précèdent « -- »).
    mkdir(data, 0755);
    static const struct { const char *option, *folder; int create; } defaults[] = {
        {"--user-dir", NULL, 1}, {"--images", "prep", 0}, {"--game-dir", "game", 0}, {"--linux-root", "linux", 0}};
    for (size_t d = 0; d < sizeof(defaults) / sizeof(*defaults) && count + 2 < 256; ++d) {
        int present = 0;
        for (int i = 1; i < count; ++i) present |= !strcmp(arguments[i], defaults[d].option);
        struct stat st;
        snprintf(path, sizeof(path), "%s/%s", data, defaults[d].folder ? defaults[d].folder : game->userdata);
        if (present) continue;
        if (defaults[d].create) mkdir(path, 0755);
        else if (stat(path, &st) || !S_ISDIR(st.st_mode)) { fprintf(stderr, "[android] dossier absent : %s\n", path); continue; }
        memmove(arguments + 3, arguments + 1, (size_t)(count - 1) * sizeof(*arguments));
        arguments[1] = strdup(defaults[d].option); arguments[2] = strdup(path);
        count += 2;
    }
    // Résolution du jeu = celle de la surface (SDL Android est toujours plein écran) : sinon
    // video.txt (copié du Mac) la fixerait à autre chose et le jeu dessinerait dans un coin.
    if (count + 4 < 256) {
        int present = 0;
        for (int i = 1; i < count; ++i) present |= !strcmp(arguments[i], "-w") || !strcmp(arguments[i], "-width");
        int w = 0, h = 0;
        if (!present) rt_ios_render_size(&w, &h);
        if (w > 0 && h > 0) {
            char value[16];
            push("-w"); snprintf(value, sizeof(value), "%d", w); push(value); auto_width = arguments[count - 1];
            push("-h"); snprintf(value, sizeof(value), "%d", h); push(value); auto_height = arguments[count - 1];
            fprintf(stderr, "[android] résolution %dx%d\n", w, h);
        }
    }
    // Frame rate limit chosen with the menu button (runtime/android/display_android.c).
    int fps_given = 0;
    for (int i = 1; i < count; ++i) fps_given |= !strcmp(arguments[i], "+fps_max");
    if (!fps_given && count + 2 < 256) {
        int rt_android_fps_limit(void);
        char value[16];
        snprintf(value, sizeof(value), "%d", rt_android_fps_limit());
        push("+fps_max"); push(value);
    }
    arguments[count] = NULL;
    fprintf(stderr, "[android] %d arguments :", count);
    for (int i = 0; i < count; ++i) fprintf(stderr, " %s", arguments[i]);
    fputc('\n', stderr);
    void rt_android_display_init(void);
    rt_android_display_init();
    int result = p2_main(count, arguments);
    fprintf(stderr, "[android] p2_main a rendu %d\n", result);
    // The runtime cannot start twice in one process: close the activity, then end the
    // process (the system frees everything). Without the first, Android may start it again.
    JNIEnv *env = SDL_AndroidGetJNIEnv();
    jobject activity = env ? SDL_AndroidGetActivity() : NULL;
    if (activity) {
        jmethodID finish = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, activity), "finishAndRemoveTask", "()V");
        if (finish) (*env)->CallVoidMethod(env, activity, finish);
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
        usleep(300000);
    }
    _exit(result);
}
