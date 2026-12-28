// The few vectors and matrices that the desktop's free camera headers use, without the desktop's Windows headers.
// The build puts the unmodified headers next to this file, see DESKTOP_HEADERS in CMakeLists.txt.
#pragma once
#include <cmath>
#include <cstddef>

namespace dxvk {

template <typename T>
struct Vector3Base {
  T x = 0, y = 0, z = 0;
  constexpr Vector3Base() = default;
  constexpr explicit Vector3Base(T v) : x(v), y(v), z(v) {}
  constexpr Vector3Base(T a, T b, T c) : x(a), y(b), z(c) {}
  T& operator[](size_t i) { return i == 0 ? x : i == 1 ? y : z; }
  const T& operator[](size_t i) const { return i == 0 ? x : i == 1 ? y : z; }
  Vector3Base operator-() const { return { -x, -y, -z }; }
  Vector3Base operator+(const Vector3Base& o) const { return { x + o.x, y + o.y, z + o.z }; }
  Vector3Base operator-(const Vector3Base& o) const { return { x - o.x, y - o.y, z - o.z }; }
  Vector3Base operator*(T s) const { return { x * s, y * s, z * s }; }
  Vector3Base operator/(T s) const { return { x / s, y / s, z / s }; }
  Vector3Base& operator+=(const Vector3Base& o) { return *this = *this + o; }
  Vector3Base& operator-=(const Vector3Base& o) { return *this = *this - o; }
};
using Vector3d = Vector3Base<double>;

inline Vector3d operator*(double s, const Vector3d& v) { return v * s; }
inline double dot(const Vector3d& a, const Vector3d& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vector3d cross(const Vector3d& a, const Vector3d& b) {
  return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

struct Vector4d {
  double x = 0, y = 0, z = 0, w = 0;
  constexpr Vector4d() = default;
  constexpr explicit Vector4d(double v) : x(v), y(v), z(v), w(v) {}
  constexpr Vector4d(double a, double b, double c, double d) : x(a), y(b), z(c), w(d) {}
  constexpr Vector4d(const Vector3d& v, double d) : x(v.x), y(v.y), z(v.z), w(d) {}
  Vector3d xyz() const { return { x, y, z }; }
  double& operator[](size_t i) { return i == 0 ? x : i == 1 ? y : i == 2 ? z : w; }
  const double& operator[](size_t i) const { return i == 0 ? x : i == 1 ? y : i == 2 ? z : w; }
  Vector4d operator+(const Vector4d& o) const { return { x + o.x, y + o.y, z + o.z, w + o.w }; }
  Vector4d operator*(double s) const { return { x * s, y * s, z * s, w * s }; }
};

// Each of the four vectors is where the matrix takes an axis, and the last one where it takes the origin.
struct Matrix4d {
  Vector4d data[4];
  Matrix4d() = default;
  Matrix4d(const Vector4d& a, const Vector4d& b, const Vector4d& c, const Vector4d& d) : data{ a, b, c, d } {}
  Vector4d& operator[](size_t i) { return data[i]; }
  const Vector4d& operator[](size_t i) const { return data[i]; }
  Vector4d operator*(const Vector4d& v) const { return data[0] * v.x + data[1] * v.y + data[2] * v.z + data[3] * v.w; }
  Matrix4d operator*(const Matrix4d& o) const { return { *this * o[0], *this * o[1], *this * o[2], *this * o[3] }; }
  Matrix4d& operator*=(const Matrix4d& o) { return *this = *this * o; }
};

}
