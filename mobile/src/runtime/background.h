#pragma once
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace rpm {

// For threads that write or read files while a game runs: the game's own threads come first. Linux keeps this number for each thread.
inline void runInBackground() { setpriority(PRIO_PROCESS, id_t(syscall(SYS_gettid)), 10); }

} // namespace rpm
