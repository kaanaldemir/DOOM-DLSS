DOOM Vulkan MFG compatibility helper

This folder contains the unmodified MFGUnlocker.dll from dashdogy/MFG-Unlocker v1.7.3.
https://github.com/dashdogy/MFG-Unlocker/releases/tag/v1.7.3
https://github.com/dashdogy/MFG-Unlocker/blob/v1.7.3/docs/menu.md

DOOM loads this helper automatically on RTX 20 and 30 when Frame Generation is on,
and on RTX 40 for multipliers above 2x. Vulkan support is experimental. If you
have a separate copy installed, set Unlocker=Off in the FrameGeneration section
to avoid loading two copies. Keep the helper on Follow game for INI control.
Backspace opens its menu. The helper may display a first-run menu and write its
own files beside the game executable, including RTXMFG-Universal.json and
RTX40MFG-UI.ini. If removing the mod, keep files shared with other installations.

The upstream MIT license applies to the author's code. Separate components,
including Intel XeSS program data, have their own terms and embedded notices.
This package uses the DLSS path. No XeSS selection is required.
