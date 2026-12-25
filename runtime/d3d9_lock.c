// Direct3D 9 bridge: Lock/Unlock of buffers, textures, surfaces and volumes
// (manual thunks, see tools/gen_d3d9.py `!manual`).
//
// The guest dereferences the pointer a Lock returns, so it must lie in guest
// memory. libd3d9metal allocates lockable memory with alloc_app and its
// pointers are passed through as they are. DXVK (Android) returns pointers
// into its own Vulkan mappings, outside guest memory: those locks go through
// a staging copy in guest memory ("shadow"), filled from the host data at
// Lock (unless D3DLOCK_DISCARD) and written back before the host Unlock
// (unless D3DLOCK_READONLY). Shadows are keyed by host object and
// level/face; nested locks of one subresource unwind last in, first out.
// All state is touched with the guest gate held (thunks run under it).
#include "d3d9_bridge.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LOCK_READONLY = 0x10, LOCK_DISCARD = 0x2000 };

typedef struct Shadow {
    const void *object;
    uint32_t sub;          // level | face << 16 (0 for buffers, surfaces, volumes)
    void *host;            // host pointer returned by the library
    uint32_t guest;        // staging block in guest memory
    uint32_t size, block;  // bytes mirrored, bytes mapped (power of two >= 16 KiB)
    int write_back;
    struct Shadow *next;
} Shadow;
static Shadow *shadows;

// Freed staging blocks, by size class (2^14 .. 2^31), kept up to a cap so
// per-frame dynamic buffer locks do not mmap/munmap each time.
enum { CLASS_MIN = 14, CLASS_COUNT = 18, CACHE_CAP = 64u << 20 };
typedef struct Block { uint32_t guest; struct Block *next; } Block;
static Block *cache[CLASS_COUNT];
static uint64_t cached_bytes;
static uint64_t stat_locks, stat_bytes;

static unsigned size_class(uint32_t size) {
    unsigned k = CLASS_MIN;
    while (k < CLASS_MIN + CLASS_COUNT - 1 && (UINT64_C(1) << k) < size) ++k;
    return k;
}
static uint32_t block_get(uint32_t size, uint32_t *mapped) {
    unsigned k = size_class(size);
    if ((UINT64_C(1) << k) < size) return 0;
    *mapped = (uint32_t)(UINT64_C(1) << k);
    Block *b = cache[k - CLASS_MIN];
    if (b) {
        cache[k - CLASS_MIN] = b->next;
        cached_bytes -= *mapped;
        uint32_t guest = b->guest;
        free(b);
        return guest;
    }
    rt_guest_enter();
    uint32_t guest = rt_mmap(NULL, 0, *mapped, 3 /* PROT_READ|PROT_WRITE */, 0x22 /* MAP_PRIVATE|MAP_ANON */, -1, 0);
    rt_guest_leave();
    return guest == UINT32_MAX ? 0 : guest;
}
static void block_put(uint32_t guest, uint32_t mapped) {
    unsigned k = size_class(mapped);
    Block *b = cached_bytes + mapped <= CACHE_CAP ? malloc(sizeof(*b)) : NULL;
    if (b) {
        b->guest = guest; b->next = cache[k - CLASS_MIN]; cache[k - CLASS_MIN] = b;
        cached_bytes += mapped;
        return;
    }
    rt_guest_enter();
    rt_munmap(guest, mapped);
    rt_guest_leave();
}

static int in_guest(const void *p) {
    return (uintptr_t)p >= (uintptr_t)M && (uintptr_t)p - (uintptr_t)M < (UINT64_C(1) << 32);
}

// Guest address for a lock result: as is when the library gave guest memory,
// else a new shadow of `size` bytes. 0 if out of guest memory (the caller
// unlocks and fails the call).
static uint32_t lock_result(CPU *c, const void *object, uint32_t sub, void *host, uint32_t size, uint32_t flags) {
    if (!host) return 0;
    if (in_guest(host)) return d3d9_guest_pointer(c, host);
    if (!size) size = 1;
    uint32_t mapped = 0, guest = block_get(size, &mapped);
    if (!guest) {
        fprintf(stderr, "d3d9: lock staging of %u bytes: guest address space exhausted\n", size);
        return 0;
    }
    Shadow *s = malloc(sizeof(*s));
    if (!s) { block_put(guest, mapped); return 0; }
    *s = (Shadow){object, sub, host, guest, size, mapped, !(flags & LOCK_READONLY), shadows};
    shadows = s;
    if (!(flags & LOCK_DISCARD)) memcpy(GPTR(guest), host, size);
    ++stat_locks; stat_bytes += size;
    if (getenv("P2_D3D9_LOCK_LOG") && !(stat_locks & 0xffff))
        fprintf(stderr, "d3d9: %llu shadowed locks, %llu MiB copied, %llu MiB cached\n", (unsigned long long)stat_locks,
                (unsigned long long)(stat_bytes >> 20), (unsigned long long)(cached_bytes >> 20));
    return guest;
}
// Before the host Unlock: write the newest shadow of (object, sub) back and drop it.
static void unlock_shadow(const void *object, uint32_t sub) {
    for (Shadow **link = &shadows; *link; link = &(*link)->next) {
        Shadow *s = *link;
        if (s->object != object || s->sub != sub) continue;
        if (s->write_back) memcpy(s->host, GPTR(s->guest), s->size);
        *link = s->next;
        block_put(s->guest, s->block);
        free(s);
        return;
    }
}

typedef int32_t (*Desc)(void *, void *);
typedef int32_t (*LevelDesc)(void *, uint32_t, void *);

// Bytes covered by a locked rectangle: pitch × (rows - 1) + one row.
static uint32_t rect_bytes(uint32_t format, uint32_t width, uint32_t height, int32_t pitch, uint32_t depth, int32_t slice) {
    int block = d3d9_image_bytes(4, 4, format) && d3d9_image_bytes(4, 4, format) == d3d9_image_bytes(1, 1, format);
    uint64_t row = d3d9_image_bytes(width, block ? 4 : 1, format);
    uint32_t rows = block ? (height + 3) / 4 : height;
    if (!row) {
        static int logged;
        if (!logged) { logged = 1; fprintf(stderr, "d3d9: lock of format %u: size unknown, mirroring whole pitches\n", format); }
        row = pitch > 0 ? (uint64_t)pitch : 0;
    }
    if (!rows || !width || pitch <= 0) return 0;
    uint64_t bytes = (uint64_t)pitch * (rows - 1) + row;
    if (depth > 1 && slice > 0) bytes += (uint64_t)slice * (depth - 1);
    return bytes > UINT32_MAX ? 0 : (uint32_t)bytes;
}

// Width/height of the locked part: the rectangle if given, else the level.
static void rect_extent(uint32_t g_rect, uint32_t *width, uint32_t *height) {
    if (!g_rect) return;
    int32_t l = (int32_t)R32(g_rect), t = (int32_t)R32(g_rect + 4), r = (int32_t)R32(g_rect + 8), b = (int32_t)R32(g_rect + 12);
    *width = r > l ? (uint32_t)(r - l) : 0;
    *height = b > t ? (uint32_t)(b - t) : 0;
}
static void box_extent(uint32_t g_box, uint32_t *width, uint32_t *height, uint32_t *depth) {
    if (!g_box) return;
    uint32_t l = R32(g_box), t = R32(g_box + 4), r = R32(g_box + 8), b = R32(g_box + 12), f = R32(g_box + 16), k = R32(g_box + 20);
    *width = r > l ? r - l : 0; *height = b > t ? b - t : 0; *depth = k > f ? k - f : 0;
}

// --------------------------------------------------------------- buffers
// D3DVERTEXBUFFER_DESC / D3DINDEXBUFFER_DESC: Format, Type, Usage, Pool, Size (offset 16).
static void buffer_lock(CPU *c, void *self, uint32_t a, unsigned lock_slot, unsigned unlock_slot, unsigned desc_slot) {
    uint32_t offset = R32(a), size = R32(a + 4), g_out = R32(a + 8), flags = R32(a + 12);
    if (g_out) rt_write_span(c, g_out, 4);
    void *host = NULL;
    int32_t hr = ((int32_t (*)(void *, uint32_t, uint32_t, void **, uint32_t))D3D9_VTBL(self)[lock_slot])(self, offset, size, &host, flags);
    uint32_t guest = 0;
    if (hr >= 0 && host && !in_guest(host)) {
        uint32_t desc[6] = {0};
        uint32_t total = ((Desc)D3D9_VTBL(self)[desc_slot])(self, desc) >= 0 ? desc[4] : 0;
        uint32_t bytes = offset < total ? total - offset : 0;
        if (size && size < bytes) bytes = size;
        guest = lock_result(c, self, 0, host, bytes, flags);
        if (!guest) { ((int32_t (*)(void *))D3D9_VTBL(self)[unlock_slot])(self); hr = (int32_t)0x8007000e; }   // E_OUTOFMEMORY
    } else if (hr >= 0) guest = lock_result(c, self, 0, host, 0, flags);
    if (g_out) W32(g_out, hr >= 0 ? guest : 0);
    c->eax = (uint32_t)hr;
}
static void buffer_unlock(CPU *c, void *self, unsigned unlock_slot) {
    unlock_shadow(self, 0);
    c->eax = (uint32_t)((int32_t (*)(void *))D3D9_VTBL(self)[unlock_slot])(self);
}
void d3d9_manual_IDirect3DVertexBuffer9_Lock(CPU *c, void *self, uint32_t a) { buffer_lock(c, self, a, 11, 12, 13); }
void d3d9_manual_IDirect3DVertexBuffer9_Unlock(CPU *c, void *self, uint32_t a) { (void)a; buffer_unlock(c, self, 12); }
void d3d9_manual_IDirect3DIndexBuffer9_Lock(CPU *c, void *self, uint32_t a) { buffer_lock(c, self, a, 11, 12, 13); }
void d3d9_manual_IDirect3DIndexBuffer9_Unlock(CPU *c, void *self, uint32_t a) { (void)a; buffer_unlock(c, self, 12); }

// --------------------------------------------------------------- rectangles
// D3DSURFACE_DESC: Format (0), ..., Width (24), Height (28).
// Writes D3DLOCKED_RECT (i386: Pitch, pBits) at g_locked.
static int32_t rect_finish(CPU *c, void *self, uint32_t sub, int32_t hr, D3d9HostLocked *h, const uint32_t *desc,
                           uint32_t g_rect, uint32_t flags, uint32_t g_locked, int32_t (*unlock)(void *, uint32_t, uint32_t), uint32_t u1, uint32_t u2) {
    uint32_t guest = 0;
    if (hr >= 0 && h->pBits && !in_guest(h->pBits)) {
        uint32_t width = desc[6], height = desc[7];
        rect_extent(g_rect, &width, &height);
        guest = lock_result(c, self, sub, h->pBits, rect_bytes(desc[0], width, height, h->Pitch, 1, 0), flags);
        if (!guest) { unlock(self, u1, u2); hr = (int32_t)0x8007000e; }
    } else if (hr >= 0) guest = lock_result(c, self, sub, h->pBits, 0, flags);
    if (g_locked) { W32(g_locked, hr >= 0 ? (uint32_t)h->Pitch : 0); W32(g_locked + 4, hr >= 0 ? guest : 0); }
    return hr;
}

static int32_t unlock_texture(void *self, uint32_t level, uint32_t unused) { (void)unused; return ((int32_t (*)(void *, uint32_t))D3D9_VTBL(self)[20])(self, level); }
static int32_t unlock_cube(void *self, uint32_t face, uint32_t level) { return ((int32_t (*)(void *, uint32_t, uint32_t))D3D9_VTBL(self)[20])(self, face, level); }
static int32_t unlock_surface(void *self, uint32_t x, uint32_t y) { (void)x; (void)y; return ((int32_t (*)(void *))D3D9_VTBL(self)[14])(self); }

void d3d9_manual_IDirect3DTexture9_LockRect(CPU *c, void *self, uint32_t a) {
    uint32_t level = R32(a), g_locked = R32(a + 4), g_rect = R32(a + 8), flags = R32(a + 12);
    D3d9HostLocked h; void *ph = d3d9_locked_in(c, g_locked, &h, 8);
    void *rect = d3d9_in(c, g_rect, 16);
    int32_t hr = ((int32_t (*)(void *, uint32_t, void *, void *, uint32_t))D3D9_VTBL(self)[19])(self, level, ph, rect, flags);
    uint32_t desc[8] = {0};
    if (hr >= 0 && h.pBits && !in_guest(h.pBits)) ((LevelDesc)D3D9_VTBL(self)[17])(self, level, desc);
    c->eax = (uint32_t)rect_finish(c, self, level, hr, &h, desc, g_rect, flags, g_locked, unlock_texture, level, 0);
}
void d3d9_manual_IDirect3DTexture9_UnlockRect(CPU *c, void *self, uint32_t a) {
    uint32_t level = R32(a);
    unlock_shadow(self, level);
    c->eax = (uint32_t)unlock_texture(self, level, 0);
}
void d3d9_manual_IDirect3DCubeTexture9_LockRect(CPU *c, void *self, uint32_t a) {
    uint32_t face = R32(a), level = R32(a + 4), g_locked = R32(a + 8), g_rect = R32(a + 12), flags = R32(a + 16);
    D3d9HostLocked h; void *ph = d3d9_locked_in(c, g_locked, &h, 8);
    void *rect = d3d9_in(c, g_rect, 16);
    int32_t hr = ((int32_t (*)(void *, uint32_t, uint32_t, void *, void *, uint32_t))D3D9_VTBL(self)[19])(self, face, level, ph, rect, flags);
    uint32_t desc[8] = {0};
    if (hr >= 0 && h.pBits && !in_guest(h.pBits)) ((LevelDesc)D3D9_VTBL(self)[17])(self, level, desc);
    c->eax = (uint32_t)rect_finish(c, self, level | face << 16, hr, &h, desc, g_rect, flags, g_locked, unlock_cube, face, level);
}
void d3d9_manual_IDirect3DCubeTexture9_UnlockRect(CPU *c, void *self, uint32_t a) {
    uint32_t face = R32(a), level = R32(a + 4);
    unlock_shadow(self, level | face << 16);
    c->eax = (uint32_t)unlock_cube(self, face, level);
}
void d3d9_manual_IDirect3DSurface9_LockRect(CPU *c, void *self, uint32_t a) {
    uint32_t g_locked = R32(a), g_rect = R32(a + 4), flags = R32(a + 8);
    D3d9HostLocked h; void *ph = d3d9_locked_in(c, g_locked, &h, 8);
    void *rect = d3d9_in(c, g_rect, 16);
    int32_t hr = ((int32_t (*)(void *, void *, void *, uint32_t))D3D9_VTBL(self)[13])(self, ph, rect, flags);
    uint32_t desc[8] = {0};
    if (hr >= 0 && h.pBits && !in_guest(h.pBits)) ((Desc)D3D9_VTBL(self)[12])(self, desc);
    c->eax = (uint32_t)rect_finish(c, self, 0, hr, &h, desc, g_rect, flags, g_locked, unlock_surface, 0, 0);
}
void d3d9_manual_IDirect3DSurface9_UnlockRect(CPU *c, void *self, uint32_t a) {
    (void)a;
    unlock_shadow(self, 0);
    c->eax = (uint32_t)unlock_surface(self, 0, 0);
}

// --------------------------------------------------------------- boxes
// D3DVOLUME_DESC: Format (0), Type, Usage, Pool, Width (16), Height (20), Depth (24).
// D3DLOCKED_BOX i386: RowPitch, SlicePitch, pBits.
static int32_t box_finish(CPU *c, void *self, uint32_t sub, int32_t hr, D3d9HostLocked *h, const uint32_t *desc,
                          uint32_t g_box, uint32_t flags, uint32_t g_locked, void (*unlock)(void *, uint32_t), uint32_t level) {
    uint32_t guest = 0;
    if (hr >= 0 && h->pBits && !in_guest(h->pBits)) {
        uint32_t width = desc[4], height = desc[5], depth = desc[6];
        box_extent(g_box, &width, &height, &depth);
        guest = lock_result(c, self, sub, h->pBits, rect_bytes(desc[0], width, height, h->Pitch, depth, h->SlicePitch), flags);
        if (!guest) { unlock(self, level); hr = (int32_t)0x8007000e; }
    } else if (hr >= 0) guest = lock_result(c, self, sub, h->pBits, 0, flags);
    if (g_locked) {
        W32(g_locked, hr >= 0 ? (uint32_t)h->Pitch : 0);
        W32(g_locked + 4, hr >= 0 ? (uint32_t)h->SlicePitch : 0);
        W32(g_locked + 8, hr >= 0 ? guest : 0);
    }
    return hr;
}
static void unlock_volume_texture(void *self, uint32_t level) { ((int32_t (*)(void *, uint32_t))D3D9_VTBL(self)[20])(self, level); }
static void unlock_volume(void *self, uint32_t level) { (void)level; ((int32_t (*)(void *))D3D9_VTBL(self)[10])(self); }

void d3d9_manual_IDirect3DVolumeTexture9_LockBox(CPU *c, void *self, uint32_t a) {
    uint32_t level = R32(a), g_locked = R32(a + 4), g_box = R32(a + 8), flags = R32(a + 12);
    D3d9HostLocked h; void *ph = d3d9_locked_in(c, g_locked, &h, 12);
    void *box = d3d9_in(c, g_box, 24);
    int32_t hr = ((int32_t (*)(void *, uint32_t, void *, void *, uint32_t))D3D9_VTBL(self)[19])(self, level, ph, box, flags);
    uint32_t desc[7] = {0};
    if (hr >= 0 && h.pBits && !in_guest(h.pBits)) ((LevelDesc)D3D9_VTBL(self)[17])(self, level, desc);
    c->eax = (uint32_t)box_finish(c, self, level, hr, &h, desc, g_box, flags, g_locked, unlock_volume_texture, level);
}
void d3d9_manual_IDirect3DVolumeTexture9_UnlockBox(CPU *c, void *self, uint32_t a) {
    uint32_t level = R32(a);
    unlock_shadow(self, level);
    c->eax = (uint32_t)((int32_t (*)(void *, uint32_t))D3D9_VTBL(self)[20])(self, level);
}
void d3d9_manual_IDirect3DVolume9_LockBox(CPU *c, void *self, uint32_t a) {
    uint32_t g_locked = R32(a), g_box = R32(a + 4), flags = R32(a + 8);
    D3d9HostLocked h; void *ph = d3d9_locked_in(c, g_locked, &h, 12);
    void *box = d3d9_in(c, g_box, 24);
    int32_t hr = ((int32_t (*)(void *, void *, void *, uint32_t))D3D9_VTBL(self)[9])(self, ph, box, flags);
    uint32_t desc[7] = {0};
    if (hr >= 0 && h.pBits && !in_guest(h.pBits)) ((Desc)D3D9_VTBL(self)[8])(self, desc);
    c->eax = (uint32_t)box_finish(c, self, 0, hr, &h, desc, g_box, flags, g_locked, unlock_volume, 0);
}
void d3d9_manual_IDirect3DVolume9_UnlockBox(CPU *c, void *self, uint32_t a) {
    (void)a;
    unlock_shadow(self, 0);
    c->eax = (uint32_t)((int32_t (*)(void *))D3D9_VTBL(self)[10])(self);
}
