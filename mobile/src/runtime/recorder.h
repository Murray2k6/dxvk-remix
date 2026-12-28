#pragma once

#include <cstdint>
#include <functional>
#include <string>

// Keeps what the ray tracer is doing in a small file, so that the next start knows how the last one ended, also when the whole phone stood still.
// The file is mapped into memory, so a note costs no more than a copy.
namespace rpm::recorder {

// Reads what the last run left behind and starts a new record. Without a folder nothing is kept.
void open(const std::string& folder, const char* version);

void stage(const char* what);
void submitted(uint64_t frame, uint32_t width, uint32_t height, uint32_t detailWidth, size_t objects, uint32_t jobs, float lastMs);
void finished();
// The GPU gave up. The details say in which step it was, and what its driver reports.
void gaveUp(bool stuck, const std::string& details);

// Tells how to find out in which step the GPU is. It is asked while a frame takes long, from a thread of its own, so that the answer is already
// on the storage when the phone is switched off. Null ends it.
void askGpu(std::function<std::string()> where);

// Ray tracing has run well for a while, so earlier trouble no longer counts.
void steady();

// Whether the GPU reset itself in the run before this one.
bool hadResets();

// How many runs in a row have ended while the GPU was stuck.
int freezes();

// What the run before this one did last. Empty when it ended normally.
const std::string& lastRun();

// What this run is doing. Never waits for a lock.
std::string now();

} // namespace rpm::recorder
