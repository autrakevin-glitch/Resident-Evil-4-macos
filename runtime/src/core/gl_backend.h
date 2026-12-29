// Moteur graphique de l'ordinateur : OpenGL, ou Metal a travers ANGLE (NJ_GRAPHICS=metal).
#pragma once
#include "common/gl.h"
#ifndef NJ_GLES
struct SDL_Window;
namespace nj::runtime {
bool gl_backend_metal_available(); // macOS, avec les bibliotheques ANGLE
bool gl_backend_want_metal();      // reglage graphics_api, ou NJ_GRAPHICS
bool gl_backend_prepare_metal();   // avant SDL_CreateWindow ; faux : bibliotheques absentes
void gl_backend_forget_metal();    // retour a OpenGL apres un echec
// Montre l'image, en phase avec l'ecran (metal_sync.cpp) ; les deux temps ne servent qu'au releve NJ_TIRONES.
void gl_backend_swap(SDL_Window *window, double prepare_ms, double render_ms);
// Waits for the next refresh of the display (50 ms at most); refreshes since the previous call, 0 if it cannot tell.
unsigned display_wait_tick();
bool gl_backend_load(bool metal);  // contexte courant : charge les fonctions
}
#endif
