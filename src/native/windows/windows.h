#pragma once

// The part of the Windows API that the runtime uses, for Android and Linux.
// Types and COM macros come from DXVK's native headers. The functions here are implemented in windows_native.cpp.

#include_next <windows.h>

#include "windows_keys.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <strings.h>

#define MAX_PATH 4096
#define _MAX_PATH MAX_PATH
#define CP_ACP 0
#define CP_UTF8 65001
#define MB_ERR_INVALID_CHARS 8
#define INFINITE 0xFFFFFFFFu
#define INVALID_HANDLE_VALUE reinterpret_cast<HANDLE>(intptr_t(-1))
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#define ERROR_SUCCESS 0
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_INSUFFICIENT_BUFFER 122
#define ERROR_ALREADY_EXISTS 183
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_READ_ATTRIBUTES 0x80
#define FILE_SHARE_READ 1
#define FILE_SHARE_WRITE 2
#define FILE_SHARE_DELETE 4
#define OPEN_EXISTING 3
#define FILE_ATTRIBUTE_NORMAL 0x80
#define FILE_NAME_NORMALIZED 0
#define VOLUME_NAME_DOS 0
#define GWLP_HINSTANCE (-6)
#define WM_QUIT 0x0012
#define WM_DESTROY 0x0002
#define WM_CLOSE 0x0010
#define SMTO_BLOCK 1
#define MB_OK 0
#define MB_ICONERROR 0x10
#define MB_ICONWARNING 0x30
#define CCHDEVICENAME 32
#define CCHFORMNAME 32
#define MONITORINFOF_PRIMARY 1
#define ENUM_CURRENT_SETTINGS 0xFFFFFFFFu
#define DISP_CHANGE_SUCCESSFUL 0
#define DM_BITSPERPEL 0x00040000
#define DM_PELSWIDTH 0x00080000
#define DM_PELSHEIGHT 0x00100000
#define DM_DISPLAYFREQUENCY 0x00400000
#define CDS_FULLSCREEN 4

#ifndef __forceinline
#define __forceinline inline __attribute__((always_inline))
#endif
#ifndef __declspec
#define __declspec(x)
#endif
#define APIENTRY
#define CALLBACK
#define NTAPI
#define _TRUNCATE (size_t(-1))

typedef uintptr_t WPARAM;
typedef intptr_t LPARAM;
typedef intptr_t LRESULT;
typedef intptr_t (*FARPROC)();
typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef struct tagMSG { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef struct tagMONITORINFO { DWORD cbSize; RECT rcMonitor; RECT rcWork; DWORD dwFlags; } MONITORINFO, *LPMONITORINFO;
typedef struct tagMONITORINFOEXW : tagMONITORINFO { WCHAR szDevice[CCHDEVICENAME]; } MONITORINFOEXW;
typedef struct _devicemodeW { WCHAR dmDeviceName[CCHDEVICENAME]; WORD dmSize; DWORD dmFields; DWORD dmBitsPerPel; DWORD dmPelsWidth; DWORD dmPelsHeight; DWORD dmDisplayFlags; DWORD dmDisplayFrequency; } DEVMODEW;

/** What the host tells about its picture. Everything that asks for a window's size or the monitor gets this. */
struct NativeDisplay { uint32_t width, height, refreshRate; };
void setNativeDisplay(const NativeDisplay& display);

DWORD GetLastError();
void SetLastError(DWORD error);
DWORD GetCurrentThreadId();
DWORD GetCurrentProcessId();
void Sleep(DWORD milliseconds);
DWORD GetTickCount();
#define YieldProcessor() __builtin_arm_yield()

int MultiByteToWideChar(UINT codePage, DWORD flags, LPCSTR from, int fromBytes, LPWSTR to, int toChars);
int WideCharToMultiByte(UINT codePage, DWORD flags, LPCWSTR from, int fromChars, LPSTR to, int toBytes, LPCSTR unknown, BOOL* usedUnknown);

DWORD GetEnvironmentVariableA(LPCSTR name, LPSTR value, DWORD size);
DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR value, DWORD size);
BOOL SetEnvironmentVariableA(LPCSTR name, LPCSTR value);
BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value);

HMODULE LoadLibraryA(LPCSTR name);
HMODULE LoadLibraryW(LPCWSTR name);
BOOL FreeLibrary(HMODULE library);
FARPROC GetProcAddress(HMODULE library, LPCSTR name);
HMODULE GetModuleHandleA(LPCSTR name);
HMODULE GetModuleHandleW(LPCWSTR name);
#define GetModuleHandle GetModuleHandleA
#define LoadLibrary LoadLibraryA
DWORD GetModuleFileNameA(HMODULE library, LPSTR path, DWORD size);
DWORD GetModuleFileNameW(HMODULE library, LPWSTR path, DWORD size);

BOOL GetMonitorInfoW(HMONITOR monitor, LPMONITORINFO info);
BOOL EnumDisplaySettingsW(LPCWSTR device, DWORD mode, DEVMODEW* settings);
LONG ChangeDisplaySettingsExW(LPCWSTR device, DEVMODEW* settings, HWND window, DWORD flags, void* param);
BOOL GetClientRect(HWND window, RECT* rect);
BOOL GetWindowRect(HWND window, RECT* rect);
BOOL IsWindow(HWND window);
LONG_PTR GetWindowLongPtr(HWND window, int index);
BOOL AllocateLocallyUniqueId(LUID* luid);
int MessageBoxA(HWND window, LPCSTR text, LPCSTR title, UINT type);
void OutputDebugStringA(LPCSTR text);
BOOL IsDebuggerPresent();

#define FILE_APPEND_DATA 4
#define OPEN_ALWAYS 4
#define CREATE_ALWAYS 2
#define MOVEFILE_REPLACE_EXISTING 1
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define ERROR_SHARING_VIOLATION 32
#define ERROR_TIMEOUT 1460
#define MONITOR_DEFAULTTOPRIMARY 1
#define PROCESS_QUERY_INFORMATION 0x400
#define PROCESS_VM_READ 0x10

HMONITOR MonitorFromPoint(POINT point, DWORD flags);
typedef BOOL (*MONITORENUMPROC)(HMONITOR, HDC, RECT*, LPARAM);
BOOL EnumDisplayMonitors(HDC, const RECT*, MONITORENUMPROC callback, LPARAM parameter);

// Handles exist only for files. std::filesystem::path holds char here, so the W functions take that as well.
HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD share, SECURITY_ATTRIBUTES* security, DWORD mode, DWORD flags, HANDLE);
HANDLE CreateFileW(LPCWSTR path, DWORD access, DWORD share, SECURITY_ATTRIBUTES* security, DWORD mode, DWORD flags, HANDLE);
inline HANDLE CreateFileW(LPCSTR path, DWORD access, DWORD share, SECURITY_ATTRIBUTES* security, DWORD mode, DWORD flags, HANDLE h) {
  return CreateFileA(path, access, share, security, mode, flags, h);
}
BOOL WriteFile(HANDLE file, const void* data, DWORD bytes, DWORD* written, void* overlapped);
BOOL CloseHandle(HANDLE handle);
DWORD GetFinalPathNameByHandleW(HANDLE file, LPWSTR path, DWORD size, DWORD flags);
DWORD GetFileAttributesA(LPCSTR path);
DWORD GetFileAttributesW(LPCWSTR path);
inline DWORD GetFileAttributesW(LPCSTR path) { return GetFileAttributesA(path); }
BOOL MoveFileExA(LPCSTR from, LPCSTR to, DWORD flags);
BOOL MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags);
inline BOOL MoveFileExW(LPCSTR from, LPCSTR to, DWORD flags) { return MoveFileExA(from, to, flags); }

#define OutputDebugString OutputDebugStringA
BOOL GetFileSizeEx(HANDLE file, LARGE_INTEGER* size);
BOOL DeleteFileA(LPCSTR path);
BOOL DeleteFileW(LPCWSTR path);
inline BOOL DeleteFileW(LPCSTR path) { return DeleteFileA(path); }

template<size_t N, typename... Args>
int sprintf_s(char (&to)[N], const char* format, Args... args) {
  return std::snprintf(to, N, format, args...);
}
template<typename... Args>
int sprintf_s(char* to, size_t size, const char* format, Args... args) {
  return std::snprintf(to, size, format, args...);
}

BOOL CreateDirectoryA(LPCSTR path, SECURITY_ATTRIBUTES* security);
BOOL CreateDirectoryW(LPCWSTR path, SECURITY_ATTRIBUTES* security);
BOOL PathRemoveFileSpecW(LPWSTR path);
[[noreturn]] void ExitProcess(UINT code);
BOOL TerminateProcess(HANDLE process, UINT code);
HANDLE GetCurrentProcess();

typedef struct _MEMORYSTATUSEX { DWORD dwLength; DWORD dwMemoryLoad; uint64_t ullTotalPhys, ullAvailPhys, ullTotalPageFile, ullAvailPageFile, ullTotalVirtual, ullAvailVirtual, ullAvailExtendedVirtual; } MEMORYSTATUSEX;
BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX* status);
#define GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT 2
#define GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS 4
BOOL GetModuleHandleExW(DWORD flags, LPCWSTR nameOrAddress, HMODULE* library);
BOOL GetModuleHandleExA(DWORD flags, LPCSTR nameOrAddress, HMODULE* library);
#define SW_SHOWNORMAL 1
HINSTANCE ShellExecuteA(HWND window, LPCSTR verb, LPCSTR file, LPCSTR parameters, LPCSTR folder, int show);
HINSTANCE ShellExecuteW(HWND window, LPCWSTR verb, LPCWSTR file, LPCWSTR parameters, LPCWSTR folder, int show);
#define GetModuleHandleEx GetModuleHandleExA
typedef LPCSTR LPCTSTR;
typedef CHAR TCHAR;
