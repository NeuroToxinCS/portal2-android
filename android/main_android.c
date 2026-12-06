// Point d'entrée Android : SDLActivity (SDL2) charge libmain.so et appelle SDL_main
// sur un thread natif dédié. Ce fichier prépare l'environnement puis appelle le main
// du runtime (src/main.c, compilé avec -Dmain=p2_main). C'est l'équivalent de
// ios/main_ios.c.
//
// Dossier de données = le dossier public /sdcard/Portal2 (copiable avec n'importe quel
// gestionnaire de fichiers ; permission « accès à tous les fichiers » demandée par
// P2Activity). Repli : Android/data/<paquet>/files (SDL_AndroidGetExternalStoragePath) s'il
// a un dossier game et pas le dossier public. P2_DATA force un dossier.
// avec les mêmes sous-dossiers que sur iOS : prep, linux, game (et <jeu>-userdata,
// créé). Copiez-les avec tools/android_data.py. Fichiers optionnels du même dossier :
//   env.txt      lignes VARIABLE=valeur (P2_RENDERER=opengl, P2_IOS_MAX_FPS=30, ...)
//   launch.args  un argument du jeu par ligne (# pour commenter), ajoutés après « -- »
// Journal : game.log dans ce dossier (stderr n'est pas visible sur Android).
#include <SDL_main.h>
#include <SDL.h>
#include <android/log.h>
#include <dlfcn.h>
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

int main(int argc, char **argv) {
    rt_android_main_thread = pthread_self();   // « thread du jeu » pour pthread_main_np (compat.h)
    Dl_info info;
    if (dladdr((void *)p2_main, &info) && info.dli_fname) snprintf(rt_android_exe, sizeof(rt_android_exe), "%s", info.dli_fname);

    const char *root = getenv("P2_DATA");
    if (!root || !*root) {
        #define public_dir "/storage/emulated/0/Portal2"
        const char *own = SDL_AndroidGetExternalStoragePath();
        char probe[PATH_MAX];
        snprintf(probe, sizeof(probe), "%s/game", own ? own : "");
        int own_has_game = own && access(probe, F_OK) == 0;
        // On attend la permission (écran des réglages ouvert par P2Activity) au plus 60 s,
        // tant que le dossier public existe mais reste illisible.
        for (int i = 0; i < 600 && !own_has_game && access(public_dir "/game", R_OK) != 0; ++i) usleep(100000);
        int use_public = access(public_dir "/game", R_OK) == 0 || !own_has_game;
        root = use_public ? public_dir : own;
        if (use_public) mkdir(public_dir, 0777);
        #undef public_dir
    }
    if (!root) root = SDL_AndroidGetInternalStoragePath();
    if (!root) { __android_log_print(ANDROID_LOG_ERROR, TAG, "pas de dossier de données"); return 2; }
    char data[PATH_MAX];
    snprintf(data, sizeof(data), "%s", root);
    setenv("HOME", data, 1);   // les chemins relatifs (P2_LOG_FILE) sont relatifs à ce dossier

    // env.txt d'abord : il peut régler P2_LOG_FILE, P2_GAME, P2_RENDERER...
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/env.txt", data);
    char env_note[PATH_MAX + 128], args_note[PATH_MAX + 128];
    char *env_text = read_file_note(path, env_note, sizeof(env_note));
    if (env_text) { read_lines(env_text, set_variable); free(env_text); }
    args_note[0] = 0;
    setenv("P2_GAME", "portal2", 0);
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
            push("-w"); snprintf(value, sizeof(value), "%d", w); push(value);
            push("-h"); snprintf(value, sizeof(value), "%d", h); push(value);
            fprintf(stderr, "[android] résolution %dx%d\n", w, h);
        }
    }
    arguments[count] = NULL;
    fprintf(stderr, "[android] %d arguments :", count);
    for (int i = 0; i < count; ++i) fprintf(stderr, " %s", arguments[i]);
    fputc('\n', stderr);
    int result = p2_main(count, arguments);
    fprintf(stderr, "[android] p2_main a rendu %d\n", result);
    return result;
}
