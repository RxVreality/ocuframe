# OcuFrame

Play Meta PC (Oculus Rift) games on the Steam Frame. OcuFrame is a fork of Revive's OpenXR
backend (ReviveXR) plus a launcher that puts the games in your Steam library.

## How it works

- Every game starts through `ReviveInjector.exe` with SteamVR as its OpenXR runtime, for that game
  only (`XR_RUNTIME_JSON`). Your system's default OpenXR runtime is left alone.
- Games built on the old Oculus PC SDK (LibOVR) are translated to OpenXR by ReviveXR. The game draws
  straight into SteamVR's swapchain images, so frames aren't copied, and depth layers are passed on
  for SteamVR's reprojection.
- Unity games that already use Unity's OpenXR plugin (Beat Saber, Walkabout Mini Golf) start
  without the translation layer ("native" mode) and talk to SteamVR directly.
- Games built with Meta's Unity plugin (`OVRPlugin.dll`) switch that plugin, and its controller
  input, off on any runtime not named Oculus. For those, SteamVR's "Meta Plugin Compatibility" is
  set to Always while the game runs and put back when it exits.
- Before a game starts, SteamVR is started if needed and the launch waits for the headset. The game
  is then identified to SteamVR as its Steam shortcut, so SteamVR doesn't spend seconds guessing.
- Meta's purchase check still goes through the Meta Horizon Link app, which must be installed and
  signed in (its `OVRService` running). No Meta headset is needed.

## Changes from Revive 3.2.0

- Builds with Visual Studio 2022 and vcpkg manifest mode (`vcpkg.json`), no user-wide vcpkg setup.
- Requests OpenXR 1.0 explicitly. With current OpenXR headers Revive asked for 1.1, which SteamVR
  rejects, so no game could start.
- Steam Frame controllers are bound through their own profile
  (`/interaction_profiles/valve/frame_controller`) next to the Index profile, following SteamVR's
  Touch-to-Frame layout: left X is d-pad down, left Y the other d-pad directions, the menu button is
  View, and the thumb rest is bound to the Frame's own sensor, though SteamVR doesn't expose it yet
  (see Known limits). Any path SteamVR rejects is dropped and logged instead of losing all input.
- Per-game refresh rate (`XR_FB_display_refresh_rate`) and render scale.
- The game's own resolution setting (`pixelsPerDisplayPixel`) is honored, within the runtime's
  maximum texture size.
- The injector takes `/runtime steamvr`, `/refresh <Hz>`, `/scale <x>`, `/native` (no injection),
  `/metacompat`, `/args <file>` and `/wait` (stay running until the game exits, so Steam tracks it),
  quotes game paths with spaces, passes the game's launch parameters on, and has no console window.
  With `/runtime steamvr` it disables Virtual Desktop's Meta plugin layer, which only belongs with
  Virtual Desktop's runtime.
- Unreal games are launched on their real `-Shipping.exe`; their launcher stub would start the game
  as a child process the injector can't follow.
- A cube map swapchain, which SteamVR refuses ("Unsupported number of faces: 6"), becomes a plain
  Direct3D 11 cube texture the game can draw into. Cube layers were already left out on runtimes
  without them, so the game runs without that backdrop instead of quitting (Stormland).
- A Direct3D 11 eye image in a float format SteamVR doesn't offer (R11G11B10F) is no longer swapped
  for RGBA16F under the game. The game draws into textures in the format it asked for, and each commit
  draws that image into SteamVR's RGBA16F image with a small shader, alpha 1, in a separate device
  context state so the game's pipeline state is untouched. Swapping the format left Stormland black.
- Layers whose format has no alpha, and the bottom eye layer, are submitted without alpha blending.
- Logs failed OpenXR calls, the runtime, headset, render size and bindings, the swapchain formats the
  runtime offers, every Direct3D 11 swapchain the game asks for, views Direct3D 11 refuses, and for the
  first 20 seconds the colour the game drew and SteamVR got for each converted eye image.

## Build

```
powershell -ExecutionPolicy Bypass -File OcuFrame\build.ps1
```

Needs Visual Studio 2022 (or its Build Tools) with the C++ workload, and Git. The script clones
vcpkg next to the repository and downloads the Oculus SDK headers if they're missing, builds x64
Release, and installs the binaries to `..\bin`.

## Use

```
powershell -ExecutionPolicy Bypass -File OcuFrame\launcher\ocuframe.ps1 list
powershell -ExecutionPolicy Bypass -File OcuFrame\launcher\ocuframe.ps1 launch "red matter"
powershell -ExecutionPolicy Bypass -File OcuFrame\launcher\ocuframe.ps1 steam-sync
powershell -ExecutionPolicy Bypass -File OcuFrame\launcher\ocuframe.ps1 steam-sync -Apply
powershell -ExecutionPolicy Bypass -File OcuFrame\launcher\ocuframe.ps1 covers
```

After installing or removing Meta games, use the **Update OcuFrame Games** icon on the desktop
(`Update Games.vbs`). It has no console: popups say what it finds and ask before restarting Steam,
and details go to `..\bin\update-log.txt`.

Each game's launch is written to `..\bin\games\<id>.args` (by `install`, `launch` and `steam-sync`).
`steam-sync` adds each installed Meta game to Steam as a VR shortcut that runs the injector with that
file, so later changes to a game's settings only need `install`, not another Steam sync. Each one
gets Meta's store art from `CoreData\Software\StoreAssets` as its Steam covers. Steam's tall cover is
Meta's wide library tile across the middle of a 600x900 image, with each edge's colour fading out
above and below it. Covers OcuFrame made are listed with a hash in `..\bin\steam-art.txt`, so a sync
replaces only those (and the old square-over-blur covers) and keeps any you've set yourself.
`covers` refreshes them without touching the shortcuts, so Steam can stay open. The shortcuts must
keep their VR flag: SteamVR only knows a shortcut's app key with it, and without that key every
launch stalls about 2 seconds per OpenXR instance while SteamVR looks it up. Without `-Apply` it only shows the changes. With `-Apply` Steam must be closed. It
backs up `shortcuts.vdf` first and refuses to write unless it can reproduce the existing file byte
for byte, since that file also holds other apps' shortcuts. Its own entries are tagged `OcuFrame`.
A name already used by another shortcut or an installed Steam game gets " (Rift)" added. Run it
again after installing or removing Meta games; it updates its own entries and leaves the rest alone.

## Per-game profiles

`launcher\profiles.json` sets defaults and per-game overrides, keyed by the store id that `list`
shows:

| Field         | Meaning                                                    |
|---------------|------------------------------------------------------------|
| `name`        | Name in Steam (Meta's manifests don't carry one)           |
| `refreshHz`   | Closest refresh rate the headset offers is used            |
| `renderScale` | Multiplies the eye texture size (0.25 to 2.0)              |
| `hidden`      | Leave the entry out of `list` and Steam                    |
| `mode`        | `native` (no injection) or `revive`; detected if unset     |
| `metaCompat`  | Use SteamVR's Meta plugin compatibility; detected if unset |

The refresh default is 90 Hz, the rate these games were made for. SteamVR's own supersampling
setting still applies on top of the render scale.

## Tested

- Vader Immortal: Episode III (Unreal Engine 4, LibOVR 1.28) on the Steam Frame with SteamVR 2.18.4,
  2026-11-02: picture, head tracking and controllers working, 120 Hz at 2656x2656 per eye.
- Beat Saber (Unity OpenXR with Meta's plugin, native mode), launched from the Frame's Steam library,
  2026-11-02: controllers working once SteamVR's Meta Plugin Compatibility is set to Always for the
  game. Automatic never engages for OcuFrame games: one of its conditions is only met when SteamVR is
  the system's default OpenXR runtime.
- BONELAB (Unity OpenXR, no Meta plugin), launched from the Frame's Steam library, 2026-11-02: ran for
  six minutes on SteamVR directly; ReviveXR was never called, so it now uses native mode.
- Lone Echo (LibOVR, Direct3D 11) and Lone Echo II (LibOVR, Direct3D 12) play on the Frame.
- Stormland (LibOVR, Direct3D 11) on the Frame, 2026-11-28: picture and sound working once its cube
  map and R11G11B10F eye images were handled. Controllers not checked yet.

Known limits:

- SteamVR has no cube layers, so cube map backdrops (Stormland's loading screens) aren't shown.
- SteamVR's Frame controller profile has no thumb rest input, so the "thumb resting" gesture can't
  come from that sensor; a resting thumb may read as thumbs-up in games that show hand poses.
- SteamVR only offers a game its current refresh rate, so `refreshHz` has no effect there yet; games
  run at SteamVR's own refresh setting.
- Steam can start a non-Steam shortcut as a Remote Play game, so the Frame shows "Gamepad virtual
  controllers disconnected" and "Remote Play disconnected" when the game's VR session takes over.
  Venture's shortcuts do the same. One logged launch had no Remote Play session, but which route it
  came from isn't confirmed.
- SteamVR's own app list isn't a way around that on the Frame. Its dashboard uses Steam's library, and
  the list ("Old Library") only shows behind a developer toggle.

## Logs

- `%LOCALAPPDATA%\Revive\ReviveInjector.txt`: how the game was started.
- `%LOCALAPPDATA%\Revive\ReviveXR.txt`: the runtime and headset it reached, render size, bindings,
  refresh rate and any failed OpenXR call.

## Tools

- `tools\frameprobe`: asks an OpenXR runtime which binding paths a controller profile accepts.
  SteamVR only answers with a headset connected.
- `tools\dumpinfo.py`: prints the exception and modules from a crash minidump.
- `tools\oculus_apps.py`: reads app display names from a copy of the Meta app's local database.
