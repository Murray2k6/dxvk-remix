// Paces the frames that a game shows: rtx.frameRateLimit and rtx.reflexMode, without NVIDIA's Reflex.
#pragma once
#include <chrono>
#include <cstdint>

namespace rpm {

struct Pacing { int frameRateLimit = 0; bool lowLatency = false; int frameGeneration = 0; };
Pacing pacing();                                                         // from the settings
// How far everything has moved since the last picture, for every fourth pixel: two signed 16-bit numbers as shares of the picture, in every third
// word. Null while nothing asks for it, or when the picture has no history.
const uint32_t* motionOfPicture(uint32_t& width, uint32_t& height, uint64_t& picture);

// Holds each frame back until its turn. Call it on the thread that shows the frames, right before each of them.
class FrameLimiter {
public:
  void wait(int framesPerSecond);

private:
  std::chrono::steady_clock::time_point m_next{};
};

} // namespace rpm
