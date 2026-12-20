# PiratesAtWorldsEndiOS

**Pirates of the Caribbean: At World's End for Xbox 360, statically recompiled to native ARM64 for iOS with direct Metal rendering.**

ReXGlue translates the game's executable. The app reads levels, movies and sound from the player's own disc image. This repository contains the build scripts, host code and patches. Keep the image, generated sources, compiled app, signing material and shader recordings private.

The game is also in [Xenith](https://github.com/ibuhs/Xenith), one app for all of these ports. On a Mac it was started there twice with Assassin's Creed III in between, at 29.7–30.0 FPS.

## Contents

[Status](#status) · [How it works](#how-it-works) · [What you need](#what-you-need) · [Build](#build) · [Install and run](#install-and-run) · [Controls](#controls-hud-and-settings) · [Performance](#performance) · [Technical notes](#technical-notes) · [Repository layout](#repository-layout) · [License](#license)

## Status

| Area | Observed behavior |
| --- | --- |
| iPhone Duo | First launch, about 5 minutes: the shader build, the title, a new game with its saves, and play, without a crash |
| macOS | Language screen, title, menus, a new game with its save, the opening in the prison, and the save loaded after a restart. 34 worlds (the 29 of the game's own mission table and five more) opened with a test command and played by a scripted gamepad, sword fights included, without a crash. The renderer paused and resumed |
| Disc | The executable's hash verified |

### Known issues

- No mission has been played through from start to finish. The missions were opened with a test command in the Mac build and played by a scripted gamepad.
- Multiplayer is greyed out in the main menu with one controller connected, and has not been tried with two.

## How it works

```mermaid
flowchart LR
  ISO[Disc image] --> V[Verify and stage]
  V --> X[default.xex]
  X --> R[ReXGlue] --> C[C++] --> A[ARM64 app]
  ISO --> A
  A --> M[XeniOS Metal renderer]
```

| Component | Role |
| --- | --- |
| CPU | ReXGlue 0.13.1 translates PowerPC functions ahead of time |
| GPU | The Metal driver translates Xbox 360 shaders and records pipelines |
| System | The patched runtime handles guest memory, files and input. RemoteIO plays sound on iOS |

## What you need

Use an Apple Silicon Mac with Xcode, the iPhoneOS SDK, CMake 3.25 or later, Ninja, Python 3, the ReXGlue 0.13.1 ARM64 SDK, MoltenVK and a Release Ninja build of XeniOS. The Metal driver requires iOS 26 or later. Use your own development signing identity and provisioning profile.

### Verified disc revision

| Title ID | Media ID | Version | Disc |
| --- | --- | --- | --- |
| 425607D1 | 66DCBB9F | 0.0.0.1 | 1 of 1 |

[disc-manifest.json](disc-manifest.json) pins the executable hash.

## Build

Run from the project root. Use a private working directory under `local/`.

### 1. Translate the game code

```sh
rexglue_sdk='/path/to/extracted/rexglue-sdk'
iso="/path/to/Pirates of the Caribbean - At World's End.iso"
python3 stage.py "$iso"
(cd local && "$rexglue_sdk/bin/rexglue" codegen potc3_manifest.toml)
```

`stage.py` verifies the disc and extracts `default.xex`. Codegen translates about 22,300 functions.

### 2. Build the iOS runtime

The released ReXGlue 0.13.1 libraries target macOS, so the runtime is built from source with the [runtime patches](runtime-patches) applied. Set `moltenvk_ios` to the full path of `static/MoltenVK.xcframework/ios-arm64/libMoltenVK.a` in the MoltenVK package.

```sh
git clone --branch v0.13.1 --recurse-submodules \
  https://github.com/rexglue/rexglue-sdk.git local/rexglue-source
for patch in runtime-patches/*.patch; do
  git -C local/rexglue-source apply "$PWD/$patch" || exit 1
done
moltenvk_ios='/path/to/ios-arm64/libMoltenVK.a'
ios_sdk=$(xcrun --sdk iphoneos --show-sdk-path)
cmake -S local/rexglue-source -B local/rexglue-source/out/build/ios-arm64 -G Ninja \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=18.0 \
  -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY -DCMAKE_MACOSX_BUNDLE=OFF \
  -DCMAKE_BUILD_TYPE=Release -DREXGLUE_BUILD_TESTS=OFF -DREXGLUE_ENABLE_TRACY=OFF \
  -DIconv_IS_BUILT_IN=OFF -DIconv_LIBRARY="$ios_sdk/usr/lib/libiconv.tbd" \
  -DREXGLUE_IOS_MOLTENVK_LIBRARY="$moltenvk_ios"
cmake --build local/rexglue-source/out/build/ios-arm64 --parallel 8 --target \
  rexapp rexxam rexxbdm rexfilesystem rexapu rexhid rexui rexgpu-xenos-vulkan \
  rexapu-sdl3 rexhid-sdl3 rexui-sdl3
```

The app expects the finished `.dylib` files in `local/rexglue-source/out/ios-arm64`.

### 3. Build the Metal driver

Build XeniOS for iOS first. The driver applies the [renderer patches](metal-driver/patches) to local copies of the affected source files. When Xcode has replaced the SDK version the XeniOS build was configured with, the scripts use the installed SDK.

```sh
XENIOS_SOURCE='/path/to/XeniOS' \
XENIOS_BUILD='/path/to/XeniOS/ios-release-build' \
REXGLUE_SDK="$rexglue_sdk" \
  metal-driver/build-ios.sh
```

The result is `local/xenios-gpu/ios/librexgpu-xenos-metal.dylib`.

### 4. Build the app

```sh
cmake -S ios-app -B local/build-ios -G Ninja \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=18.0 \
  -DCMAKE_BUILD_TYPE=Release -DREXGLUE_RECOMP_OPTIMIZATION=O1 \
  -DREXGLUE_SDK="$rexglue_sdk" -DREXGLUE_IOS_SOURCE="$PWD/local/rexglue-source" \
  -DPOTC3_METAL_DRIVER="$PWD/local/xenios-gpu/ios/librexgpu-xenos-metal.dylib"
cmake --build local/build-ios --parallel 8
```

Place your own recorded `425607D1.xsh` and `425607D1.metal.xpso` in `local/shader-store/` before configuring to bundle them. Without recordings the app builds each pipeline on first use. See [Shader compilation](#shader-compilation).

### Windowed macOS build for testing

Build XeniOS for macOS with Ninja and LTO disabled. Set `XENIOS_SOURCE` and `XENIOS_BUILD` to the source and Mac build directories, respectively.

```sh
REXGLUE_SDK="$rexglue_sdk" sh metal-driver/build-mac.sh
cmake -S local -B local/build-mac -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DREXGLUE_RECOMP_OPTIMIZATION=O1 \
  -Drexglue_DIR="$rexglue_sdk/lib/cmake/rexglue"
cmake --build local/build-mac --parallel 8
cp local/xenios-gpu/librexgpu-xenos-metal.dylib local/build-mac/
local/build-mac/potc3 --app.root="$PWD/local/mac-run" --title.game_root="$iso" \
  --gpu.driver=metal --apu.mute=true --ui.fullscreen=false --hid.shared_pads=true --kernel.headless=true
```

`POTC3_INPUT=<file>` attaches a scripted gamepad that plays the commands written to that file ([input_script.cpp](mac-app/input_script.cpp)). The Mac build also accepts test commands there, such as `cmd load F2100125` ([test_commands.cpp](mac-app/test_commands.cpp)).

## Install and run

Sign the libraries in `local/build-ios/potc3.app/Frameworks` first. Embed a development profile for `org.potc3recomp.ios` and sign the app with matching entitlements. Install the signed app on the provisioned device. Use Finder file sharing to put the disc in the app's Documents folder as `Pirates of the Caribbean - At World's End.iso`. Preserve the spaces.

## Controls, HUD and settings

Use a gamepad or the touch controls. The first launch asks for a language; press A, then Start at the title. **New Game** creates a save before the opening film. After that **Load Game** reads it and unlocks **Continue Game**. The overlay includes a movable control layout, Fit and Fill modes, frame rate, memory and thermal status.

In Settings, **Background shader compilation** takes effect after fully closing and reopening the game. It defaults to off. Turning it on can reduce pauses when new effects appear, but some draws still have to wait and effects can briefly look wrong. Both modes prebuild recorded pipelines at launch.

## Performance

On the iPhone Duo, in a first launch of about 5 minutes on a slightly warm phone (thermal state 1 throughout), 23 of 27 windows of 300 frames measured 30.0 FPS, the game's own cap, and the mean was 29.97. The other four were between 29.5 and 29.9 FPS. The longest frame took 201 ms, as new shaders were built, and 4 of 8,100 frames took longer than 50 ms. The GPU was 5–41% busy and the processor used about half a core. Metal used at most 871 MB, with 2.5 GB left before the app's memory limit. Building the stored shaders took 11.8 s on that first launch.

On an Apple Silicon Mac, muted, the game also presents at 30 FPS. In 3.7 minutes of play (the opening in the prison and a second mission), 17 of 22 windows of 300 frames measured 29.7 FPS or more. The other five were between 24.3 and 29.0 FPS: the lowest loaded the second mission, three held a single pause of 0.4 to 1.9 s, and one had 23 frames over 50 ms. The GPU was 5–11% busy and no thread used more than 18% of a core. Metal used up to 2.0 GB in that run, and up to 2.9 GB in the longer recording runs that opened one mission after another.

## Technical notes

The [manifest](potc3_manifest.toml) names the `setjmp` and `longjmp` functions and translates `vexptefp` exactly. [game_fixes.cpp](game_fixes.cpp) holds the hooks into the game's code.

### Two functions behind a thunk

The game crashed at launch on a call to a function that was never translated. It is three instructions long and follows a thunk that adjusts a pointer and then branches to the very next instruction, so codegen took it for the thunk's tail. The manifest names it, and one more like it.

### Options that broke the next launch

The game keeps its options as profile settings, three of them blocks of its own. It saves 1,024 bytes in each, but such a setting holds at most 1,000, and the game sizes its buffer for that. The runtime stores and returns all 1,024, so reading them back on the next launch wrote 88 bytes past the buffer and destroyed the bookkeeping of the game's small-object heap. With a save present, 12 of 18 test starts crashed a moment after Start on the title; without one, none of 3 did. The hook on `sub_82510E38` makes the game ask for 256 bytes more. After it, 4 of 4 starts reached the menu, as have the launches since.

### A green line around the films

Every film, and the film behind the menus, had a green line one pixel wide along the top and left. The game draws a film's three colour planes with coordinates that start exactly on the edge and with wrapping on, so the first row and column mix with the opposite edge. Televisions of the time cut that part off. The hook on `sub_8244D200` makes film textures, and only those, stop at their edge.

### Waiting for the GPU

The Direct3D library in the game checks whether the GPU has caught up (`sub_822AF608`) and calls the check again at once while the answer is "not yet". Its pauses translate to nothing. The hook yields to other threads for the first millisecond of a wait and then sleeps 0.1 ms between checks.

### Shader compilation

The app merges bundled recordings into its cache and displays **Preparing shaders** while Metal builds stored pipelines. A previously unseen shader can pause the game on first use. The bundled store was recorded on the Mac in all the worlds named above. It holds 378 shaders and 1,358 pipelines; the first session on the phone needed 7 shaders and 50 pipelines more. On macOS the store is under `~/Library/Caches/rexgpu-xenos-metal/shaders/shareable/`. Use [the merge tool](tools/merge_shader_store.py) with only this title's recordings. Keep the files private because they contain game code.

### Opening any mission

The executable still contains a Lua interpreter with the developers' functions. The Mac test build runs Lua given to the scripted gamepad, calls the game's own `GameFlow_LoadWorld` with a mission's ID, and turns on the debug switches for an invincible player. This is how the missions were checked and their shaders recorded. A mission must not be opened before the main menu is there: the front end is still loading then and the game runs out of room. The phone build does not contain these commands.

### Occlusion queries

The renderer's iOS default (`fast`) was compared with `strict` on the Mac in two standing scenes, 12 pictures each. The pictures changed by the same small amounts with both.

### Leaving the app

On iOS the app asks the Metal driver to finish its work and stop (`RexMetalSetPaused`) when it loses the foreground, and resumes it on return. On the Mac the scripted gamepad makes the same call: pauses of 5 s, 0.2 s, 0.1 s, 25 s and 45 s each reported the GPU idle, and the game went on.

### Runtime patches

| Patch | Purpose |
| --- | --- |
| [0001](runtime-patches/0001-darwin-vm-region.patch) | Memory region queries on Darwin |
| [0002](runtime-patches/0002-ios-runtime-build.patch) | Build the runtime libraries for iPhoneOS |
| [0003](runtime-patches/0003-ios-metal-presentation.patch) | Present through the UIKit window's Metal layer |
| [0004](runtime-patches/0004-ios-guest-memory.patch) | Guest memory backing on iOS |
| [0005](runtime-patches/0005-stream-large-disc-images.patch) | Read large disc images in chunks when a whole-file mapping fails |
| [0006](runtime-patches/0006-ios-gpu-timing.patch) | GPU timing for the HUD |
| [0007](runtime-patches/0007-sdl-display-pixel-density.patch) | Selectable output pixel density |
| [0008](runtime-patches/0008-integer-resolve-destinations.patch) | Correct integer-format render-target copies |
| [0009](runtime-patches/0009-readback-size-limit.patch) | `gpu.xenos.readback_resolve_max_kb` |
| [0010](runtime-patches/0010-idle-yield-sleep.patch) | Idle workers sleep instead of spinning |
| [0011](runtime-patches/0011-guest-memory-uploads-at-submission-start.patch) | `gpu.vulkan.upload_guest_memory_at_submission_start` |
| [0012](runtime-patches/0012-pause-gpu-while-inactive.patch) | Stop GPU work while the app is not active |
| [0013](runtime-patches/0013-resolve-to-texture.patch) | `gpu.xenos.resolve_to_texture` |
| [0014](runtime-patches/0014-no-placeholder-pipelines.patch) | No render-thread stalls for shader compilation |
| [0015](runtime-patches/0015-reset-gpu-ring-on-initialization.patch) | Reset both GPU ring positions when a ring is initialized again |
| [0016](runtime-patches/0016-memexport-readback-changed-words.patch) | Copy back only the words a shader export changed |
| [0017](runtime-patches/0017-stream-large-packages.patch) | Read large STFS packages in chunks when a whole-file mapping fails |

Patches 0008, 0009 and 0011–0016 apply to the Vulkan fallback. On Metal, the app calls `RexMetalSetPaused` when it loses foreground access.

## Repository layout

| Path | Contents |
| --- | --- |
| `ios-app/`, `ios-cpu/` | UIKit host, controls, audio and CPU build |
| `mac-app/` | Windowed test host and scripted SDL gamepad |
| `metal-driver/` | Renderer adapter, patches and build scripts |
| `tools/`, `templates/` | Disc verification, shader merging and registration template |
| `local/` | Ignored private build files |

## License

The runtime patches and registration template retain the [ReXGlue license](third-party/ReXGlue-LICENSE). The driver headers mirror XeniOS and Xenia interfaces and retain their [license notice](third-party/XeniOS-LICENSE). The game and its assets belong to their respective owners.
