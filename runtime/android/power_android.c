// Plafond d'images par seconde (power_ios.h). P2_IOS_MAX_FPS (30, 40, 60, 120) ; 60 par
// défaut. OpenGL : gl_android.c ; Vulkan : dxvk.maxFrameRate (dxvk_android.c).
#include <stdlib.h>
#include "env_ios.h"
#include "power_ios.h"
int rt_ios_max_fps(void) { return rt_ios_env_int("P2_IOS_MAX_FPS", 60, 1); }
void rt_ios_power_watch(int metal) { (void)metal; }
