#pragma once

#include <SDL.h>
#include <string>

// Brings a session window to the front with an activation token another window of Phase Desk
// was given (xdg-activation-v1): Wayland lets a window take focus only with such a token, so
// "Show Window" in the main window asks KWin for one and the session uses it here.
// Returns false when this is not Wayland or the compositor offers no activation.
namespace PdActivate
{
bool activateSdlWindow(SDL_Window* window, const char* token);

// A token for handing the focus on to another Phase Desk window, asked for by this session
// window — the one the user is using — so KWin honours it (and switches to the other
// window's desktop). Empty when this is not Wayland or the compositor gives none.
std::string requestTokenFor(SDL_Window* window);

// Follows the latest input serial of this process's windows for requestTokenFor (KWin needs
// it to let the token bring the other window forward). watchInput once the window exists,
// pumpInput from the event loop, stopWatching before the window and display go.
void watchInput(SDL_Window* window);
void pumpInput();
void stopWatching();
}
