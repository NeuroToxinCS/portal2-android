// Android: Direct3D 9 through DXVK (libdxvk_d3d9.so, Vulkan) behind the
// Direct3D 9 bridge (runtime/d3d9.c, docs/d3d9-bridge.md). Built only with
// RT_DXVK (tools/build_android.py finds the DXVK bundle); the bridge then
// takes this file's d3d9metal_* as its statically linked library.
//
// Vulkan driver, chosen by P2_VK_DRIVER (env.txt):
//   unset / default / turnip : the Turnip bundled in the APK
//                              (libvulkan_freedreno.so in nativeLibraryDir)
//   system                   : the phone's own driver (libvulkan.so)
//   <name>                   : <data>/drivers/<name>.zip, an adrenotools
//                              driver package (meta.json + the .so), as put
//                              in /sdcard/Portal2/drivers/ (moved in at launch)
// Custom drivers load through libadrenotools (its hook libraries sit in
// nativeLibraryDir). DXVK 3.2 needs Vulkan 1.3: a driver below that (the
// stock Adreno 730 driver is 1.1) is refused; a custom driver that fails
// falls back to the system one, and if none fits, d3d9metal_init fails and
// the game stays on OpenGL ES (src/main.c does not add -vulkan).
#ifdef RT_DXVK
#include "d3d9/d3d9metal.h"
#include "power_ios.h"
#include <SDL.h>
#include <SDL_system.h>
#include <adrenotools/driver.h>
#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#include <zlib.h>

static void *dxvk;
static int32_t (*dxvk_create_ex)(unsigned, void **);
static void *(*dxvk_create)(unsigned);
static char native_dir[PATH_MAX];

// nativeLibraryDir: the folder libmain.so was loaded from.
static int find_native_dir(void) {
    Dl_info info;
    if (!dladdr((void *)find_native_dir, &info) || !info.dli_fname) return 0;
    snprintf(native_dir, sizeof(native_dir), "%s", info.dli_fname);
    char *slash = strrchr(native_dir, '/');
    if (!slash) return 0;
    *slash = 0;
    return 1;
}

static int mkdirs(const char *path) {
    char buf[PATH_MAX];
    snprintf(buf, sizeof(buf), "%s", path);
    for (char *p = buf + 1; *p; ++p)
        if (*p == '/') { *p = 0; mkdir(buf, 0755); *p = '/'; }
    return mkdir(buf, 0755) == 0 || errno == EEXIST;
}

// ------------------------------------------------------------ zip reading
// Minimal reader for adrenotools packages: central directory, stored or
// deflated entries, no zip64. Extracts every file at the top level of dir.
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static int unzip_to(const char *zip_path, const char *dir) {
    FILE *f = fopen(zip_path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    uint8_t *zip = size > 22 && size < (256L << 20) ? malloc((size_t)size) : NULL;
    int ok = zip && fseek(f, 0, SEEK_SET) == 0 && fread(zip, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    if (!ok) { free(zip); return 0; }
    long eocd = size - 22;
    while (eocd >= 0 && le32(zip + eocd) != 0x06054b50) --eocd;
    if (eocd < 0) { free(zip); return 0; }
    uint32_t count = le16(zip + eocd + 10), cd = le32(zip + eocd + 16), files = 0;
    for (uint32_t i = 0; i < count && cd + 46 <= (uint32_t)size && le32(zip + cd) == 0x02014b50; ++i) {
        uint16_t method = le16(zip + cd + 10), name_len = le16(zip + cd + 28), extra = le16(zip + cd + 30), comment = le16(zip + cd + 32);
        uint32_t csize = le32(zip + cd + 20), usize = le32(zip + cd + 24), local = le32(zip + cd + 42);
        char name[256];
        snprintf(name, sizeof(name), "%.*s", name_len, (const char *)zip + cd + 46);
        cd += 46u + name_len + extra + comment;
        const char *base = strrchr(name, '/') ? strrchr(name, '/') + 1 : name;
        if (!*base || local + 30 > (uint32_t)size) continue;   // folder entry
        uint32_t data = local + 30 + le16(zip + local + 26) + le16(zip + local + 28);
        if ((uint64_t)data + csize > (uint64_t)size || usize > (128u << 20)) continue;
        uint8_t *out = malloc(usize ? usize : 1);
        if (!out) continue;
        int good = 0;
        if (method == 0 && csize == usize) { memcpy(out, zip + data, usize); good = 1; }
        else if (method == 8) {
            z_stream z = {0};
            if (inflateInit2(&z, -15) == Z_OK) {
                z.next_in = zip + data; z.avail_in = csize; z.next_out = out; z.avail_out = usize;
                good = inflate(&z, Z_FINISH) == Z_STREAM_END && z.total_out == usize;
                inflateEnd(&z);
            }
        }
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", dir, base);
        FILE *o = good ? fopen(path, "wb") : NULL;
        if (o) { good = fwrite(out, 1, usize, o) == usize; fclose(o); chmod(path, 0755); files += good; }
        free(out);
    }
    free(zip);
    return files > 0;
}

// "libraryName": "..." from meta.json (adrenotools package format).
static int meta_library(const char *dir, char *name, size_t size) {
    char path[PATH_MAX], text[4096];
    snprintf(path, sizeof(path), "%s/meta.json", dir);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = 0;
    char *key = strstr(text, "\"libraryName\"");
    char *open = key ? strchr(key + 13, '"') : NULL;
    char *close = open ? strchr(open + 1, '"') : NULL;
    if (!close || (size_t)(close - open - 1) >= size) return 0;
    snprintf(name, size, "%.*s", (int)(close - open - 1), open + 1);
    return !strchr(name, '/');
}

// Unpacks <data>/drivers/<name>.zip into internal storage (dlopen refuses
// shared storage) once per zip size and date; dir/lib receive the result.
static int prepare_custom(const char *name, char *dir, size_t dir_size, char *lib, size_t lib_size) {
    const char *data = SDL_AndroidGetExternalStoragePath(), *internal = SDL_AndroidGetInternalStoragePath();
    if (!data || !internal) return 0;
    char zip[PATH_MAX], stamp_path[PATH_MAX], stamp[64] = "", want[64];
    size_t len = strlen(name);
    snprintf(zip, sizeof(zip), "%s/drivers/%s%s", data, name, len > 4 && !strcasecmp(name + len - 4, ".zip") ? "" : ".zip");
    struct stat st;
    if (stat(zip, &st)) { fprintf(stderr, "vulkan: driver %s not found (%s)\n", name, zip); return 0; }
    snprintf(dir, dir_size, "%s/vkdrivers/%s", internal, name);
    snprintf(want, sizeof(want), "%lld %lld", (long long)st.st_size, (long long)st.st_mtime);
    snprintf(stamp_path, sizeof(stamp_path), "%s/.stamp", dir);
    FILE *f = fopen(stamp_path, "r");
    if (f) { if (!fgets(stamp, sizeof(stamp), f)) stamp[0] = 0; fclose(f); }
    if (strcmp(stamp, want)) {
        if (!mkdirs(dir) || !unzip_to(zip, dir)) { fprintf(stderr, "vulkan: cannot unpack %s into %s\n", zip, dir); return 0; }
        if ((f = fopen(stamp_path, "w"))) { fputs(want, f); fclose(f); }
        fprintf(stderr, "vulkan: unpacked %s\n", zip);
    }
    if (!meta_library(dir, lib, lib_size)) { fprintf(stderr, "vulkan: %s has no usable meta.json libraryName\n", zip); return 0; }
    return 1;
}

// ------------------------------------------------------------ driver check
// Opens the driver, checks for a Vulkan >= 1.3 GPU and logs what it offers.
static PFN_vkGetInstanceProcAddr open_driver(const char *label, const char *dir, const char *lib) {
    char dir_slash[PATH_MAX];
    void *handle;
    if (dir) {
        snprintf(dir_slash, sizeof(dir_slash), "%s/", dir);
        handle = adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, NULL, native_dir[0] ? native_dir : NULL,
                                            dir_slash, lib, NULL, NULL);
    } else handle = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!handle) { fprintf(stderr, "vulkan: %s: cannot open (%s)\n", label, dir ? "adrenotools" : dlerror()); return NULL; }
    PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)dlsym(handle, "vkGetInstanceProcAddr");
    PFN_vkCreateInstance create = gipa ? (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance") : NULL;
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "portal2", 1, "DXVK", 1, VK_API_VERSION_1_3};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, 0, NULL};
    VkInstance instance = VK_NULL_HANDLE;
    if (!create || create(&ici, NULL, &instance) != VK_SUCCESS) {
        fprintf(stderr, "vulkan: %s: vkCreateInstance failed\n", label);
        return NULL;
    }
    PFN_vkEnumeratePhysicalDevices enumerate = (PFN_vkEnumeratePhysicalDevices)gipa(instance, "vkEnumeratePhysicalDevices");
    PFN_vkGetPhysicalDeviceProperties properties = (PFN_vkGetPhysicalDeviceProperties)gipa(instance, "vkGetPhysicalDeviceProperties");
    PFN_vkGetPhysicalDeviceFeatures features = (PFN_vkGetPhysicalDeviceFeatures)gipa(instance, "vkGetPhysicalDeviceFeatures");
    PFN_vkDestroyInstance destroy = (PFN_vkDestroyInstance)gipa(instance, "vkDestroyInstance");
    VkPhysicalDevice devices[4];
    uint32_t count = 4, good = 0;
    if (enumerate && properties && features && enumerate(instance, &count, devices) >= 0) {
        for (uint32_t i = 0; i < count; ++i) {
            VkPhysicalDeviceProperties p;
            VkPhysicalDeviceFeatures f;
            properties(devices[i], &p);
            features(devices[i], &f);
            int fits = p.apiVersion >= VK_API_VERSION_1_3;
            good |= fits;
            fprintf(stderr, "vulkan: %s: %s, Vulkan %u.%u.%u, driver %#x, BC textures %s%s\n", label, p.deviceName,
                    VK_API_VERSION_MAJOR(p.apiVersion), VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion),
                    p.driverVersion, f.textureCompressionBC ? "yes" : "no", fits ? "" : " (DXVK needs Vulkan 1.3)");
        }
    }
    if (destroy) destroy(instance, NULL);
    return good ? gipa : NULL;
}

static PFN_vkGetInstanceProcAddr choose_driver(void) {
    const char *choice = getenv("P2_VK_DRIVER");
    if (!choice || !*choice) choice = "default";
    PFN_vkGetInstanceProcAddr gipa = NULL;
    if (!strcasecmp(choice, "system")) return open_driver("system driver", NULL, NULL);
    if (!strcasecmp(choice, "default") || !strcasecmp(choice, "turnip")) {
        char lib[PATH_MAX];
        snprintf(lib, sizeof(lib), "%s/libvulkan_freedreno.so", native_dir);
        if (native_dir[0] && access(lib, R_OK) == 0) gipa = open_driver("bundled Turnip", native_dir, "libvulkan_freedreno.so");
        else fprintf(stderr, "vulkan: no Turnip bundled in the APK\n");
    } else {
        char dir[PATH_MAX], lib[256];
        if (prepare_custom(choice, dir, sizeof(dir), lib, sizeof(lib))) {
            char label[300];
            snprintf(label, sizeof(label), "driver %s", choice);
            gipa = open_driver(label, dir, lib);
        }
    }
    if (!gipa) {
        fprintf(stderr, "vulkan: P2_VK_DRIVER=%s unusable, trying the system driver\n", choice);
        gipa = open_driver("system driver", NULL, NULL);
    }
    return gipa;
}

// ------------------------------------------------------------ upscaler
// DXVK enlarges a back buffer smaller than the screen (Options > Video) with
// GSR 1 unless told otherwise. P2_UPSCALER = gsr (default), bilinear, or split
// (bilinear left, GSR right); P2_UPSCALER_SHARPNESS = 1.0 to 2.0 (default 2).
static void (*set_upscaler)(uint32_t, float);

static void apply_upscaler(const char *name, const char *sharp) {
    uint32_t mode = 1;
    if (name && (!strcasecmp(name, "bilinear") || !strcasecmp(name, "off"))) mode = 0;
    else if (name && !strcasecmp(name, "split")) mode = 2;
    else if (name && *name && strcasecmp(name, "gsr")) fprintf(stderr, "upscaler: unknown P2_UPSCALER=%s, using gsr\n", name);
    float sharpness = sharp && *sharp ? strtof(sharp, NULL) : 2.0f;
    if (!(sharpness >= 1.0f && sharpness <= 2.0f)) sharpness = 2.0f;
    set_upscaler(mode, sharpness);
    fprintf(stderr, "upscaler: %s, sharpness %.2f\n", mode == 0 ? "bilinear" : mode == 1 ? "gsr" : "split", sharpness);
}

// Render scale: the game runs at the size of the screen (sharp HUD, menus and
// text), DXVK renders the scene at a fraction of it and enlarges it with GSR 1.
// The setting is in display_android.c (button in the menus, P2_RENDER_SCALE).
float rt_android_render_scale(int screen_w);
static void (*set_render_scale)(float);
static void (*get_back_buffer)(uint32_t *);
static int screen_size[2];

void rt_dxvk_set_render_scale(float scale) { if (set_render_scale) set_render_scale(scale); }
int rt_dxvk_sizes(int back[2], int screen[2]) {
    uint32_t size[2] = {0, 0};
    if (!get_back_buffer || !set_render_scale || !screen_size[0]) return 0;
    get_back_buffer(size);
    back[0] = (int)size[0]; back[1] = (int)size[1];
    screen[0] = screen_size[0]; screen[1] = screen_size[1];
    return back[0] > 0;
}

// P2_HUD = scaled (default, upscaled with the scene) or native: drawn at the
// size of the screen, but laid out for the smaller back buffer (softer text).
// Always native with P2_RENDER_SCALE, where the layout has the full size.
static void (*set_native_hud)(uint32_t);

static void apply_native_hud(const char *name) {
    if (!set_native_hud) return;
    uint32_t native = name && !strcasecmp(name, "native");
    set_native_hud(native);
    fprintf(stderr, "hud: %s\n", native ? "native resolution" : "upscaled with the scene");
}

// Comparison aid: P2_UPSCALER_LIVE=<file> holding "<mode> [sharpness] [hud]",
// read again whenever its content changes, while the game runs.
static void *watch_upscaler(void *path) {
    char last[64] = "";
    for (;; sleep(1)) {
        char line[64] = "", name[32] = "", sharp[16] = "", hud[16] = "";
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (!fgets(line, sizeof(line), f)) line[0] = 0;
        fclose(f);
        if (!line[0] || !strcmp(line, last)) continue;
        strcpy(last, line);
        int words = sscanf(line, "%31s %15s %15s", name, sharp, hud);
        if (words >= 1) apply_upscaler(name, sharp);
        if (words >= 3) apply_native_hud(hud);
    }
    return NULL;
}

static void init_upscaler(void *lib) {
    set_upscaler = (void (*)(uint32_t, float))dlsym(lib, "dxvk_android_set_upscaler");
    if (!set_upscaler) { fprintf(stderr, "upscaler: this libdxvk_d3d9.so has none\n"); return; }
    apply_upscaler(getenv("P2_UPSCALER"), getenv("P2_UPSCALER_SHARPNESS"));
    set_native_hud = (void (*)(uint32_t))dlsym(lib, "dxvk_android_set_native_hud");
    apply_native_hud(getenv("P2_HUD"));
    set_render_scale = (void (*)(float))dlsym(lib, "dxvk_android_set_render_scale");
    get_back_buffer = (void (*)(uint32_t *))dlsym(lib, "dxvk_android_get_back_buffer");
    float scale = rt_android_render_scale(screen_size[0]);
    rt_dxvk_set_render_scale(scale);
    if (scale < 1.0f) fprintf(stderr, "render scale: %.2f\n", scale);
    const char *live = getenv("P2_UPSCALER_LIVE");
    pthread_t thread;
    if (live && *live && !pthread_create(&thread, NULL, watch_upscaler, (void *)live)) pthread_detach(thread);
}

// ------------------------------------------------------------ bridge entry points
int d3d9metal_init(const D3D9MetalHost *host) {
    if (!host) return D3D9METAL_E_NULL;
    if (dxvk) return D3D9METAL_E_ALREADY;
    find_native_dir();
    PFN_vkGetInstanceProcAddr gipa = choose_driver();
    if (!gipa) { fprintf(stderr, "vulkan: no Vulkan 1.3 driver, DXVK unavailable\n"); return D3D9METAL_E_INVALID; }
    void *lib = dlopen("libdxvk_d3d9.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fprintf(stderr, "dxvk: dlopen libdxvk_d3d9.so: %s\n", dlerror()); return D3D9METAL_E_INVALID; }
    void (*set_loader)(PFN_vkGetInstanceProcAddr) = (void (*)(PFN_vkGetInstanceProcAddr))dlsym(lib, "dxvk_android_set_vk_loader");
    dxvk_create = (void *(*)(unsigned))dlsym(lib, "Direct3DCreate9");
    dxvk_create_ex = (int32_t (*)(unsigned, void **))dlsym(lib, "Direct3DCreate9Ex");
    if (!set_loader || !dxvk_create) {
        fprintf(stderr, "dxvk: libdxvk_d3d9.so lacks dxvk_android_set_vk_loader/Direct3DCreate9 (unpatched build?)\n");
        return D3D9METAL_E_INVALID;
    }
    set_loader(gipa);
    // Display modes as the game sees them through the SDL bridge (landscape,
    // game pixels), the list the Metal library gets: SDL's raw list on Android
    // lacks the landscape screen size, and the game then falls back to 640x480.
    void (*set_modes)(const uint32_t *, uint32_t) = (void (*)(const uint32_t *, uint32_t))dlsym(lib, "dxvk_android_set_modes");
    if (set_modes && host->size > offsetof(D3D9MetalHost, mode_count) && host->modes && host->mode_count) {
        // Plus lower resolutions at the screen's aspect (3/4, 2/3, 3/5, 1/2), for
        // Options > Video: DXVK upscales the back buffer to the full surface.
        enum { MAX_MODES = 64 };
        uint32_t list[MAX_MODES][3], count = 0;
        for (uint32_t i = 0; i < host->mode_count && count < MAX_MODES; ++i, ++count) {
            list[count][0] = host->modes[i].width; list[count][1] = host->modes[i].height; list[count][2] = host->modes[i].refresh_hz;
        }
        static const uint32_t num[] = {3, 2, 3, 1}, den[] = {4, 3, 5, 2};
        for (unsigned k = 0; k < 4 && count < MAX_MODES; ++k) {
            uint32_t w = host->modes[0].width * num[k] / den[k] & ~1u, h = host->modes[0].height * num[k] / den[k] & ~1u, dup = 0;
            for (uint32_t j = 0; j < count; ++j) dup |= list[j][0] == w && list[j][1] == h;
            if (!dup && w >= 640 && h >= 480) { list[count][0] = w; list[count][1] = h; list[count++][2] = host->modes[0].refresh_hz; }
        }
        set_modes(&list[0][0], count);
        screen_size[0] = (int)host->modes[0].width; screen_size[1] = (int)host->modes[0].height;
        fprintf(stderr, "dxvk: %u display modes:", count);
        for (uint32_t i = 0; i < count; ++i) fprintf(stderr, " %ux%u", list[i][0], list[i][1]);
        fputc('\n', stderr);
    }
    setenv("DXVK_WSI_DRIVER", "SDL2", 0);
    // Source keys vendor paths (shadow depth textures, issue #20) on the PCI id:
    // report NVIDIA as on Metal, unless the user's DXVK_CONFIG says otherwise.
    // P2_IOS_MAX_FPS (60 unless set): without it a 120 Hz screen runs the game at up to 120.
    char config[512], limit[48] = "";
    const char *given = getenv("DXVK_CONFIG");
    if (!given || !strstr(given, "maxFrameRate")) snprintf(limit, sizeof(limit), "; dxvk.maxFrameRate = %d", rt_ios_max_fps());
    snprintf(config, sizeof(config), "d3d9.customVendorId = %04x%s%s%s", host->vendor_id, limit, given && *given ? "; " : "",
             given ? given : "");
    setenv("DXVK_CONFIG", config, 1);
    init_upscaler(lib);
    dxvk = lib;
    fprintf(stderr, "dxvk: libdxvk_d3d9.so ready (DXVK_CONFIG: %s)\n", config);
    return D3D9METAL_OK;
}

void *d3d9metal_Direct3DCreate9(unsigned sdk_version) { return dxvk_create ? dxvk_create(sdk_version) : NULL; }

int32_t Direct3DCreate9Ex(unsigned sdk_version, void **out) {
    if (!dxvk_create_ex) { if (out) *out = NULL; return (int32_t)0x8876086a; }   // D3DERR_NOTAVAILABLE
    return dxvk_create_ex(sdk_version, out);
}
#else
int rt_dxvk_sizes(int back[2], int screen[2]) { (void)back; (void)screen; return 0; }
void rt_dxvk_set_render_scale(float scale) { (void)scale; }
#endif
