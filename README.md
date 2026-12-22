# SSF Impact

A [Visual Pinball X 10.9](https://github.com/vpinball/vpinball) plugin for cabinets with **exciters and a bass shaker** (SSF,
surround sound feedback). It does two jobs:

- **Impacts:** plays a short thump on the exciters when a flipper, slingshot, bumper or knocker fires, and a low rumble for
  the shaker and gear motors. It replaces the "SSF Impactor" of the old DirectOutput Framework, which libdof (the DOF in VPX 10.9) does
  not have.
- **Volume:** sets the Windows volume and the backglass, front and rear exciter levels for each table, with hotkeys. It replaces
  the PinVolSSF app. You can turn this part off.

## Requirements

- Windows 64-bit and Visual Pinball X **10.9** (tested on 10.9.0 Beta, Rev. 7328, 64-bit BGFX).
- A sound card set to **7.1** (or 5.1) in Windows, with exciters on some of its channels.
- [Equalizer APO](https://sourceforge.net/projects/equalizerapo/) on that sound device, for the separate backglass and exciter
  levels. Without it, the thumps and the table volume still work.
- Your DOF config files from the [DOF Config Tool](https://configtool.vpuniverse.com/), so the plugin knows what each table's
  solenoids do. Without them you only get thumps from the flipper buttons.

## Install

### 1. Download

Get `SSFImpact.zip` from the [latest release](https://github.com/llyrric/vpxssfplugin/releases/latest). Before you extract it, right-click the zip,
choose Properties, tick **Unblock** if it is there, and press OK. (Or [build it yourself](#build-it-yourself).)

### 2. Copy to VPX

Close VPX. Extract the zip and copy the `ssfimpact` folder in it to the `plugins` folder of your VPX 10.9 folder (the one with `VPinballX.exe` or `VPinballX_BGFX64.exe`).
You then have, for example, `C:\vPinball\VPX 10.9\plugins\ssfimpact\plugin.cfg`.

### 3. Edit `ssfimpact.ini` for your cabinet

**Do not skip this:** the file comes with the author's folders and channels. Open `plugins\ssfimpact\ssfimpact.ini` and set:

| Setting | Set it to |
|---|---|
| `Device` | Part of the sound device's name, or empty for the Windows default |
| `FrontChannels`, `RearChannels` | The channels your front and rear exciters are on: `FL FR C SUB RL RR SL SR`. The file has `RL,RR` in front and `SL,SR` in the rear |
| `BackglassChannels` | The backglass speakers, normally `L,R` |
| `DofConfig` | Your DOF config file for the SSF device, for example `C:\DirectOutput\Config\directoutputconfig2.ini` (step 4) |
| `ManageVolume` | `1` to let the plugin set the volume, `0` to leave your volume alone |
| `VolumeFile` | Empty: the levels are then kept in `volumes.ini` next to the plugin |
| `PinVolFolder` | Your PinVolSSF folder, to bring its levels over once. Empty if you never used it |
| `ApoFile` | Empty: the plugin then finds Equalizer APO's config folder itself |

### 4. Match the DOF columns

The plugin reads the lines of `directoutputconfig<N>.ini`, where each table has one column per output. `[Columns]` in
`ssfimpact.ini` says what each column is on your cabinet:

```ini
[Columns]
1 = Flipper
2 = Flipper
3 = Slingshot
4 = Slingshot
5 = Bumper
11 = Shaker
12 = Knocker
13 = Gear
```

The numbers are the port numbers of that device in the DOF Config Tool's port assignments. If you have no SSF device there, add one
(for example as LedWiz 2, which gives `directoutputconfig2.ini`), assign flippers, slingshots, bumpers, shaker, knocker and
gear to its ports, then generate and download your config. The effects are `Flipper`, `Slingshot`, `Bumper`, `Knocker`,
`Shaker`, `Gear` and `None`.

### 5. Set up the volume part

Skip this if you set `ManageVolume = 0`.

1. Close PinVolSSF and remove it from Windows startup: the two would fight over the volume and the keys.
2. Open Equalizer APO's `config.txt` (normally `C:\Program Files\EqualizerAPO\config\config.txt`) and make sure it has this line:

   ```
   Include: PinVolSSF.txt
   ```

   The plugin writes that file at each table start. The name is kept from PinVolSSF, so an existing setup keeps working.

**Turn your amplifier down before the first start.** The plugin sets the Windows volume to *global level x table level*. Without
imported PinVolSSF levels, it starts at 49 % x 54 %, about 26 %, for tables.

### 6. Turn it on

With VPX closed, open `%APPDATA%\VPinballX\10.9\VPinballX.ini` in Notepad and add this at the end (if the section is
already there, only set `Enable`):

```ini
[Plugin.SSFImpact]
Enable = 1
```

### 7. Check it

Start a table and press a flipper: you should feel a thump. Then press `Volume Up`: the table level shows on the playfield.

## Volume keys

They work while VPX runs a table or its front end. Change them in `[Keys]` of `ssfimpact.ini`.

| Key | Changes |
|---|---|
| `Volume Up` / `Volume Down` | This table |
| `Windows+F10` / `Windows+F9` | Every table and the front end (global) |
| `Windows+F8` | Mute |
| `Windows+F7` | Night mode: lower volume, exciters off, until you turn it off |
| `Shift` + `Volume Up` / `Down` | Backglass speakers |
| `Ctrl` + `Volume Up` / `Down` | Rear exciters |
| `Alt` + `Volume Up` / `Down` | Front exciters |

Write a key as modifiers + key, such as `GlobalUp = Ctrl+Alt+PageUp`, or `None` for no key. `OverlayToggle` (no key at first)
turns the on-screen level on and off. All usable names are listed in the file.

## Settings in the game

**F12 > Plugin Settings > SSF Impact.** Changes are heard right away.

| Group | Settings |
|---|---|
| Strength | Master, flipper, slingshot, bumper, knocker, shaker and gear motor level |
| Balance | Front / rear balance, bass shaker direct |
| Shaker feel | Pitch (Hz), pulse (Hz), length |
| Thump feel | Length, low cut (raise it if the thumps nudge the ball) |
| Behavior | Flipper button thumps (for tables whose DOF line has no flippers), log events |
| Volume, saved per table | Table volume, backglass / rear / front gain in dB |
| Volume, all tables | Global volume, night mode, volume overlay |

To change the thump itself, replace `sounds\impact.wav` or `sounds\gear.wav` with your own.

Other settings in `ssfimpact.ini`: `MinIntervalMs` is the shortest time between two thumps of the same kind, and `GainLimit` is how far
the keys can move a gain (dB). Changes to the file apply at the next table start.

## Using two VPX folders

If you have a second VPX 10.9 folder, for example for the SPIKE 2 app, install the plugin there too, and set `VolumeFile` in **both**
`ssfimpact.ini` files to the same file. Both then share the levels.

## Troubleshooting

Look for `SSFImpact` in `%APPDATA%\VPinballX\10.9\vpinball.log`. Turn on "Log events" to see every effect that fires.

| Log or problem | Try |
|---|---|
| `Unknown or unavailable output channel` | Windows is not set to 7.1 on that device, or the channel name is wrong |
| `Output device ... not found` | Correct `Device`; the Windows default is used meanwhile |
| `Cannot open DOF config` | Correct the path in `DofConfig` |
| Flippers thump, but nothing else does | The table is not in your DOF config, or `[Columns]` does not match it |
| The wrong effect plays | `[Columns]` does not match your ports |
| `Equalizer APO config folder not found` | Install Equalizer APO, or set `ApoFile` |
| `Cannot write ...PinVolSSF.txt` | Give your Windows user write permission on Equalizer APO's config folder |
| Exciter gains change nothing | The `Include: PinVolSSF.txt` line is missing, or Equalizer APO is not on that device |
| `Volume hotkeys already taken by another program` | PinVolSSF or another program holds them. The plugin tries for a minute, then gives up |

## Build it yourself

You need [Visual Studio 2022](https://visualstudio.microsoft.com/) with "Desktop development with C++",
[CMake](https://cmake.org/) 3.20 or newer, and [Git](https://git-scm.com/).

The plugin also needs part of the VPX source, which goes in a `vpinball-src` folder. In PowerShell:

```powershell
git clone https://github.com/llyrric/vpxssfplugin.git
cd vpxssfplugin
git clone --filter=blob:none --no-checkout https://github.com/vpinball/vpinball.git vpinball-src
git -C vpinball-src sparse-checkout set plugins/plugins
git -C vpinball-src checkout 01908a0fbcfed59c40bb37f69bade2c36c857fe0
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

The plugin is now `build\Release\plugin-ssfimpact64.dll`.

Then close VPX and copy the files, in the same PowerShell window. Change the first line to your VPX 10.9 folder:

```powershell
$vpx = "C:\vPinball\VPX 10.9"
$to = "$vpx\plugins\ssfimpact"
New-Item -ItemType Directory -Force $to
Copy-Item build\Release\plugin-ssfimpact64.dll, package\plugin.cfg, package\ssfimpact.ini $to
Copy-Item -Recurse -Force package\sounds $to
```

## Update or remove

- **Update:** close VPX, download the latest release (or run `git pull` and build again) and copy the new dll over the old one. Keep your `ssfimpact.ini` and `volumes.ini`.
- **Turn off:** set `Enable = 0` in `VPinballX.ini`. **Remove:** also delete the `plugins\ssfimpact` folder and the
  `Include: PinVolSSF.txt` line.

## How it works

The thumps are played on their own Windows sound stream, so they mix with the table sound and pass through the same
Equalizer APO setup. The triggers are the table's DOF events, looked up by ROM name, then by the start of the ROM name, then by table name.

`reference/` holds disassembly listings of the old DirectOutput SSF effect, used to match its behavior. It is not needed to
build or use the plugin.

## License

The plugin code is GPL-3.0-or-later, see [LICENSE](LICENSE). It is built with the plugin SDK of
[VPX](https://github.com/vpinball/vpinball) (GPL-3.0-or-later). The headers in `third-party/include/pinmame` are BSD-3-Clause.

The sounds in `package/sounds/` and the files in `reference/` come from the SSF Impactor of the
[DirectOutput Framework](https://github.com/mjrgh/DirectOutput), under the MIT License: see [THIRD-PARTY.txt](THIRD-PARTY.txt).
Thanks to its authors.
