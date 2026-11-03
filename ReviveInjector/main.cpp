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

// Expand "/args <file>": the file holds more arguments written as on a command line (UTF-8), so a
// shortcut can stay the same while the launcher rewrites what it starts.
std::vector<std::wstring> ExpandArguments(int argc, wchar_t* argv[])
{
	std::vector<std::wstring> args;
	for (int i = 0; i < argc; i++)
	{
		if (i == 0 || wcscmp(argv[i], L"/args") != 0 || i + 1 >= argc)
		{
			args.push_back(argv[i]);
			continue;
		}

		FILE* file = _wfopen(argv[++i], L"rb");
		if (!file)
		{
			LOG("Can't read argument file %ls\n", argv[i]);
			continue;
		}
		std::string bytes;
		char buffer[4096];
		size_t read;
		while ((read = fread(buffer, 1, sizeof(buffer), file)) > 0)
			bytes.append(buffer, read);
		fclose(file);
		if (bytes.compare(0, 3, "\xEF\xBB\xBF") == 0)
			bytes.erase(0, 3);
		for (char& c : bytes)
			if (c == '\r' || c == '\n') c = ' ';

		// CommandLineToArgvW parses its first token as a program name, so give it a placeholder.
		std::wstring line = L"x " + std::wstring_convert<std::codecvt_utf8<wchar_t>, wchar_t>().from_bytes(bytes);
		int count = 0;
		LPWSTR* parsed = CommandLineToArgvW(line.c_str(), &count);
		for (int j = 1; parsed && j < count; j++)
			args.push_back(parsed[j]);
		LocalFree(parsed);
	}
	return args;
}

// Connect to SteamVR as a background app, starting it if needed, and wait until the headset is
// connected, so the game doesn't start against a runtime that refuses it. Returns false on timeout.
bool ConnectToSteamVR(DWORD timeoutMs)
{
	ULONGLONG deadline = GetTickCount64() + timeoutMs;
	bool started = false;
	while (true)
	{
		vr::EVRInitError err = vr::VRInitError_None;
		vr::VR_Init(&err, vr::VRApplication_Background);
		if (err == vr::VRInitError_None)
		{
			if (vr::VRSystem()->IsTrackedDeviceConnected(vr::k_unTrackedDeviceIndex_Hmd))
				return true;
			vr::VR_Shutdown();
		}
		else if (err == vr::VRInitError_Init_NoServerForBackgroundApp && !started)
		{
			char runtime[MAX_PATH];
			uint32_t required = 0;
			if (vr::VR_GetRuntimePath(runtime, MAX_PATH, &required))
			{
				std::string startup = std::string(runtime) + "\\bin\\win64\\vrstartup.exe";
				LOG("Starting SteamVR\n");
				ShellExecuteA(NULL, "open", startup.c_str(), NULL, NULL, SW_SHOWMINNOACTIVE);
			}
			started = true;
		}

		if (GetTickCount64() > deadline)
		{
			LOG("No headset connected to SteamVR after %lu seconds (%s), starting the game anyway\n",
				timeoutMs / 1000, vr::VR_GetVRInitErrorAsEnglishDescription(err));
			return false;
		}
		Sleep(500);
	}
}

// Steam tells a game it starts which app it is. For a non-Steam shortcut the app id is the top 32
// bits of SteamGameId, and SteamVR knows the game as "steam.app.<id>".
std::string GetSteamAppKey()
{
	char gameId[32];
	if (!GetEnvironmentVariableA("SteamGameId", gameId, sizeof(gameId)))
		return "";
	unsigned long long id = _strtoui64(gameId, nullptr, 10);
	if (id >> 32)
		id >>= 32;
	return id ? "steam.app." + std::to_string(id) : "";
}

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

	std::vector<std::wstring> expanded = ExpandArguments(argc, argv);
	std::vector<wchar_t*> expandedPtrs;
	for (std::wstring& arg : expanded)
		expandedPtrs.push_back(&arg[0]);
	argc = (int)expandedPtrs.size();
	argv = expandedPtrs.data();

	if (argc == 3 && wcscmp(argv[1], L"/register") == 0)
	{
		// Register a SteamVR application manifest so its games show up in SteamVR's own library and
		// SteamVR starts them itself. Removing it first makes SteamVR read an updated file again.
		std::string manifest = std::wstring_convert<std::codecvt_utf8<wchar_t>, wchar_t>().to_bytes(argv[2]);
		vr::EVRInitError err;
		vr::VR_Init(&err, vr::VRApplication_Utility);
		if (err != vr::VRInitError_None)
		{
			LOG("Can't reach SteamVR to register %s: %s\n", manifest.c_str(), vr::VR_GetVRInitErrorAsEnglishDescription(err));
			return -1;
		}
		vr::VRApplications()->RemoveApplicationManifest(manifest.c_str());
		vr::EVRApplicationError error = vr::VRApplications()->AddApplicationManifest(manifest.c_str(), false);
		LOG("Registered %s with SteamVR: %s\n", manifest.c_str(), vr::VRApplications()->GetApplicationsErrorNameFromEnum(error));
		vr::VR_Shutdown();
		return error == vr::VRApplicationError_None ? 0 : -1;
	}

	char moduleDir[MAX_PATH];
	GetModuleFileNameA(NULL, moduleDir, MAX_PATH);
	PathRemoveFileSpecA(moduleDir);

	bool debug = false;
	bool wait = false;
	bool native = false;
	bool metaCompat = false;
	bool steamvr = false;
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
		else if (wcscmp(argv[i], L"/appkey") == 0 && i + 1 < argc)
		{
			// The SteamVR app key to identify the game as, for launches from SteamVR's own library.
			appKey = std::wstring_convert<std::codecvt_utf8<wchar_t>, wchar_t>().to_bytes(argv[++i]);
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
		else if (wcscmp(argv[i], L"/native") == 0)
		{
			// The game already speaks OpenXR: start it as is, without the translation layer.
			native = true;
		}
		else if (wcscmp(argv[i], L"/metacompat") == 0)
		{
			// The game uses Meta's Unity plugin, which turns itself off on other runtimes.
			metaCompat = true;
		}
		else if (wcscmp(argv[i], L"/runtime") == 0 && i + 1 < argc)
		{
			// Point only this game at the given OpenXR runtime; the system default is left alone.
			std::wstring manifest;
			steamvr = _wcsicmp(argv[i + 1], L"steamvr") == 0;
			if (!GetRuntimeManifest(argv[++i], manifest))
				return -1;
			SetEnvironmentVariable(L"XR_RUNTIME_JSON", manifest.c_str());
			LOG("Using OpenXR runtime: %ls\n", manifest.c_str());

			// Virtual Desktop registers a layer for every OpenXR app that adapts Meta's plugin to its
			// own runtime. It has no business in a game running on another runtime.
			if (!wcsstr(manifest.c_str(), L"Virtual Desktop"))
				SetEnvironmentVariable(L"DISABLE_XR_APILAYER_VIRTUALDESKTOP_OCULUS_COMPATIBILITY", L"1");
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

	if (dlls.empty() && !native)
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

	// With SteamVR, make sure it runs and the headset is connected before the game starts looking
	// for it, then start the game paused so SteamVR can be told which app it is before it connects.
	// Without that, SteamVR waits about two seconds per OpenXR instance to find out.
	bool connected = steamvr && ConnectToSteamVR(90000);
	if (appKey.empty())
		appKey = GetSteamAppKey();

	std::vector<wchar_t> commandBuffer(commandLine.begin(), commandLine.end());
	commandBuffer.push_back(L'\0');
	DWORD flags = CREATE_SUSPENDED | (debug ? DEBUG_ONLY_THIS_PROCESS : 0);
	BOOL created = native ?
		CreateProcess(executable.c_str(), commandBuffer.data(), NULL, NULL, FALSE, flags,
			NULL, workingDir.empty() ? NULL : workingDir.c_str(), &si, &pi) :
		DetourCreateProcessWithDlls(executable.c_str(), commandBuffer.data(), NULL, NULL, FALSE, flags,
			NULL, workingDir.empty() ? NULL : workingDir.c_str(), &si, &pi,
			(DWORD)dlls.size(), dlls.c_str(), NULL);
	if (!created)
	{
		LOG("Failed to create process\n");
		if (connected)
			vr::VR_Shutdown();
		return -1;
	}

	int previousMetaCompat = -1;
	if (connected)
	{
		if (!appKey.empty() && vr::VRApplications()->IdentifyApplication(pi.dwProcessId, appKey.c_str()) == vr::VRApplicationError_None)
			LOG("Identified application as: %s\n", appKey.c_str());

		if (metaCompat)
		{
			// Only while this game runs: SteamVR's "Meta Plugin Compatibility" set to Always (2).
			// Automatic (1) never engages here: one of its conditions is only met when SteamVR is the
			// system's default OpenXR runtime, and this game reaches SteamVR through XR_RUNTIME_JSON.
			vr::EVRSettingsError settingsError;
			int current = vr::VRSettings()->GetInt32("openxr", "metaUnityPluginCompatibility", &settingsError);
			if (settingsError == vr::VRSettingsError_None && current != 2)
			{
				vr::VRSettings()->SetInt32("openxr", "metaUnityPluginCompatibility", 2, &settingsError);
				if (settingsError == vr::VRSettingsError_None)
				{
					previousMetaCompat = current;
					LOG("Turned on SteamVR's Meta plugin compatibility for this game\n");
				}
			}
		}
		vr::VR_Shutdown();
	}

	if (debug)
	{
		if (!DebugActiveProcessStop(pi.dwProcessId))
		{
			LOG("Failed to stop debugging\n");
			return -1;
		}
	}

	if (ResumeThread(pi.hThread) == -1)
	{
		LOG("Failed to resume process\n");
		return -1;
	}

	LOG(native ? "Started without injection\n" : "Succesfully injected!\n");

	// Revive's own launches identify the game after it starts; without SteamVR prepared above, do it here.
	if (!connected && !appKey.empty())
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
	if (wait || previousMetaCompat >= 0)
	{
		WaitForSingleObject(pi.hProcess, INFINITE);
		GetExitCodeProcess(pi.hProcess, &exitCode);
		LOG("Game exited with code %lu\n", exitCode);
	}

	if (previousMetaCompat >= 0)
	{
		// Put the user's setting back. If SteamVR has already closed, the change stays until next time.
		vr::EVRInitError err;
		vr::VR_Init(&err, vr::VRApplication_Background);
		if (err == vr::VRInitError_None)
		{
			vr::VRSettings()->SetInt32("openxr", "metaUnityPluginCompatibility", previousMetaCompat);
			vr::VR_Shutdown();
			LOG("Restored SteamVR's Meta plugin compatibility setting\n");
		}
		else
		{
			LOG("SteamVR closed before the Meta plugin compatibility setting could be restored\n");
		}
	}
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return (int)exitCode;
}
