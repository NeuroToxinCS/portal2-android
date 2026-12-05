// Commandes tactiles : pas encore portées (jalon 2). Sans elles, SDL traduit le
// toucher en souris (SDL_HINT_TOUCH_MOUSE_EVENTS, actif par défaut) : les menus se
// cliquent ; pour jouer, branchez une manette, ou un clavier et une souris (DeX).
#include <SDL.h>
void rt_ios_touch_controls_attach(SDL_Window *window) { (void)window; }
