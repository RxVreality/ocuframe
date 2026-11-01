#pragma once

// Plain-text log at %LOCALAPPDATA%\Revive\ReviveXR.txt so a launch can be diagnosed
// without a debugger attached. Each process overwrites the file when it starts.
void RevLog(const char* format, ...);
