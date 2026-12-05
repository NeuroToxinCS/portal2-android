// Réglages : pas d'app Réglages sur Android. Les variables P2_* viennent de
// <fichiers de l'app>/env.txt (lu par android/main_android.c) ou de l'environnement.
#include <stddef.h>
#include "settings.h"
int rt_ios_settings_load(char *summary, size_t size) { if (size) summary[0] = 0; return 0; }
