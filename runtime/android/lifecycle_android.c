// Arrière-plan sur Android. SDL2 bloque la boucle d'événements quand l'activité est
// en pause (SDL_HINT_ANDROID_BLOCK_ON_PAUSE, 1 par défaut) : le thread du jeu s'arrête
// donc dans SDL_PollEvent, comme sur iOS. Première version : pas d'autre mécanisme
// (pas de suspension OpenAL ni de vidage GL explicite).
#include "lifecycle_ios.h"
void rt_ios_lifecycle_init(void) {}
int rt_ios_app_state(void) { return 0; }
void rt_ios_pause_while_inactive(void) {}
