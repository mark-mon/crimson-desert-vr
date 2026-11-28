#pragma once
// Linux preview shim: just enough Win32 for vrkit_menu_core / vrkit_options.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <string>
typedef uint32_t DWORD; typedef uint64_t ULONGLONG; typedef int64_t LONGLONG; typedef int BOOL; typedef unsigned int UINT;
typedef union { struct { DWORD LowPart; int32_t HighPart; }; LONGLONG QuadPart; } LARGE_INTEGER;
#define MAX_PATH 260
#define CP_UTF8 65001
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define WINAPI
inline BOOL QueryUnbiasedInterruptTime(ULONGLONG* t) { timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); extern double g_fakeTime; *t = (ULONGLONG)(g_fakeTime * 1e7); return 1; }
inline UINT GetWindowsDirectoryW(wchar_t* b, UINT n) { wcscpy(b, L"/nonexistent"); return 12; }
inline DWORD GetFileAttributesW(const wchar_t*) { return INVALID_FILE_ATTRIBUTES; }
inline int WideCharToMultiByte(UINT, DWORD, const wchar_t* w, int, char* o, int n, const char*, BOOL*) { size_t k = wcstombs(o, w, n); return (int)k; }
inline void OutputDebugStringA(const char* s) { fputs(s, stderr); }
inline FILE* _wfopen(const wchar_t*, const wchar_t*) { return nullptr; }
