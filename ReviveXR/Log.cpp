#include "Log.h"

#include <Windows.h>
#include <Shlobj.h>
#include <Shlwapi.h>
#include <stdarg.h>
#include <stdio.h>
#include <mutex>

// Errors can repeat every frame, so stop writing once the log is this long.
static const int s_MaxLines = 500;

static std::mutex s_LogMutex;
static FILE* s_LogFile = nullptr;
static int s_Lines = 0;

static FILE* OpenLog()
{
	WCHAR path[MAX_PATH];
	if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, path)))
		return nullptr;

	wcsncat_s(path, L"\\Revive", _TRUNCATE);
	if (!PathFileExistsW(path) && !CreateDirectoryW(path, NULL))
		return nullptr;

	wcsncat_s(path, L"\\ReviveXR.txt", _TRUNCATE);
	FILE* file = _wfsopen(path, L"w", _SH_DENYWR);
	if (!file)
		return nullptr;

	char exe[MAX_PATH];
	GetModuleFileNameA(NULL, exe, MAX_PATH);
	fprintf(file, "ReviveXR loaded into %s (pid %lu)\n", exe, GetCurrentProcessId());
	return file;
}

void RevLog(const char* format, ...)
{
	std::lock_guard<std::mutex> lk(s_LogMutex);
	if (s_Lines >= s_MaxLines)
		return;

	if (!s_LogFile)
		s_LogFile = OpenLog();
	if (!s_LogFile)
		return;

	SYSTEMTIME time;
	GetLocalTime(&time);
	fprintf(s_LogFile, "%02d:%02d:%02d.%03d ", time.wHour, time.wMinute, time.wSecond, time.wMilliseconds);

	va_list args;
	va_start(args, format);
	vfprintf(s_LogFile, format, args);
	va_end(args);

	fputc('\n', s_LogFile);
	if (++s_Lines == s_MaxLines)
		fputs("(log limit reached, further messages dropped)\n", s_LogFile);
	fflush(s_LogFile);
}
