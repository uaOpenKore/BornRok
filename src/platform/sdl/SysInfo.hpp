#pragma once
// System facts for the log: OS, CPU, RAM, GPU adapters + driver versions, displays, SDL (S. 19.12).
namespace uaro::sysinfo {
void logSystem();               // after SDL_Init
void logWindow(void* sdlWindow);  // after the window is created
// Pixels of the display the window is on now (its current mode x pixel density); false when unknown.
bool windowDisplayPixels(void* sdlWindow, int& w, int& h);
}  // namespace uaro::sysinfo
