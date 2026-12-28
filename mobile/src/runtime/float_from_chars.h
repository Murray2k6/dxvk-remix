// NUMOS and the camera paths read numbers with std::from_chars, which libc++ only has for them since version 20.
#pragma once
#include <charconv>
#if defined(_LIBCPP_VERSION) && _LIBCPP_VERSION < 200000
#include <cstdlib>
#include <cstring>
#include <string>
namespace std {
template <typename T>
from_chars_result readNumberOfText(const char* first, const char* last, T& value, T (*read)(const char*, char**)) {
  if (first == last || *first == '+' || *first == ' ') {
    return { first, errc::invalid_argument };
  }
  const string text(first, last);
  char* end = nullptr;
  const T v = read(text.c_str(), &end);
  if (end == text.c_str()) {
    return { first, errc::invalid_argument };
  }
  value = v;
  return { first + (end - text.c_str()), errc() };
}
inline from_chars_result from_chars(const char* first, const char* last, float& value, int = 0) { return readNumberOfText<float>(first, last, value, strtof); }
inline from_chars_result from_chars(const char* first, const char* last, double& value, int = 0) { return readNumberOfText<double>(first, last, value, strtod); }
}
#endif
