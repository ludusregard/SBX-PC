// The SDK app's window and ours. In exclusive mode the SDK's window is hidden
// and gets our window's events, so the app's close path works unchanged.

#pragma once

#include <SDL3/SDL.h>

namespace rex::ui {
class Window;
}

namespace renderer {

// Main thread, once the SDK's window is open (SbxApp::SetupPresentation).
void AppWindow_SetSdkWindow(rex::ui::Window* window);

// Main thread, when our renderer has created its window.
void AppWindow_AdoptOurWindow(SDL_Window* window);

}  // namespace renderer
