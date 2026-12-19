#pragma once
// System facts for the log: OS, CPU, RAM, GPU adapters + driver versions, displays, SDL (S. 19.12).
namespace uaro::sysinfo {
void logSystem();               // after SDL_Init
void logWindow(void* sdlWindow);  // after the window is created
}  // namespace uaro::sysinfo
