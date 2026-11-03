#include <string>
#include <codecvt>
#include <vector>

#include <Windows.h>
#include <stdio.h>
#include <string.h>
#include <Shlobj.h>
#include <Shlwapi.h>
#include <openvr.h>
#include <detours/detours.h>

extern FILE* g_LogFile;
#define LOG(x, ...) if (g_LogFile) fprintf(g_LogFile, x, __VA_ARGS__); \
					printf(x, __VA_ARGS__); \
					fflush(g_LogFile);

FILE* g_LogFile = NULL;

std::wstring QuoteArgument(const wchar_t* argument)
{
	if (*argument && !wcspbrk(argument, L" \t"))
		return argument;
	return L"\"" + std::wstring(argument) + L"\"";
}

// Resolve the OpenXR runtime manifest for the "/runtime" option: "steamvr" or a path to a runtime .json.
bool GetRuntimeManifest(const wchar_t* runtime, std::wstring& outManifest)
{
	if (_wcsicmp(runtime, L"steamvr") == 0)
	{
		char steamvr[MAX_PATH];
		uint32_t required = 0;
		if (!vr::VR_GetRuntimePath(steamvr, MAX_PATH, &required))
		{
			LOG("SteamVR runtime not found\n");
			return false;
		}
		outManifest = std::wstring_convert<std::codecvt_utf8<wchar_t>, wchar_t>().from_bytes(steamvr) + L"\\steamxr_win64.json";
	}
	else
	{
		outManifest = runtime;
	}

	if (!PathFileExists(outManifest.c_str()))
	{
		LOG("OpenXR runtime manifest not found: %ls\n", outManifest.c_str());
		return false;
	}
	return true;
}

bool GetOculusBasePath(PWCHAR path, DWORD length)
{
	LONG error = ERROR_SUCCESS;

	HKEY oculusKey;
	error = RegOpenKeyEx(HKEY_LOCAL_MACHINE, L"Software\\Oculus VR, LLC\\Oculus", 0, KEY_READ | KEY_WOW64_32KEY, &oculusKey);
	if (error != ERROR_SUCCESS)
	{
		LOG("Unable to open Oculus key.");
		return false;
	}
	error = RegQueryValueEx(oculusKey, L"Base", NULL, NULL, (PBYTE)path, &length);
	if (error != ERROR_SUCCESS)
	{
		LOG("Unable to read Base path.");
		return false;
	}
	RegCloseKey(oculusKey);

	return true;
}

bool GetLibraryPath(PWCHAR path, DWORD length, PWCHAR guid)
{
	LONG error = ERROR_SUCCESS;

	// Open the libraries key
	WCHAR keyPath[MAX_PATH] = { L"Software\\Oculus VR, LLC\\Oculus\\Libraries\\" };
	HKEY oculusKey;

	// Open the library key
	wcsncat(keyPath, guid, MAX_PATH);
	error = RegOpenKeyExW(HKEY_CURRENT_USER, keyPath, 0, KEY_READ, &oculusKey);
	if (error != ERROR_SUCCESS)
	{
		LOG("Unable to open Library path key.");
		return false;
	}

	// Get the volume path to this library
	DWORD pathSize;
	error = RegQueryValueExW(oculusKey, L"Path", NULL, NULL, NULL, &pathSize);
	PWCHAR volumePath = (PWCHAR)malloc(pathSize);
	error = RegQueryValueExW(oculusKey, L"Path", NULL, NULL, (PBYTE)volumePath, &pathSize);
	RegCloseKey(oculusKey);
	if (error != ERROR_SUCCESS)
	{
		free(volumePath);
		LOG("Unable to read Library path.");
		return false;
	}

	// Resolve the volume path to a mount point
	DWORD total;
	WCHAR volume[50] = { L'\0' };
	wcsncpy(volume, volumePath, 49);
	GetVolumePathNamesForVolumeNameW(volume, path, length, &total);
	wcsncat(path, volumePath + 49, MAX_PATH);
	free(volumePath);

	return true;
}

bool GetDefaultLibraryPath(PWCHAR path, DWORD length)
{
	LONG error = ERROR_SUCCESS;

	// Open the libraries key
	WCHAR keyPath[MAX_PATH] = { L"Software\\Oculus VR, LLC\\Oculus\\Libraries\\" };
	HKEY oculusKey;
	error = RegOpenKeyExW(HKEY_CURRENT_USER, keyPath, 0, KEY_READ, &oculusKey);
	if (error != ERROR_SUCCESS)
	{
		LOG("Unable to open Libraries key.");
		return false;
	}

	// Get the default library
	WCHAR guid[40] = { L'\0' };
	DWORD guidSize = sizeof(guid);
	error = RegQueryValueExW(oculusKey, L"DefaultLibrary", NULL, NULL, (PBYTE)guid, &guidSize);
	RegCloseKey(oculusKey);
	if (error != ERROR_SUCCESS)
	{
		LOG("Unable to read DefaultLibrary guid.");
		return false;
	}

	// Open the default library key
	wcsncat(keyPath, guid, MAX_PATH);
	error = RegOpenKeyExW(HKEY_CURRENT_USER, keyPath, 0, KEY_READ, &oculusKey);
	if (error != ERROR_SUCCESS)
	{
		LOG("Unable to open Library path key.");
		return false;
	}

	// Get the volume path to this library
	DWORD pathSize;
	error = RegQueryValueExW(oculusKey, L"Path", NULL, NULL, NULL, &pathSize);
	PWCHAR volumePath = (PWCHAR)malloc(pathSize);
	error = RegQueryValueExW(oculusKey, L"Path", NULL, NULL, (PBYTE)volumePath, &pathSize);
	RegCloseKey(oculusKey);
	if (error != ERROR_SUCCESS)
	{
		free(volumePath);
		LOG("Unable to read Library path.");
		return false;
	}

	// Resolve the volume path to a mount point
	DWORD total;
	WCHAR volume[50] = { L'\0' };
	wcsncpy(volume, volumePath, 49);
	GetVolumePathNamesForVolumeNameW(volume, path, length, &total);
	wcsncat(path, volumePath + 49, MAX_PATH);
	free(volumePath);

	return true;
}

class StringArray
{
public:
	void add(const std::string& str)
	{
		strings.push_back(str);
		ptrs.push_back(strings.back().c_str());
	}

	void clear()
	{
		strings.clear();
		ptrs.clear();
	}

	const char** c_str()
	{
		return ptrs.data();
	}

	bool empty()
	{
		return ptrs.empty();
	}

	size_t size()
	{
		return ptrs.size();
	}

private:
	std::vector<std::string> strings;
	std::vector<const char*> ptrs;
};

int wmain(int argc, wchar_t *argv[]) {
	if (argc < 2) {
		printf("usage: ReviveInjector.exe <executable path>\n");
		return -1;
	}

	WCHAR LogPath[MAX_PATH];
	if (SUCCEEDED(SHGetFolderPath(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, LogPath)))
	{
		wcsncat(LogPath, L"\\Revive", MAX_PATH);
		
		BOOL exists = PathFileExists(LogPath);
		if (!exists)
			exists = CreateDirectory(LogPath, NULL);

		wcsncat(LogPath, L"\\ReviveInjector.txt", MAX_PATH);
		if (exists)
			g_LogFile = _wfopen(LogPath, L"w");
	}

	LOG("Launched injector with: %ls\n", GetCommandLine());

	char moduleDir[MAX_PATH];
	GetModuleFileNameA(NULL, moduleDir, MAX_PATH);
	PathRemoveFileSpecA(moduleDir);

	bool debug = false;
	bool wait = false;
	StringArray dlls;
	std::string appKey;
	wchar_t path[MAX_PATH] = { 0 };
	std::wstring executable, arguments;
	for (int i = 1; i < argc; i++)
	{
		if (wcscmp(argv[i], L"/openxr") == 0)
		{
			dlls.add(moduleDir + std::string("\\LibReviveXR64.dll"));
		}
		else if (wcscmp(argv[i], L"/proxy") == 0)
		{
			dlls.add(moduleDir + std::string("\\LibOVRProxy64.dll"));
		}
		else if (wcscmp(argv[i], L"/app") == 0)
		{
			appKey = "revive.app." + std::wstring_convert<std::codecvt_utf8<wchar_t>, wchar_t>().to_bytes(argv[++i]);
		}
		else if (wcscmp(argv[i], L"/base") == 0)
		{
			if (!GetOculusBasePath(path, MAX_PATH))
				return -1;
		}
		else if (wcscmp(argv[i], L"/library") == 0)
		{
			if (!GetLibraryPath(path, MAX_PATH, argv[++i]))
			{
				if (!GetDefaultLibraryPath(path, MAX_PATH))
				{
					return -1;
				}
			}
			wcsncat(path, L"\\", MAX_PATH);
		}
		else if (wcscmp(argv[i], L"/debug") == 0)
		{
			debug = true;
		}
		else if (wcscmp(argv[i], L"/wait") == 0)
		{
			// Stay running until the game exits, so a launcher like Steam sees the game as running.
			wait = true;
		}
		else if (wcscmp(argv[i], L"/runtime") == 0 && i + 1 < argc)
		{
			// Point only this game at the given OpenXR runtime; the system default is left alone.
			std::wstring manifest;
			if (!GetRuntimeManifest(argv[++i], manifest))
				return -1;
			SetEnvironmentVariable(L"XR_RUNTIME_JSON", manifest.c_str());
			LOG("Using OpenXR runtime: %ls\n", manifest.c_str());
		}
		else if (wcscmp(argv[i], L"/refresh") == 0 && i + 1 < argc)
		{
			// Per-game profile, read by ReviveXR when the session starts.
			SetEnvironmentVariable(L"OCUFRAME_REFRESH_HZ", argv[++i]);
			LOG("Requested refresh rate: %ls Hz\n", argv[i]);
		}
		else if (wcscmp(argv[i], L"/scale") == 0 && i + 1 < argc)
		{
			SetEnvironmentVariable(L"OCUFRAME_RENDER_SCALE", argv[++i]);
			LOG("Requested render scale: %ls\n", argv[i]);
		}
		else if (executable.empty())
		{
			// The first other argument is the game, relative to /base or /library when given
			executable = std::wstring(path) + argv[i];
		}
		else
		{
			// Everything after it is passed on to the game
			arguments += L" ";
			arguments += QuoteArgument(argv[i]);
		}
	}

	if (executable.empty())
	{
		LOG("No executable given\n");
		return -1;
	}

	if (dlls.empty())
	{
		if (vr::VR_IsRuntimeInstalled())
		{
			dlls.add(moduleDir + std::string("\\openvr_api64.dll"));
			dlls.add(moduleDir + std::string("\\LibRevive64.dll"));
		}
		else
		{
			dlls.add(moduleDir + std::string("\\LibReviveXR64.dll"));
		}
	}
	
	// Quote the executable so paths with spaces reach the game as one argument
	std::wstring commandLine = QuoteArgument(executable.c_str()) + arguments;
	LOG("Command for injector is: %ls\n", commandLine.c_str());

	STARTUPINFO si;
	PROCESS_INFORMATION pi;
	ZeroMemory(&si, sizeof(si));
	si.cb = sizeof(si);
	ZeroMemory(&pi, sizeof(pi));

	// Run the game from its own folder
	std::wstring workingDir = executable;
	size_t separator = workingDir.find_last_of(L"\\/");
	workingDir = separator != std::wstring::npos ? workingDir.substr(0, separator) : L"";

	std::vector<wchar_t> commandBuffer(commandLine.begin(), commandLine.end());
	commandBuffer.push_back(L'\0');
	if (!DetourCreateProcessWithDlls(executable.c_str(), commandBuffer.data(), NULL, NULL, FALSE,
		debug ? CREATE_SUSPENDED | DEBUG_ONLY_THIS_PROCESS : 0,
		NULL, workingDir.empty() ? NULL : workingDir.c_str(), &si, &pi,
		(DWORD)dlls.size(), dlls.c_str(), NULL))
	{
		LOG("Failed to create process\n");
		return -1;
	}

	if (debug)
	{
		if (!DebugActiveProcessStop(pi.dwProcessId))
		{
			LOG("Failed to stop debugging\n");
			return -1;
		}

		if (ResumeThread(pi.hThread) == -1)
		{
			LOG("Failed to resume process\n");
			return -1;
		}
	}

	LOG("Succesfully injected!\n");

	if (!appKey.empty())
	{
		vr::EVRInitError err;
		vr::VR_Init(&err, vr::VRApplication_Utility);
		if (err == vr::VRInitError_None)
		{
			if (vr::VRApplications()->IdentifyApplication(pi.dwProcessId, appKey.c_str()) == vr::VRApplicationError_None)
				LOG("Identified application as: %s\n", appKey.c_str());
			vr::VR_Shutdown();
		}
	}

	DWORD exitCode = 0;
	if (wait)
	{
		WaitForSingleObject(pi.hProcess, INFINITE);
		GetExitCodeProcess(pi.hProcess, &exitCode);
		LOG("Game exited with code %lu\n", exitCode);
	}
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return (int)exitCode;
}
