#include "pacing.h"

#include <thread>

namespace rpm {

void FrameLimiter::wait(int framesPerSecond) {
  if (framesPerSecond <= 0) {
    m_next = {};
    return;
  }
  using Clock = std::chrono::steady_clock;
  const auto step = std::chrono::nanoseconds(1000000000 / framesPerSecond);
  const auto now = Clock::now();
  if (m_next.time_since_epoch().count() == 0 || now > m_next + step) {   // a late frame does not make the next ones hurry
    m_next = now;
  } else if (now < m_next) {
    // The system can wake a thread a little late, so the last part of the time is spent awake.
    std::this_thread::sleep_until(m_next - std::chrono::milliseconds(1));
    while (Clock::now() < m_next) {
      std::this_thread::yield();
    }
  }
  m_next += step;
}

} // namespace rpm
