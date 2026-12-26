# DOOM (2016) — DLSS 4.5 for Vulkan

Adds DLAA, DLSS Super Resolution, Frame Generation and NVIDIA Reflex to DOOM (2016). Reconstruction and Frame Generation work independently.

**First launch** uses native-resolution DLAA with preset J. Frame Generation is off. The Reflex target is 360 FPS including generated frames. DOOM still limits rendering to 200 FPS, so the default configuration stays at or below 200 FPS.

## v1.1

The mod now requests DLSS automatic exposure off to preserve bloom around bright lights on presets such as J. Preset L handles exposure automatically and may show Autoexposure ON in the NVIDIA overlay.

## Installation

Use Windows x64 with an NVIDIA RTX GPU and the Vulkan version of DOOM. The mod checks the executable's PE timestamp against the tested build (`0x65fc5875`). Testing covered an RTX 5080.

1. Close DOOM. Check whether another mod already uses `XINPUT1_4.dll`. Only replace a copy that belongs to this project.
2. Extract the packaged mod beside `DOOMx64vk.exe`. The GitHub source archive requires [building](BUILDING.md) first.
3. Launch DOOM in Vulkan mode. Check `Mods/dlss/logs.log` for the active rendering path and resolution.

## Settings

Edit [settings.ini](packaging/settings.ini) in `Mods/dlss` while the game is closed. Restart to apply changes. Mode and preset names are case-insensitive.

| Section | Key | Default | Function |
| --- | --- | --- | --- |
| General | Enabled | 1 | Set to 0 to disable the mod. |
| General | TAAPath | 0 | Let DOOM decide, or force graphics (1) or compute (2) for troubleshooting. |
| General | ReflexFPSLimit | 360 | Total target FPS including generated frames. Set 30–1200 or 0 for no extra cap. Reflex stays active. |
| DLSS | Enabled | 1 | Set to 0 to keep native TSSAA with FG alone. |
| DLSS | Mode | DLAA | DLAA, Quality, Balanced, Performance or UltraPerformance. |
| DLSS | Preset | J | J, K, L, M or Auto. Auto lets NVIDIA decide. Driver overrides take precedence. |
| FrameGeneration | Enabled | 0 | Set to 1 to enable Frame Generation. |
| FrameGeneration | Multiplier | 2 | Select 2 through 6 total frames per rendered frame, subject to runtime support. |
| FrameGeneration | Unlocker | Auto | Loads the helper only with FG on RTX 20/30 or above 2× on RTX 40. Off uses native support only. |

For a 240 FPS target with 2× FG, set `ReflexFPSLimit=240` and enable Frame Generation. The mod targets 120 rendered FPS when 2× is active. The runtime can limit the multiplier or suspend interpolation in the background.

`TAAPath` selects the temporal pass that DLSS replaces. DOOM manages asynchronous compute separately. Older `AsyncCompute` entries are ignored.

## Known limitations

- Screen-space reflections can shimmer, especially with preset L. Preset K reduced shimmer in the tested scene.
- MFG Unlocker support on older GPUs is experimental. Keep its menu on **Follow game** for INI control. See the [helper notes](packaging/unlocker/README.txt).

## Updating and removal

Close DOOM before changing files. Skip the existing `Mods/dlss/settings.ini` when upgrading to keep your settings. Rename it to restore defaults on the next launch.

To uninstall, remove this mod's `XINPUT1_4.dll` and `Mods/dlss` folder. Leave other mods in place. If the helper created `RTXMFG-Universal.json` or `RTX40MFG-UI.ini` beside the game, remove them only if unused by other installations.

## Credits

- NVIDIA for [DLSS](https://github.com/NVIDIA/DLSS) and [Streamline](https://github.com/NVIDIA-RTX/Streamline).
- Michael Robles (dashdogy) for [Universal MFG Unlocker v1.7.3](https://github.com/dashdogy/MFG-Unlocker/releases/tag/v1.7.3). See the [original Nexus Mods page](https://www.nexusmods.com/site/mods/2551), [helper license](packaging/unlocker/LICENSE.txt) and [third-party notices](https://github.com/dashdogy/MFG-Unlocker/blob/v1.7.3/NOTICE.md).
