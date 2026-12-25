// Plafond d'images par seconde (power_ios.h). P2_IOS_MAX_FPS (30, 40, 60) ; 60 par
// défaut, ce qui ne bride rien (l'écran du téléphone cadence la présentation).
#include <stdlib.h>
#include "env_ios.h"
#include "power_ios.h"
int rt_ios_max_fps(void) { return rt_ios_env_int("P2_IOS_MAX_FPS", 60, 1); }
void rt_ios_power_watch(int metal) { (void)metal; }
