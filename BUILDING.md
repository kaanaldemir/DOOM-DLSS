# Building on Windows

Use 64-bit PowerShell 7 from the repository root. Set `DOOM_DLSS_TOOLS` to the tools directory, or use a sibling folder named `work`. Preserve each SDK's include tree.

| Path under the tools directory | Tested dependency |
| --- | --- |
| `w64devkit/bin/g++.exe` and `windres.exe` | [w64devkit](https://github.com/skeeto/w64devkit) 2.11.0, GCC 16.2 |
| `glslang-x64/bin/glslang.exe` | [glslang](https://github.com/KhronosGroup/glslang) 16.7.0 |
| `vulkan-headers/include/vulkan` | [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) header version 369 |
| `dlss-sdk/include` | [NVIDIA DLSS SDK](https://github.com/NVIDIA/DLSS) with NGX Vulkan headers |
| `streamline-2.14.16/include` | [NVIDIA Streamline](https://github.com/NVIDIA-RTX/Streamline) 2.14.16 |

Run `./build.ps1` for the unit tests and DLL build. The output is `out/dropin.dll`, with embedded shaders and INI defaults.

## Package and verify

Create `runtime` in the repository root and supply the following x64 release DLLs. This directory is ignored by Git.

| Files | Tested version |
| --- | --- |
| `nvngx_dlss.dll` | 310.9.1 |
| `nvngx_dlssg.dll` | 310.9.16 |
| `sl.common.dll`, `sl.dlss_g.dll`, `sl.interposer.dll`, `sl.pcl.dll`, `sl.reflex.dll` | Streamline 2.14.16 |
| `MFGUnlocker.dll` | [Michael Robles, v1.7.3](https://github.com/dashdogy/MFG-Unlocker/releases/tag/v1.7.3) |

The packager verifies NVIDIA signatures and the helper's SHA-256. Review distribution terms and third-party notices before sharing a package.

~~~powershell
./packaging/package.ps1
./packaging/test-layout.ps1
./packaging/test-settings.ps1
~~~

Packaging rebuilds the DLL as `XINPUT1_4.dll` in `out/DOOM-DLSS-local.zip`. The tests check archive contents, upgrades, removal and configuration loading. The settings test requires the NVIDIA NGX driver. These checks run without launching DOOM.
