# OcuFrame

OcuFrame runs Meta PC games (the old Oculus Rift store) on the Steam Frame through SteamVR. It's a fork of [Revive](https://github.com/LibreVR/Revive) by LibreVR, whose OpenXR mode doesn't start games on current SteamVR.

Revive does the real work of translating the Oculus SDK to OpenXR. OcuFrame fixes what broke on the Frame and adds a launcher that puts the games in your Steam library.

It runs on Windows. It's only been tried on one PC and one Frame, and there's no installer, just a zip.

## How it differs from Revive

| | Revive 3.2.0 | OcuFrame |
|---|---|---|
| OpenXR mode on current SteamVR | Asks for OpenXR 1.1, SteamVR refuses, the game doesn't start | Asks for 1.0 |
| Steam Frame controllers | No bindings | Bound like SteamVR's own Touch-to-Frame layout. A button SteamVR rejects gets dropped on its own |
| Which runtime the game uses | Your system default | SteamVR, for that game only. Your default (Virtual Desktop, Meta Link) is left alone |
| Where you start games | Revive tab in the SteamVR dashboard | Steam library shortcuts with the same picture Meta's library shows, which the Frame can see |
| Unreal Engine games | Launches the stub, which starts the real game where the injector can't reach it | Launches the `-Shipping.exe` directly |
| Unity OpenXR games (Beat Saber, BONELAB) | Injected anyway | Started on SteamVR with nothing injected |
| Games with Meta's `OVRPlugin` | The plugin turns itself and its input off on non-Meta runtimes | SteamVR's Meta plugin compatibility is set to Always while the game runs, then restored |
| Per-game settings | None | Render scale in `profiles.json`. Refresh rate is there too but doesn't work yet |
| Picture formats SteamVR lacks | The game quits (cube maps) or shows black (R11G11B10 HDR images) | Cube maps get a stand-in the game can draw into, and R11G11B10 images are converted for SteamVR each frame |
| Logs | None from the OpenXR mode | `ReviveXR.txt`, with what SteamVR reported and any failed OpenXR call |
| Install | Installer, dashboard, auto-update | Unzip and double-click one script, or build it yourself |
| Other headsets | Vive, Index, WMR and more | Only tried on the Frame |
| OpenVR mode | Yes | Still built, but untested. Everything here goes through OpenXR |

In size, OcuFrame is a small change. It adds about 2,200 lines to Revive's roughly 17,000 and changes about 100 of Revive's own, so around 88% of the code is untouched Revive. About half of the new lines are the launcher, the Steam sync and a few helper scripts. The rest are the fixes inside Revive listed above.

The reasons behind each change are in [OcuFrame/README.md](OcuFrame/README.md).

You still need Meta's PC app (Meta Horizon Link) installed and signed in, since it checks you own the games. You don't need a Meta headset, and you don't need Revive installed. I haven't tried with both installed.

## What I've tried

| Game | Result |
|---|---|
| Lone Echo | Plays on the Frame |
| Vader Immortal: Episode III | Picture, head tracking and controllers work |
| Beat Saber | Works from the Frame's Steam library |
| BONELAB | Ran for six minutes, started straight on SteamVR |
| Lone Echo II | Plays on the Frame |
| Stormland | Picture and sound work. Its 360° loading backdrop isn't shown |

Everything else in your Meta library gets added to Steam too, but I haven't played it. If you try something, an issue saying whether it worked would help.

## What you need

- Windows, a Steam Frame and SteamVR (I've used SteamVR 2.18.4)
- Meta Horizon Link installed and signed in, with your games installed through it. Skip the headset setup when it asks
- To build it yourself instead of downloading: Visual Studio 2022 or its Build Tools with the C++ workload, and Git

## Install

### Download

1. Download `OcuFrame-<version>.zip` from the [latest release](https://github.com/RxVreality/ocuframe/releases/latest).
2. Make a folder, for example `C:\OcuFrame`, and unzip into it. You get a `bin` folder with the programs and an `ocuframe` folder with the launcher.
3. Double-click `ocuframe\OcuFrame\Update Games.vbs`. It finds your installed Meta games and adds them to your Steam library. It asks before restarting Steam to save them.

Windows may warn that the file came from the internet, since it isn't signed. If you'd rather not run it, build it yourself as below.

### Build it yourself

Make an empty folder, for example `C:\OcuFrame`, and clone into it:

```
cd C:\OcuFrame
git clone https://github.com/RxVreality/ocuframe.git
powershell -ExecutionPolicy Bypass -File ocuframe\OcuFrame\build.ps1
```

The build fetches vcpkg and the Oculus SDK headers itself. The first one takes a while because vcpkg compiles its libraries. You end up with:

```
C:\OcuFrame\
  ocuframe\   the source (this repo)
  vcpkg\      fetched by the build
  bin\        the built programs and each game's launch settings
```

Then add your games to Steam. Close Steam first, because it rewrites its shortcuts file when it exits:

```
powershell -ExecutionPolicy Bypass -File ocuframe\OcuFrame\launcher\ocuframe.ps1 steam-sync
powershell -ExecutionPolicy Bypass -File ocuframe\OcuFrame\launcher\ocuframe.ps1 steam-sync -Apply
```

The first line only lists what it would add. The second writes it, to the Steam account that's signed in (or was most recently). Start Steam and the games are in your library. Launching one starts SteamVR if needed and waits for the headset.

## Using it

After you install or remove a Meta game, double-click `ocuframe\OcuFrame\Update Games.vbs`. It shows what it found in popups and asks before restarting Steam. A desktop shortcut to it is handy.

Each game's covers in Steam come from the pictures Meta's app downloads with the game. Steam's tall library cover uses Meta's wide library picture across the middle. Covers you've set yourself in Steam are left alone. The update icon refreshes them too, and so does `ocuframe.ps1 covers`, which is fine to run while Steam is open. Steam shows new covers after it restarts.

You can also start games from a terminal:

```
powershell -ExecutionPolicy Bypass -File ocuframe\OcuFrame\launcher\ocuframe.ps1 list
powershell -ExecutionPolicy Bypass -File ocuframe\OcuFrame\launcher\ocuframe.ps1 launch "lone echo"
```

Per-game render scale goes in `OcuFrame\launcher\profiles.json`. The fields are in [OcuFrame/README.md](OcuFrame/README.md#per-game-profiles).

## Known problems

- Starting a game from the Frame can pop up "Remote Play disconnected" and "Gamepad virtual controllers disconnected". Steam treats non-Steam shortcuts as Remote Play games. The game keeps running.
- SteamVR's Frame controller profile doesn't expose the thumb rest, so a resting thumb can read as a thumbs-up in games that show your hands.
- 360° backdrops that some games show while loading (cube map layers) aren't shown, because SteamVR has no cube layers. You see black behind the loading screen instead.
- `refreshHz` does nothing yet, because SteamVR only offers the game its current rate. Set the refresh rate in SteamVR.
- A newly installed Meta game sometimes fails its ownership check the first time. Revive's [troubleshooting page](https://github.com/LibreVR/Revive/wiki/Troubleshooting) covers it, or reboot.

Attach these two logs to any issue:

- `%LOCALAPPDATA%\Revive\ReviveInjector.txt`, how the game was started
- `%LOCALAPPDATA%\Revive\ReviveXR.txt`, what SteamVR reported

## Removing it

It doesn't install drivers or touch the registry. What it changes is your Steam shortcuts file, plus SteamVR's Meta plugin compatibility setting while a game is running.

1. Remove the games it added from Steam: right-click one, Manage, Remove non-Steam game shortcut. Or put back the backup of your shortcuts file from before the first sync, in `Steam\userdata\<your id>\config`, ending in `.ocuframe-<date>.bak`.
2. Delete `C:\OcuFrame`.

## License and credits

MIT, the same as Revive. See [LICENSE](LICENSE).

- Revive by [LibreVR](https://github.com/LibreVR/Revive), which this is built on
- Most of the code was written with Claude (Anthropic's AI) working with me
