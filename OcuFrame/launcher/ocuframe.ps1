<#
.SYNOPSIS
OcuFrame: play Meta PC (Rift) games on the Steam Frame through the ReviveXR fork.

.DESCRIPTION
Every game is started through ReviveInjector with SteamVR as its OpenXR runtime, for that game only.
Games built on the old Oculus PC SDK (LibOVR) are translated by ReviveXR; games that already use
OpenXR ignore the hook and talk to SteamVR directly. Per-game refresh rate and render scale come
from profiles.json.

.EXAMPLE
.\ocuframe.ps1 list
.\ocuframe.ps1 install
.\ocuframe.ps1 launch vader
.\ocuframe.ps1 steam-sync           # show what would change in the Steam library
.\ocuframe.ps1 steam-sync -Apply    # write it (Steam must be closed)
.\ocuframe.ps1 covers               # refresh the games' Steam covers only (fine while Steam runs)
.\ocuframe.ps1 update               # what the "Update OcuFrame Games" icon runs: no console, restarts Steam if needed
#>
param(
    [Parameter(Position = 0)][ValidateSet('list', 'install', 'launch', 'steam-sync', 'covers', 'update')][string]$Command = 'list',
    [Parameter(Position = 1)][string]$Game,
    [switch]$Apply
)

$ErrorActionPreference = 'Stop'
# This script lives in <repo>\OcuFrame\launcher; builds land in <repo>\Release and get installed next to the repo.
$Repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$Bin = Join-Path (Split-Path $Repo -Parent) 'bin'
$Build = Join-Path $Repo 'Release'
$Injector = Join-Path $Bin 'ReviveInjector.exe'
$BinFiles = 'ReviveInjector.exe', 'LibReviveXR64.dll', 'LibRevive64.dll', 'openvr_api64.dll'
$Tag = 'OcuFrame'

function Get-Profiles {
    $json = Get-Content (Join-Path $PSScriptRoot 'profiles.json') -Raw | ConvertFrom-Json
    $games = @{}
    foreach ($p in $json.games.PSObject.Properties) { $games[$p.Name] = $p.Value }
    [pscustomobject]@{ Defaults = $json.defaults; Games = $games }
}

function Get-MetaLibraries {
    $key = 'HKCU:\Software\Oculus VR, LLC\Oculus\Libraries'
    $default = (Get-ItemProperty $key -ErrorAction SilentlyContinue).DefaultLibrary
    # The default library first, so a game installed in two libraries resolves to the one Meta's app uses.
    Get-ChildItem $key -ErrorAction SilentlyContinue | Sort-Object { $_.PSChildName -ne $default } |
        ForEach-Object { (Get-ItemProperty $_.PSPath).OriginalPath } | Where-Object { $_ -and (Test-Path $_) }
}

function Get-MetaGames {
    $profiles = Get-Profiles
    $seen = @{}

    foreach ($library in Get-MetaLibraries) {
        $manifests = Join-Path $library 'Manifests'
        if (-not (Test-Path $manifests)) { continue }
        foreach ($file in Get-ChildItem $manifests -Filter *.json | Where-Object { $_.Name -notmatch '\.mini\.json$|_assets\.json$' }) {
            $manifest = Get-Content $file.FullName -Raw | ConvertFrom-Json
            if ($manifest.packageType -ne 'APP' -or -not $manifest.launchFile -or $seen[$manifest.canonicalName]) { continue }

            $gameDir = Join-Path $library ('Software\' + $manifest.canonicalName)
            $launch = Get-LaunchFile $manifest
            $exe = Join-Path $gameDir $launch.File
            if (-not (Test-Path $exe)) { continue }
            $seen[$manifest.canonicalName] = $true

            $gameProfile = $profiles.Games[$manifest.canonicalName]
            if ($gameProfile.hidden) { continue }
            $name = if ($gameProfile.name) { $gameProfile.name } else { Get-DisplayName $exe $manifest.canonicalName }
            $parameters = if ($manifest.launchParameters -and $manifest.launchParameters -ne 'None') { $manifest.launchParameters } else { '' }

            # Unity games whose VR runs through Unity's own OpenXR plugin already talk to SteamVR, so they
            # start without the translation layer. Games built with Meta's Unity plugin (OVRPlugin.dll)
            # need SteamVR's Meta plugin compatibility, or the plugin switches itself and its input off.
            $files = @($manifest.files.PSObject.Properties.Name)
            $unityOpenXR = [bool]($files -match '_Data[\\/]UnitySubsystems[\\/]UnityOpenXR[\\/]')
            $oculusXR = [bool]($files -match '_Data[\\/]UnitySubsystems[\\/]OculusXRPlugin[\\/]')
            $mode = if ($gameProfile.mode) { $gameProfile.mode } elseif ($unityOpenXR -and -not $oculusXR) { 'native' } else { 'revive' }
            $metaCompat = if ($null -ne $gameProfile.metaCompat) { [bool]$gameProfile.metaCompat } else { [bool]($files -match '_Data[\\/]Plugins[\\/](x86_64[\\/])?OVRPlugin\.dll$') }

            [pscustomobject]@{
                Id          = $manifest.canonicalName
                Name        = $name
                Exe         = $exe
                Mode        = $mode
                MetaCompat  = $metaCompat
                Parameters  = ($launch.Parameters, $parameters | Where-Object { $_ }) -join ' '
                RefreshHz   = if ($gameProfile.refreshHz) { $gameProfile.refreshHz } else { $profiles.Defaults.refreshHz }
                RenderScale = if ($gameProfile.renderScale) { $gameProfile.renderScale } else { $profiles.Defaults.renderScale }
            }
        }
    }
}

# Unreal games list a small launcher stub as their launch file. The stub starts the real game as a
# child process, which the injector can't follow, so launch the real one the way the stub does:
# <Project>\Binaries\Win64\<Project>-Win64-Shipping.exe with the project name as its first argument.
function Get-LaunchFile($manifest) {
    $file = $manifest.launchFile -replace '/', '\'
    if ($file -match '\\Binaries\\Win64\\[^\\]+\.exe$') { return @{ File = $file; Parameters = '' } }

    # Engine\Binaries holds engine tools such as the crash reporter, never the game.
    $binaries = @($manifest.files.PSObject.Properties.Name |
        Where-Object { $_ -match '^([^\\/]+)[\\/]Binaries[\\/]Win64[\\/][^\\/]+\.exe$' -and $_ -notmatch '^Engine[\\/]' })
    $shipping = $binaries | Where-Object { $_ -match '-Shipping\.exe$' } | Select-Object -First 1
    $real = if ($shipping) { $shipping } else { $binaries | Select-Object -First 1 }
    if (-not $real) { return @{ File = $file; Parameters = '' } }

    $project = ($real -split '[\\/]')[0]
    @{ File = $real -replace '/', '\'; Parameters = $project }
}

# Meta's manifests have no display name, so use the executable's product name when it looks like one.
function Get-DisplayName([string]$exe, [string]$id) {
    $product = (Get-Item $exe).VersionInfo.ProductName
    if ($product -and $product.Trim() -notmatch '^(UnityPlayer|UE4|UE5|Unreal Engine|Launcher)$') { return $product.Trim() }
    return (Get-Culture).TextInfo.ToTitleCase(($id -replace '-', ' '))
}

function Find-Game([string]$query) {
    if (-not $query) { throw 'Name a game: run "ocuframe.ps1 list" to see them.' }
    $all = @(Get-MetaGames)
    $match = @($all | Where-Object { $_.Id -eq $query })
    if (-not $match) { $match = @($all | Where-Object { $_.Id -like "*$query*" -or $_.Name -like "*$query*" }) }
    if ($match.Count -eq 0) { throw "No installed Meta game matches '$query'." }
    if ($match.Count -gt 1) { throw "'$query' matches several games: $($match.Id -join ', ')" }
    $match[0]
}

function Get-InjectorArguments($game) {
    $culture = [Globalization.CultureInfo]::InvariantCulture
    $modeFlag = if ($game.Mode -eq 'native') { '/native' } else { '/openxr' }
    $compatFlag = if ($game.MetaCompat) { ' /metacompat' } else { '' }
    # The game's own launch parameters from its Meta manifest go after the executable, as Meta's app passes them.
    ('{0} /runtime steamvr{1} /refresh {2} /scale {3} "{4}" {5}' -f $modeFlag, $compatFlag, $game.RefreshHz,
        ([double]$game.RenderScale).ToString($culture), $game.Exe, $game.Parameters).TrimEnd()
}

# Each game's launch is described in bin\games\<id>.args, which the injector reads through /args.
# Steam shortcuts only point at that file, so changing how a game starts never needs Steam closed.
function Write-ArgsFile($game) {
    $dir = Join-Path $Bin 'games'
    New-Item -ItemType Directory -Force $dir | Out-Null
    $path = Join-Path $dir "$($game.Id).args"
    [IO.File]::WriteAllText($path, (Get-InjectorArguments $game), (New-Object Text.UTF8Encoding $false))
    $path
}

function Install-Binaries {
    New-Item -ItemType Directory -Force $Bin | Out-Null
    # A downloaded release has the programs in bin already and no build folder.
    if (-not (Test-Path $Build) -and -not ($BinFiles | Where-Object { -not (Test-Path (Join-Path $Bin $_)) })) {
        Write-Host "Using the programs already in $Bin"
        return
    }
    foreach ($file in $BinFiles) {
        $source = Join-Path $Build $file
        if (-not (Test-Path $source)) { throw "$file is missing from $Build; build the Release x64 configuration first." }
        Copy-Item $source $Bin -Force
    }
    Write-Host "Installed $($BinFiles.Count) files to $Bin"
}

function Start-Game($game) {
    if (-not (Test-Path $Injector)) { Install-Binaries }
    $service = Get-Service OVRService -ErrorAction SilentlyContinue
    if (-not $service -or $service.Status -ne 'Running') {
        Write-Warning "Meta's OVRService isn't running, so games that check your purchase will refuse to start."
    }

    Write-Host "Starting $($game.Name) ($($game.Mode)) at $($game.RefreshHz) Hz, render scale $($game.RenderScale)"
    $argsFile = Write-ArgsFile $game
    # The injector can stay running for the whole game (it waits for the headset first, and restores
    # SteamVR's Meta plugin compatibility setting afterwards), so only catch an early failure.
    $injector = Start-Process $Injector -ArgumentList "/args `"$argsFile`"" -PassThru
    $log = Join-Path $env:LOCALAPPDATA 'Revive\ReviveInjector.txt'
    if ($injector.WaitForExit(3000) -and $injector.ExitCode -ne 0) {
        Get-Content $log -ErrorAction SilentlyContinue
        throw "The injector failed (exit code $($injector.ExitCode))."
    }
    Write-Host "Running. ReviveXR logs to $(Join-Path $env:LOCALAPPDATA 'Revive\ReviveXR.txt')"
}

# --- Steam shortcuts ---------------------------------------------------------------------------

Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

// Steam's binary KeyValues format, as used by userdata\<id>\config\shortcuts.vdf.
public class VdfNode
{
    public byte Type;     // 0 map, 1 string, 2 int32, 3 float, 7 uint64, 10 int64
    public string Name;
    public object Value;
    public List<VdfNode> Children = new List<VdfNode>();

    public VdfNode Child(string name)
    {
        foreach (var c in Children)
            if (string.Equals(c.Name, name, StringComparison.OrdinalIgnoreCase)) return c;
        return null;
    }

    public static VdfNode Read(byte[] data)
    {
        using (var r = new BinaryReader(new MemoryStream(data)))
        {
            var root = ReadMap(r, "");
            if (r.BaseStream.Position != r.BaseStream.Length)
                throw new InvalidDataException("Unexpected data after the end of the file");
            return root;
        }
    }

    static string ReadString(BinaryReader r)
    {
        var bytes = new List<byte>();
        byte b;
        while ((b = r.ReadByte()) != 0) bytes.Add(b);
        return Encoding.UTF8.GetString(bytes.ToArray());
    }

    static VdfNode ReadMap(BinaryReader r, string name)
    {
        var node = new VdfNode { Type = 0, Name = name };
        while (true)
        {
            byte type = r.ReadByte();
            if (type == 8) return node;
            string key = ReadString(r);
            var child = new VdfNode { Type = type, Name = key };
            switch (type)
            {
                case 0: child = ReadMap(r, key); break;
                case 1: child.Value = ReadString(r); break;
                case 2: child.Value = r.ReadInt32(); break;
                case 3: child.Value = r.ReadSingle(); break;
                case 7: child.Value = r.ReadUInt64(); break;
                case 10: child.Value = r.ReadInt64(); break;
                default: throw new InvalidDataException("Unsupported value type " + type + " for key " + key);
            }
            node.Children.Add(child);
        }
    }

    public byte[] Write()
    {
        using (var ms = new MemoryStream())
        using (var w = new BinaryWriter(ms))
        {
            WriteChildren(w, this);
            w.Write((byte)8);
            return ms.ToArray();
        }
    }

    static void WriteString(BinaryWriter w, string s)
    {
        w.Write(Encoding.UTF8.GetBytes(s));
        w.Write((byte)0);
    }

    static void WriteChildren(BinaryWriter w, VdfNode node)
    {
        foreach (var c in node.Children)
        {
            w.Write(c.Type);
            WriteString(w, c.Name);
            switch (c.Type)
            {
                case 0: WriteChildren(w, c); w.Write((byte)8); break;
                case 1: WriteString(w, (string)c.Value); break;
                case 2: w.Write((int)c.Value); break;
                case 3: w.Write((float)c.Value); break;
                case 7: w.Write((ulong)c.Value); break;
                case 10: w.Write((long)c.Value); break;
            }
        }
    }

    public static VdfNode Str(string name, string value) { return new VdfNode { Type = 1, Name = name, Value = value }; }
    public static VdfNode Int(string name, int value) { return new VdfNode { Type = 2, Name = name, Value = value }; }

    // Steam's id for a non-Steam shortcut: CRC-32 of the quoted exe path followed by the name, top bit set.
    public static int ShortcutAppId(string exe, string name)
    {
        uint crc = 0xFFFFFFFF;
        foreach (byte b in Encoding.UTF8.GetBytes(exe + name))
        {
            crc ^= b;
            for (int i = 0; i < 8; i++) crc = (crc & 1) != 0 ? (crc >> 1) ^ 0xEDB88320 : crc >> 1;
        }
        return unchecked((int)(~crc | 0x80000000));
    }
}
'@

function Get-SteamShortcutsPath {
    $steam = (Get-ItemProperty 'HKCU:\Software\Valve\Steam').SteamPath -replace '/', '\'
    $activeUser = (Get-ItemProperty 'HKCU:\Software\Valve\Steam\ActiveProcess' -ErrorAction SilentlyContinue).ActiveUser
    $userdata = Join-Path $steam 'userdata'
    $user = if ($activeUser) { Join-Path $userdata $activeUser } else {
        Get-ChildItem $userdata -Directory | Sort-Object { (Get-Item (Join-Path $_.FullName 'config\localconfig.vdf') -ErrorAction SilentlyContinue).LastWriteTime } -Descending |
            Select-Object -First 1 -ExpandProperty FullName
    }
    Join-Path $user 'config\shortcuts.vdf'
}

function New-Shortcut($game) {
    $exe = '"' + $Injector + '"'
    $entry = New-Object VdfNode
    $entry.Children.AddRange([VdfNode[]]@(
        [VdfNode]::Int('appid', [VdfNode]::ShortcutAppId($exe, $game.Name)),
        [VdfNode]::Str('AppName', $game.Name),
        [VdfNode]::Str('Exe', $exe),
        [VdfNode]::Str('StartDir', '"' + $Bin + '\"'),
        [VdfNode]::Str('icon', $game.Exe),
        [VdfNode]::Str('ShortcutPath', ''),
        # /wait keeps the injector running until the game exits, so Steam tracks the game as running.
        [VdfNode]::Str('LaunchOptions', "/wait /args `"$(Write-ArgsFile $game)`""),
        [VdfNode]::Int('IsHidden', 0),
        [VdfNode]::Int('AllowDesktopConfig', 1),
        [VdfNode]::Int('AllowOverlay', 1),
        # Marks it a VR game. SteamVR only knows the shortcut's app key with this set, and the injector
        # needs that key to identify the game before it connects, or SteamVR stalls every launch.
        [VdfNode]::Int('OpenVR', 1),
        [VdfNode]::Int('Devkit', 0),
        [VdfNode]::Str('DevkitGameID', ''),
        [VdfNode]::Int('DevkitOverrideAppID', 0),
        [VdfNode]::Int('LastPlayTime', 0),
        [VdfNode]::Str('FlatpakAppID', '')
    ))
    $tags = New-Object VdfNode
    $tags.Name = 'tags'
    $tags.Children.Add([VdfNode]::Str('0', $Tag))
    $entry.Children.Add($tags)
    $entry
}

# Names of the games installed through Steam itself, from each library's app manifests.
function Get-SteamAppNames {
    $steam = (Get-ItemProperty 'HKCU:\Software\Valve\Steam').SteamPath -replace '/', '\'
    $folders = @(Join-Path $steam 'steamapps')
    $libraries = Join-Path $steam 'steamapps\libraryfolders.vdf'
    if (Test-Path $libraries) {
        foreach ($m in [regex]::Matches((Get-Content $libraries -Raw), '"path"\s+"([^"]+)"')) {
            $folders += Join-Path ($m.Groups[1].Value -replace '\\\\', '\') 'steamapps'
        }
    }
    foreach ($folder in $folders | Sort-Object -Unique | Where-Object { Test-Path $_ }) {
        foreach ($manifest in Get-ChildItem $folder -Filter 'appmanifest_*.acf') {
            if ((Get-Content $manifest.FullName -Raw) -match '"name"\s+"([^"]+)"') { $Matches[1] }
        }
    }
}

function Test-OurShortcut($entry) {
    $tags = $entry.Child('tags')
    $tags -and ($tags.Children | Where-Object { $_.Value -eq $Tag })
}

# Meta's app keeps each game's store art locally. Steam shows a shortcut's art from files named after
# its app id in config\grid. Files already there are kept, so art you set yourself stays; only a tall
# cover OcuFrame made itself is replaced. Returns how many files it wrote.
function Write-SteamArt($game, [int]$appId, [string]$gridDir) {
    $oculusBase = (Get-ItemProperty 'HKLM:\SOFTWARE\WOW6432Node\Oculus VR, LLC\Oculus' -ErrorAction SilentlyContinue).Base
    if (-not $oculusBase) { return 0 }
    $assets = Join-Path $oculusBase "CoreData\Software\StoreAssets\$($game.Id)_assets"
    if (-not (Test-Path $assets)) { return 0 }

    New-Item -ItemType Directory -Force $gridDir | Out-Null
    $written = 0
    $id = [BitConverter]::ToUInt32([BitConverter]::GetBytes($appId), 0)
    $copies = @{ 'cover_landscape_image.jpg' = "$id.jpg"; 'cover_landscape_image_large.png' = "${id}_hero.png"; 'logo_transparent_image.png' = "${id}_logo.png" }
    foreach ($source in $copies.Keys) {
        $from = Join-Path $assets $source
        $to = Join-Path $gridDir $copies[$source]
        if ((Test-Path $from) -and -not (Test-Path $to)) { Copy-Item $from $to; $written++ }
    }

    # Steam's library grid wants a tall 2:3 cover. Meta's library shows the wide tile, so the tall
    # cover is that same picture, whole and unblurred, across the middle.
    $tall = Join-Path $gridDir "${id}p.jpg"
    $wide = @('cover_landscape_image_large.png', 'cover_landscape_image.jpg') | ForEach-Object { Join-Path $assets $_ } |
        Where-Object { Test-Path $_ } | Select-Object -First 1
    if ($wide -and (-not (Test-Path $tall) -or (Test-OcuFrameCover $tall $assets))) {
        $fresh = "$tall.new"
        Save-TallCover $wide $fresh
        if ((Test-Path $tall) -and (Get-CoverHash $fresh) -eq (Get-CoverHash $tall)) {
            Remove-Item $fresh
        } else {
            Move-Item -Force $fresh $tall
            Add-OcuFrameCover $tall
            $written++
        }
    }
    $written
}

# Draws a wide picture across the middle of a 600x900 cover. Above and below it, each edge's own
# colour runs out to near black, so the picture isn't boxed in by flat bars.
function Save-TallCover([string]$widePath, [string]$tallPath) {
    Add-Type -AssemblyName System.Drawing
    $image = [Drawing.Image]::FromFile($widePath)
    $bitmap = New-Object Drawing.Bitmap 600, 900
    $graphics = [Drawing.Graphics]::FromImage($bitmap)
    $strip = New-Object Drawing.Bitmap 1, 2
    $stripGraphics = [Drawing.Graphics]::FromImage($strip)
    try {
        $height = [int][Math]::Round(600 * $image.Height / $image.Width)
        $top = [int]((900 - $height) / 2)
        # Shrinking the top and bottom rows to one pixel each gives their average colour.
        $stripGraphics.InterpolationMode = 'HighQualityBilinear'
        $rows = [Math]::Max(1, [int]($image.Height / 40))
        $stripGraphics.DrawImage($image, (New-Object Drawing.Rectangle 0, 0, 1, 1), (New-Object Drawing.Rectangle 0, 0, $image.Width, $rows), 'Pixel')
        $stripGraphics.DrawImage($image, (New-Object Drawing.Rectangle 0, 1, 1, 1), (New-Object Drawing.Rectangle 0, ($image.Height - $rows), $image.Width, $rows), 'Pixel')
        $dark = [Drawing.Color]::FromArgb(255, 8, 8, 10)
        foreach ($band in @(@(0, $top, $dark, $strip.GetPixel(0, 0)), @(($top + $height), (900 - $top - $height), $strip.GetPixel(0, 1), $dark))) {
            if ($band[1] -le 0) { continue }
            $rect = New-Object Drawing.Rectangle 0, $band[0], 600, $band[1]
            $brush = New-Object Drawing.Drawing2D.LinearGradientBrush $rect, $band[2], $band[3], 90
            $graphics.FillRectangle($brush, $rect)
            $brush.Dispose()
        }
        $graphics.InterpolationMode = 'HighQualityBicubic'
        $graphics.PixelOffsetMode = 'HighQuality'
        $graphics.DrawImage($image, (New-Object Drawing.Rectangle 0, $top, 600, $height))
        $codec = [Drawing.Imaging.ImageCodecInfo]::GetImageEncoders() | Where-Object MimeType -eq 'image/jpeg'
        $quality = New-Object Drawing.Imaging.EncoderParameters 1
        $quality.Param[0] = New-Object Drawing.Imaging.EncoderParameter ([Drawing.Imaging.Encoder]::Quality), 92L
        $bitmap.Save($tallPath, $codec, $quality)
    } finally {
        $stripGraphics.Dispose()
        $strip.Dispose()
        $graphics.Dispose()
        $bitmap.Dispose()
        $image.Dispose()
    }
}

# bin\steam-art.txt lists the tall covers OcuFrame made, with a hash of each, so a later sync can
# tell its own cover from one you set yourself.
function Get-CoverHash([string]$path) { (Get-FileHash $path -Algorithm SHA256).Hash }

function Add-OcuFrameCover([string]$path) {
    $list = Join-Path $Bin 'steam-art.txt'
    $lines = @(if (Test-Path $list) { Get-Content $list | Where-Object { $_ -and -not $_.EndsWith(" $path") } })
    $lines += "$(Get-CoverHash $path) $path"
    New-Item -ItemType Directory -Force $Bin | Out-Null
    Set-Content $list $lines -Encoding UTF8
}

function Test-OcuFrameCover([string]$path, [string]$assets) {
    $list = Join-Path $Bin 'steam-art.txt'
    if ((Test-Path $list) -and (Get-Content $list) -contains "$(Get-CoverHash $path) $path") { return $true }
    Test-OldSquareCover $path (Join-Path $assets 'cover_square_image.jpg')
}

# Before steam-art.txt, OcuFrame's tall cover was Meta's square picture over a blurred copy of it.
# Such a cover is 600x900 with the square picture at 0,150, so compare that area with the picture.
function Test-OldSquareCover([string]$path, [string]$squarePath) {
    if (-not (Test-Path $squarePath)) { return $false }
    Add-Type -AssemblyName System.Drawing
    $cover = [Drawing.Bitmap]::FromFile($path)
    $square = [Drawing.Image]::FromFile($squarePath)
    $sample = New-Object Drawing.Bitmap 12, 12
    $sampleGraphics = [Drawing.Graphics]::FromImage($sample)
    $coverSample = New-Object Drawing.Bitmap 12, 12
    $coverGraphics = [Drawing.Graphics]::FromImage($coverSample)
    try {
        if ($cover.Width -ne 600 -or $cover.Height -ne 900) { return $false }
        # Averaging, not point sampling, so both shrink to the same colours.
        $sampleGraphics.InterpolationMode = 'HighQualityBicubic'
        $coverGraphics.InterpolationMode = 'HighQualityBicubic'
        $sampleGraphics.DrawImage($square, (New-Object Drawing.Rectangle 0, 0, 12, 12))
        $coverGraphics.DrawImage($cover, (New-Object Drawing.Rectangle 0, 0, 12, 12), (New-Object Drawing.Rectangle 0, 150, 600, 600), 'Pixel')
        $diff = 0
        for ($x = 0; $x -lt 12; $x++) {
            for ($y = 0; $y -lt 12; $y++) {
                $a = $sample.GetPixel($x, $y); $b = $coverSample.GetPixel($x, $y)
                $diff += [Math]::Abs($a.R - $b.R) + [Math]::Abs($a.G - $b.G) + [Math]::Abs($a.B - $b.B)
            }
        }
        ($diff / (12 * 12 * 3)) -lt 12
    } finally {
        $sampleGraphics.Dispose()
        $coverGraphics.Dispose()
        $sample.Dispose()
        $coverSample.Dispose()
        $square.Dispose()
        $cover.Dispose()
    }
}

# Compares the installed Meta games with Steam's shortcuts and returns how many entries differ. Only
# writes to Steam with $WriteChanges, which needs Steam closed. $WriteArt also refreshes the games'
# covers without touching the shortcuts, which is safe while Steam runs; $script:ArtWritten counts
# the files written.
function Sync-Steam([bool]$WriteChanges, [bool]$WriteArt = $false) {
    $script:ArtWritten = 0
    $path = Get-SteamShortcutsPath
    $original = if (Test-Path $path) { [IO.File]::ReadAllBytes($path) } else { $null }

    if ($original) {
        $root = [VdfNode]::Read($original)
        # Refuse to touch a file we can't reproduce exactly; it also holds other apps' shortcuts.
        if ([Convert]::ToBase64String($root.Write()) -ne [Convert]::ToBase64String($original)) {
            throw "Can't rewrite $path byte for byte, so it was left alone."
        }
        Write-Host "Read $path ($($original.Length) bytes, reproduced exactly)"
    } else {
        $root = New-Object VdfNode
        $shortcutsMap = New-Object VdfNode
        $shortcutsMap.Name = 'shortcuts'
        $root.Children.Add($shortcutsMap)
        Write-Host "$path doesn't exist yet; it will be created"
    }

    $shortcuts = $root.Child('shortcuts')
    $existing = @{}
    foreach ($entry in $shortcuts.Children) {
        if (Test-OurShortcut $entry) { $existing[$entry.Child('AppName').Value] = $entry }
    }

    $kept = New-Object 'System.Collections.Generic.List[VdfNode]'
    foreach ($entry in $shortcuts.Children) { if (-not (Test-OurShortcut $entry)) { $kept.Add($entry) } }

    # A name already used by another shortcut (Venture's Quest versions, say) or a Steam game gets
    # " (Rift)" so the two entries can be told apart.
    $taken = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    foreach ($entry in $kept) { [void]$taken.Add($entry.Child('AppName').Value) }
    foreach ($name in Get-SteamAppNames) { [void]$taken.Add($name) }

    $changes = 0
    $art = @()
    $games = @(Get-MetaGames)
    foreach ($game in $games) {
        if ($taken.Contains($game.Name)) { $game.Name = "$($game.Name) (Rift)" }
        $new = New-Shortcut $game
        $old = $existing[$game.Name]
        if ($old) {
            # Keep what Steam tracks itself, such as when the game was last played.
            $lastPlayed = $old.Child('LastPlayTime')
            if ($lastPlayed) { $new.Child('LastPlayTime').Value = $lastPlayed.Value }
            $state = 'unchanged'
            foreach ($field in 'LaunchOptions', 'Exe', 'OpenVR') {
                if ($old.Child($field).Value -ne $new.Child($field).Value) { $state = 'update' }
            }
        } else { $state = 'add' }
        if ($state -ne 'unchanged') { $changes++ }
        Write-Host ('  {0,-9} {1}' -f $state, $game.Name)
        $kept.Add($new)
        $art += , @($game, $new.Child('appid').Value)
    }
    foreach ($name in $existing.Keys) {
        if (-not ($games | Where-Object Name -eq $name)) {
            $changes++
            Write-Host ('  {0,-9} {1} (no longer installed)' -f 'remove', $name)
        }
    }

    # Steam wants consecutive "0", "1", ... keys.
    for ($i = 0; $i -lt $kept.Count; $i++) { $kept[$i].Name = [string]$i }
    $shortcuts.Children = $kept

    $gridDir = Join-Path (Split-Path $path) 'grid'
    if (-not $WriteChanges) {
        if ($WriteArt) {
            foreach ($item in $art) { $script:ArtWritten += Write-SteamArt $item[0] $item[1] $gridDir }
            Write-Host "Wrote $script:ArtWritten cover file(s) to $gridDir"
        }
        Write-Host "`n$changes change(s). Nothing written to Steam's shortcuts."
        return $changes
    }
    if (Get-Process steam -ErrorAction SilentlyContinue) {
        throw 'Close Steam first: it rewrites shortcuts.vdf on exit and would undo the change.'
    }
    if ($original) {
        $backup = "$path.ocuframe-$(Get-Date -Format yyyyMMdd-HHmmss).bak"
        [IO.File]::WriteAllBytes($backup, $original)
        Write-Host "Backed up the old file to $backup"
    }
    if (-not (Test-Path $Injector)) { Install-Binaries }
    New-Item -ItemType Directory -Force (Split-Path $path) | Out-Null
    [IO.File]::WriteAllBytes($path, $root.Write())
    foreach ($item in $art) { $script:ArtWritten += Write-SteamArt $item[0] $item[1] $gridDir }
    Write-Host "Wrote $path. Start Steam to see the games in your Steam library."
    return $changes
}

# --- One-click update ----------------------------------------------------------------------------

# What the "Update OcuFrame Games" icon runs. It has no console, so popups say what happens and the
# details go to bin\update-log.txt.
function Update-Games {
    $shell = New-Object -ComObject WScript.Shell
    $title = 'OcuFrame'
    try {
        if (-not (Test-Path $Injector)) { Install-Binaries }
        # Covers are separate files, so they're refreshed here even while Steam runs.
        $changes = Sync-Steam $false $true
        if ($changes -eq 0) {
            $message = 'Your Meta games are already up to date in Steam.'
            if ($script:ArtWritten -gt 0) { $message += "`n`nUpdated their covers. Steam shows the new ones after it restarts." }
            $null = $shell.Popup($message, 8, $title, 64)
            return
        }

        if (Get-Process vrserver, vrcompositor, ReviveInjector -ErrorAction SilentlyContinue) {
            $null = $shell.Popup("Found $changes change(s) to make in Steam, but SteamVR or a game is running.`n`nClose them, then click this icon again.", 0, $title, 48)
            return
        }

        $steamExe = (Get-ItemProperty 'HKCU:\Software\Valve\Steam').SteamExe -replace '/', '\'
        $steamWasOpen = [bool](Get-Process steam -ErrorAction SilentlyContinue)
        if ($steamWasOpen) {
            $answer = $shell.Popup("Found $changes change(s) to make in Steam.`n`nSteam has to restart for a moment to save them. Restart it now?", 0, $title, 33)
            if ($answer -ne 1) { return }
            & $steamExe -shutdown
            $deadline = (Get-Date).AddSeconds(90)
            while ((Get-Process steam -ErrorAction SilentlyContinue) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 500 }
            if (Get-Process steam -ErrorAction SilentlyContinue) { throw 'Steam did not close within 90 seconds, so nothing was changed.' }
        }

        $null = Sync-Steam $true
        if ($steamWasOpen) { Start-Process $steamExe }
        $null = $shell.Popup('Done. Your Meta games are up to date in your Steam library.', 8, $title, 64)
    } catch {
        Write-Host "Failed: $_"
        $null = $shell.Popup("Something went wrong:`n`n$_`n`nDetails are in bin\update-log.txt.", 0, $title, 16)
    }
}

switch ($Command) {
    'list' {
        Get-MetaGames | Sort-Object Name | Format-Table Name, Id, Mode, MetaCompat, RefreshHz, RenderScale -AutoSize
    }
    'install' {
        Install-Binaries
        # Not $game: at script level that is the [string] -Game parameter and would flatten each entry.
        $installed = @(Get-MetaGames)
        foreach ($entry in $installed) { $null = Write-ArgsFile $entry }
        Write-Host "Wrote launch settings for $($installed.Count) games"
    }
    'launch' { Start-Game (Find-Game $Game) }
    'steam-sync' { $null = Sync-Steam ([bool]$Apply) }
    'covers' { $null = Sync-Steam $false $true }
    'update' {
        Start-Transcript -Path (Join-Path $Bin 'update-log.txt') | Out-Null
        Update-Games
        Stop-Transcript | Out-Null
    }
}
