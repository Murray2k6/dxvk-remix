#include <windows.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <dlfcn.h>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <thread>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __ANDROID__
#include <android/log.h>
#endif

namespace {
  thread_local DWORD t_lastError = 0;
  std::mutex s_displayMutex;
  NativeDisplay s_display { 1920, 1080, 60 };

  // wchar_t has 32 bits here, so one unit is one code point.
  size_t encode(uint32_t c, char out[4]) {
    if (c < 0x80) {
      out[0] = char(c);
      return 1;
    }
    if (c < 0x800) {
      out[0] = char(0xC0 | c >> 6);
      out[1] = char(0x80 | (c & 63));
      return 2;
    }
    if (c < 0x10000) {
      out[0] = char(0xE0 | c >> 12);
      out[1] = char(0x80 | (c >> 6 & 63));
      out[2] = char(0x80 | (c & 63));
      return 3;
    }
    out[0] = char(0xF0 | c >> 18);
    out[1] = char(0x80 | (c >> 12 & 63));
    out[2] = char(0x80 | (c >> 6 & 63));
    out[3] = char(0x80 | (c & 63));
    return 4;
  }

  // Returns the bytes read, or 0 for bytes that are not UTF-8.
  size_t decode(const char* s, size_t left, uint32_t& c) {
    const uint8_t b = uint8_t(s[0]);
    const size_t n = b < 0x80 ? 1 : b >> 5 == 6 ? 2 : b >> 4 == 14 ? 3 : b >> 3 == 30 ? 4 : 0;
    if (n == 0 || n > left) {
      return 0;
    }
    c = n == 1 ? b : b & (0x7F >> n);
    for (size_t i = 1; i < n; ++i) {
      if ((uint8_t(s[i]) & 0xC0) != 0x80) {
        return 0;
      }
      c = c << 6 | (uint8_t(s[i]) & 63);
    }
    return n;
  }

  std::string narrow(LPCWSTR text) {
    std::string out;
    char b[4];
    for (; text && *text; ++text) {
      out.append(b, encode(uint32_t(*text), b));
    }
    return out;
  }

  std::wstring widen(const std::string& text) {
    std::wstring out;
    for (size_t i = 0; i < text.size();) {
      uint32_t c = 0xFFFD;
      const size_t n = decode(text.data() + i, text.size() - i, c);
      out.push_back(wchar_t(n ? c : 0xFFFD));
      i += n ? n : 1;
    }
    return out;
  }

  // Windows returns the length without the end when it fits, and the needed size with the end when it does not.
  template<typename T>
  DWORD give(const std::basic_string<T>& value, T* to, DWORD size) {
    if (size < value.size() + 1) {
      return DWORD(value.size() + 1);
    }
    std::memcpy(to, value.c_str(), (value.size() + 1) * sizeof(T));
    return DWORD(value.size());
  }

  // Windows cuts a path that does not fit.
  template<typename T>
  DWORD givePath(const std::basic_string<T>& value, T* to, DWORD size) {
    if (size == 0) {
      return 0;
    }
    const DWORD n = DWORD(std::min<size_t>(value.size(), size - 1));
    std::memcpy(to, value.c_str(), n * sizeof(T));
    to[n] = 0;
    return n < value.size() ? size : n;
  }

  std::string modulePath(HMODULE library) {
    char path[MAX_PATH] = {};
    if (library == nullptr) {
#ifdef __ANDROID__
      // Every Android app runs in the same system program, so its process name stands for the game.
      if (FILE* f = std::fopen("/proc/self/cmdline", "r")) {
        std::fread(path, 1, sizeof(path) - 1, f);
        std::fclose(f);
      }
      return path;
#else
      const ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
      return std::string(path, n > 0 ? size_t(n) : 0);
#endif
    }
    Dl_info info {};
    void* any = dlsym(library, "remixapi_InitializeLibrary");
    return any && dladdr(any, &info) && info.dli_fname ? info.dli_fname : "";
  }

  RECT displayRect() {
    std::lock_guard lock(s_displayMutex);
    return RECT { 0, 0, LONG(s_display.width), LONG(s_display.height) };
  }
}

void setNativeDisplay(const NativeDisplay& display) {
  std::lock_guard lock(s_displayMutex);
  s_display = display;
}

DWORD GetLastError() { return t_lastError; }
void SetLastError(DWORD error) { t_lastError = error; }
DWORD GetCurrentThreadId() { return DWORD(gettid()); }
DWORD GetCurrentProcessId() { return DWORD(getpid()); }
void Sleep(DWORD milliseconds) { std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds)); }
DWORD GetTickCount() { return DWORD(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }

int MultiByteToWideChar(UINT, DWORD flags, LPCSTR from, int fromBytes, LPWSTR to, int toChars) {
  const size_t size = fromBytes < 0 ? std::strlen(from) + 1 : size_t(fromBytes);
  int count = 0;
  for (size_t i = 0; i < size; ++count) {
    uint32_t c = 0xFFFD;
    const size_t n = decode(from + i, size - i, c);
    if (n == 0 && (flags & MB_ERR_INVALID_CHARS) != 0) {
      return 0;
    }
    if (toChars > 0) {
      if (count >= toChars) {
        t_lastError = ERROR_INSUFFICIENT_BUFFER;
        return 0;
      }
      to[count] = wchar_t(n ? c : 0xFFFD);
    }
    i += n ? n : 1;
  }
  return count;
}

int WideCharToMultiByte(UINT, DWORD, LPCWSTR from, int fromChars, LPSTR to, int toBytes, LPCSTR, BOOL* usedUnknown) {
  const size_t size = fromChars < 0 ? std::wcslen(from) + 1 : size_t(fromChars);
  int count = 0;
  for (size_t i = 0; i < size; ++i) {
    char b[4];
    const int n = int(encode(uint32_t(from[i]), b));
    if (toBytes > 0) {
      if (count + n > toBytes) {
        t_lastError = ERROR_INSUFFICIENT_BUFFER;
        return 0;
      }
      std::memcpy(to + count, b, size_t(n));
    }
    count += n;
  }
  if (usedUnknown) {
    *usedUnknown = FALSE;
  }
  return count;
}

DWORD GetEnvironmentVariableA(LPCSTR name, LPSTR value, DWORD size) {
  const char* v = std::getenv(name);
  return v ? give(std::string(v), value, size) : 0;
}

DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR value, DWORD size) {
  const char* v = std::getenv(narrow(name).c_str());
  return v ? give(widen(v), value, size) : 0;
}

BOOL SetEnvironmentVariableA(LPCSTR name, LPCSTR value) {
  return (value ? setenv(name, value, 1) : unsetenv(name)) == 0;
}

BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value) {
  return SetEnvironmentVariableA(narrow(name).c_str(), value ? narrow(value).c_str() : nullptr);
}

HMODULE LoadLibraryA(LPCSTR name) { return dlopen(name, RTLD_NOW | RTLD_LOCAL); }
HMODULE LoadLibraryW(LPCWSTR name) { return LoadLibraryA(narrow(name).c_str()); }
BOOL FreeLibrary(HMODULE library) { return library && dlclose(library) == 0; }
FARPROC GetProcAddress(HMODULE library, LPCSTR name) { return library ? reinterpret_cast<FARPROC>(dlsym(library, name)) : nullptr; }

HMODULE GetModuleHandleA(LPCSTR name) {
  void* library = dlopen(name, RTLD_NOW | RTLD_NOLOAD);
  if (library && name) {
    dlclose(library);     // Windows does not count this as a use of the library.
  }
  return library;
}

HMODULE GetModuleHandleW(LPCWSTR name) { return GetModuleHandleA(name ? narrow(name).c_str() : nullptr); }
DWORD GetModuleFileNameA(HMODULE library, LPSTR path, DWORD size) { return givePath(modulePath(library), path, size); }
DWORD GetModuleFileNameW(HMODULE library, LPWSTR path, DWORD size) { return givePath(widen(modulePath(library)), path, size); }

BOOL GetMonitorInfoW(HMONITOR, LPMONITORINFO info) {
  info->rcMonitor = info->rcWork = displayRect();
  info->dwFlags = MONITORINFOF_PRIMARY;
  if (info->cbSize >= sizeof(MONITORINFOEXW)) {
    static const wchar_t kName[] = L"DISPLAY1";
    std::memcpy(static_cast<MONITORINFOEXW*>(info)->szDevice, kName, sizeof(kName));
  }
  return TRUE;
}

BOOL EnumDisplaySettingsW(LPCWSTR, DWORD mode, DEVMODEW* settings) {
  if (mode != 0 && mode != ENUM_CURRENT_SETTINGS) {
    return FALSE;
  }
  std::lock_guard lock(s_displayMutex);
  settings->dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
  settings->dmBitsPerPel = 32;
  settings->dmPelsWidth = s_display.width;
  settings->dmPelsHeight = s_display.height;
  settings->dmDisplayFrequency = s_display.refreshRate;
  return TRUE;
}

LONG ChangeDisplaySettingsExW(LPCWSTR, DEVMODEW*, HWND, DWORD, void*) { return DISP_CHANGE_SUCCESSFUL; }
HMONITOR MonitorFromPoint(POINT, DWORD) { return reinterpret_cast<HMONITOR>(intptr_t(1)); }

BOOL EnumDisplayMonitors(HDC, const RECT*, MONITORENUMPROC callback, LPARAM parameter) {
  RECT rect = displayRect();
  callback(MonitorFromPoint(POINT { 0, 0 }, 0), nullptr, &rect, parameter);
  return TRUE;
}

BOOL GetClientRect(HWND, RECT* rect) {
  *rect = displayRect();
  return TRUE;
}

BOOL GetWindowRect(HWND window, RECT* rect) { return GetClientRect(window, rect); }
BOOL IsWindow(HWND window) { return window != nullptr; }
LONG_PTR GetWindowLongPtr(HWND, int) { return 0; }

BOOL AllocateLocallyUniqueId(LUID* luid) {
  static std::atomic<uint32_t> s_next { 1 };
  luid->LowPart = s_next++;
  luid->HighPart = 0;
  return TRUE;
}

int MessageBoxA(HWND, LPCSTR text, LPCSTR title, UINT) {
  OutputDebugStringA((std::string(title ? title : "") + ": " + (text ? text : "")).c_str());
  return 1;
}

void OutputDebugStringA(LPCSTR text) {
#ifdef __ANDROID__
  __android_log_print(ANDROID_LOG_INFO, "RemixPlus", "%s", text);
#else
  std::fputs(text, stderr);
#endif
}

BOOL IsDebuggerPresent() { return FALSE; }

// A file handle is the descriptor plus one, since a null handle means none.
HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD, SECURITY_ATTRIBUTES*, DWORD mode, DWORD, HANDLE) {
  int flags = O_CLOEXEC;
  if ((access & GENERIC_WRITE) != 0) {
    flags |= (access & GENERIC_READ) != 0 ? O_RDWR : O_WRONLY;
  } else if ((access & FILE_APPEND_DATA) != 0) {
    flags |= O_WRONLY | O_APPEND;
  }
  if (mode == OPEN_ALWAYS) {
    flags |= O_CREAT;
  } else if (mode == CREATE_ALWAYS) {
    flags |= O_CREAT | O_TRUNC;
  }
  const int file = open(path, flags, 0644);
  if (file < 0) {
    t_lastError = ERROR_FILE_NOT_FOUND;
    return INVALID_HANDLE_VALUE;
  }
  t_lastError = ERROR_SUCCESS;
  return reinterpret_cast<HANDLE>(intptr_t(file) + 1);
}

HANDLE CreateFileW(LPCWSTR path, DWORD access, DWORD share, SECURITY_ATTRIBUTES* security, DWORD mode, DWORD flags, HANDLE h) {
  return CreateFileA(narrow(path).c_str(), access, share, security, mode, flags, h);
}

BOOL WriteFile(HANDLE file, const void* data, DWORD bytes, DWORD* written, void*) {
  const int fd = int(reinterpret_cast<intptr_t>(file) - 1);
  DWORD done = 0;
  while (done < bytes) {
    const ssize_t n = write(fd, static_cast<const char*>(data) + done, bytes - done);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n <= 0) {
      break;
    }
    done += DWORD(n);
  }
  if (written) {
    *written = done;
  }
  return done == bytes;
}

BOOL CloseHandle(HANDLE handle) {
  return handle != nullptr && handle != INVALID_HANDLE_VALUE && close(int(reinterpret_cast<intptr_t>(handle) - 1)) == 0;
}

DWORD GetFinalPathNameByHandleW(HANDLE file, LPWSTR path, DWORD size, DWORD) {
  char link[64];
  char name[MAX_PATH];
  std::snprintf(link, sizeof(link), "/proc/self/fd/%d", int(reinterpret_cast<intptr_t>(file) - 1));
  const ssize_t n = readlink(link, name, sizeof(name));
  return n > 0 ? give(widen(std::string(name, size_t(n))), path, size) : 0;
}

DWORD GetFileAttributesA(LPCSTR path) {
  struct stat info;
  if (stat(path, &info) != 0) {
    return INVALID_FILE_ATTRIBUTES;
  }
  return S_ISDIR(info.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}

DWORD GetFileAttributesW(LPCWSTR path) { return GetFileAttributesA(narrow(path).c_str()); }
BOOL MoveFileExA(LPCSTR from, LPCSTR to, DWORD) { return std::rename(from, to) == 0; }
BOOL MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags) { return MoveFileExA(narrow(from).c_str(), narrow(to).c_str(), flags); }

BOOL GetFileSizeEx(HANDLE file, LARGE_INTEGER* size) {
  struct stat info;
  if (fstat(int(reinterpret_cast<intptr_t>(file) - 1), &info) != 0) {
    return FALSE;
  }
  size->QuadPart = info.st_size;
  return TRUE;
}

BOOL DeleteFileA(LPCSTR path) { return unlink(path) == 0; }
BOOL DeleteFileW(LPCWSTR path) { return DeleteFileA(narrow(path).c_str()); }

BOOL CreateDirectoryA(LPCSTR path, SECURITY_ATTRIBUTES*) {
  if (mkdir(path, 0755) == 0) {
    return TRUE;
  }
  t_lastError = errno == EEXIST ? ERROR_ALREADY_EXISTS : ERROR_FILE_NOT_FOUND;
  return FALSE;
}

BOOL CreateDirectoryW(LPCWSTR path, SECURITY_ATTRIBUTES* security) { return CreateDirectoryA(narrow(path).c_str(), security); }

BOOL PathRemoveFileSpecW(LPWSTR path) {
  wchar_t* last = std::wcsrchr(path, L'/');
  if (last == nullptr) {
    return FALSE;
  }
  *last = 0;
  return TRUE;
}

void ExitProcess(UINT code) { _exit(int(code)); }
BOOL TerminateProcess(HANDLE, UINT code) { _exit(int(code)); }
HANDLE GetCurrentProcess() { return reinterpret_cast<HANDLE>(intptr_t(-1)); }

BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX* status) {
  // MemAvailable counts what the system can free, so it says more than the free pages.
  uint64_t total = 0, available = 0;
  if (FILE* f = std::fopen("/proc/meminfo", "r")) {
    char line[128];
    while (std::fgets(line, sizeof(line), f)) {
      unsigned long long kilobytes = 0;
      if (std::sscanf(line, "MemTotal: %llu", &kilobytes) == 1) {
        total = kilobytes << 10;
      } else if (std::sscanf(line, "MemAvailable: %llu", &kilobytes) == 1) {
        available = kilobytes << 10;
      }
    }
    std::fclose(f);
  }
  if (total == 0) {
    return FALSE;
  }
  status->ullTotalPhys = status->ullTotalPageFile = total;
  status->ullAvailPhys = status->ullAvailPageFile = available;
  status->ullTotalVirtual = status->ullAvailVirtual = uint64_t(1) << (sizeof(void*) == 8 ? 38 : 31);
  status->ullAvailExtendedVirtual = 0;
  status->dwMemoryLoad = DWORD((total - available) * 100 / total);
  return TRUE;
}

BOOL GetModuleHandleExA(DWORD flags, LPCSTR nameOrAddress, HMODULE* library) {
  if ((flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) == 0) {
    *library = GetModuleHandleA(nameOrAddress);
    return *library != nullptr;
  }
  Dl_info info {};
  if (!dladdr(nameOrAddress, &info) || !info.dli_fname) {
    return FALSE;
  }
  *library = GetModuleHandleA(info.dli_fname);
  return *library != nullptr;
}

BOOL GetModuleHandleExW(DWORD flags, LPCWSTR nameOrAddress, HMODULE* library) {
  if ((flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) != 0) {
    return GetModuleHandleExA(flags, reinterpret_cast<LPCSTR>(nameOrAddress), library);
  }
  return GetModuleHandleExA(flags, narrow(nameOrAddress).c_str(), library);
}

// Opening files and links belongs to the app that hosts the runtime.
HINSTANCE ShellExecuteA(HWND, LPCSTR, LPCSTR, LPCSTR, LPCSTR, int) { return nullptr; }
HINSTANCE ShellExecuteW(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, int) { return nullptr; }
