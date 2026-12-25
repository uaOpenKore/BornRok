#pragma once
#include <string>

namespace uaro {

// What a thread is for. Drives core affinity / scheduling QoS so the planned
// split lands on the right kind of core: the render thread wants a performance
// core, the rest are fine on efficiency cores (hybrid CPUs / big.LITTLE).
enum class ThreadRole {
    Render,   // performance core: bgfx submit + present
    Logic,    // efficiency core: input + network receive + game simulation
    Audio,    // efficiency core: audio output (placeholder until an audio system exists)
    NetSend,  // efficiency core: drain the outgoing packet queue to the socket
    Background,  // lowest priority: seamless warps' neighbour-map prepare and the like (S. 15.12: «снизить приоритет»)
};

// Name the current thread (for debuggers/profilers) and bias its scheduling toward
// the kind of core its role wants. Best-effort and platform-specific:
//   Linux/Android : pin to performance/efficiency CPUs by cpu_capacity (no-op if
//                   the topology is uniform, e.g. plain desktop x86)
//   Windows       : thread description + a below-normal priority for background
//                   roles (the hybrid scheduler then prefers E-cores for them)
//   macOS/iOS     : QoS class (USER_INTERACTIVE vs UTILITY); the OS picks P/E
//   PS5/Switch    : no-op until each console SDK backend is filled in
void configureCurrentThread(ThreadRole role, const std::string& name);

// The calling thread was configured as Background.
bool isBackgroundThread();

// Around a lock the game thread takes too: a Background thread runs at normal priority while this lives. At the lowest
// one the scheduler may put it aside for 15-30 ms with the lock held, and the game then waits as long. Declare it
// before the lock. (Windows only; elsewhere the background threads are merely niced.)
class NormalPriorityScope {
public:
    NormalPriorityScope();
    ~NormalPriorityScope();
    NormalPriorityScope(const NormalPriorityScope&) = delete;
    NormalPriorityScope& operator=(const NormalPriorityScope&) = delete;

private:
    bool raised_ = false;
};

} // namespace uaro
