// NUMOS reads its settings with std::from_chars, which libc++ only has for floats since version 20.
#pragma once
#include <charconv>
#if defined(_LIBCPP_VERSION) && _LIBCPP_VERSION < 200000
#include <cstdlib>
#include <cstring>
#include <string>
namespace std {
inline from_chars_result from_chars(const char* first, const char* last, float& value, int = 0) {
  if (first == last || *first == '+' || *first == ' ') {
    return { first, errc::invalid_argument };
  }
  const string text(first, last);
  char* end = nullptr;
  const float v = strtof(text.c_str(), &end);
  if (end == text.c_str()) {
    return { first, errc::invalid_argument };
  }
  value = v;
  return { first + (end - text.c_str()), errc() };
}
}
#endif
