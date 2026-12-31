# Bloodvi

A native, lightweight local media player written in **Blood**. A quiet video-first interface, precise playback controls, and a consistent EN / RU / ES experience. The application uses SDL2/SDL_ttf for its native interface and libmpv/FFmpeg for decoding; no browser engine and no embedded web application.

Version **0.10.0** (first public preview). Original application source is licensed under GNU GPL version 3 only; see LICENSE and COPYRIGHT. The exact candidate Windows x64 app EXE is 783,360 bytes; the separate 19-DLL Full19 runtime closure is 54,462,464 bytes before compression. The small EXE is not the whole download.

## What works

- Local video and audio, including animated GIF and APNG (also APNG with a .png extension). Verified video combinations include MP4/H.264+AAC, MKV/HEVC Main and Main10, WebM/VP9, AVI/MPEG4, MOV/ProRes, TS/MPEG2, MKV/AV1, OGV/Theora and FLV/H.264. Verified audio: WAV, FLAC, MP3, AAC/M4A and Ogg Vorbis. Actual format support depends on the selected libmpv build; this is not a claim that every possible file or codec profile works. The exact Full19 runtime passed 94/94 native integrated checks on one Windows 11 x64 system, including verified software AV1 fallback at 4K60 (480 frames in 8 seconds, no reported decoder/renderer drops).
- Open a file with the native Windows chooser, drag files into the app, or enter a local path. Queue up to 24 files, choose an item, switch chapters, pause, seek precisely, and use fullscreen.
- Audio profiles: Standard (neutral), Cinema (dialogue-oriented EQ and dynamics), Games (presence and peak control), Music (subtle bass/air). Real processing, not just labels. Standard leaves processing off.
- Select actual audio and subtitle tracks. Add local SRT/ASS/SSA/VTT subtitles, adjust text subtitle size, audio/subtitle timing, playback speed, A–B repeat and step frames.
- Fit, Fill, Actual and aspect-ratio override. View actual media metadata, decoder status and dropped-frame counters when available.
- Save the current original video image to a new PNG path, without subtitles or interface. Existing files are not overwritten. The output is 8-bit PNG; HDR/16-bit fidelity is not claimed.
- Optional per-file resume history, disabled by default. Local, bounded and clearable. The language preference is independent of playback history.
- Native flat layout, smooth geometry and tabular numeric alignment. Three interface languages, including system-language fallback.

## Use

Run the executable and keep its assets and required runtime libraries together. Windows x64 and Linux x64 builds are separate. On Windows, the application was tested on Windows 11 x64. On Linux, compatible system SDL2/SDL2_ttf/libmpv libraries are required; do not run the Windows executable there.

| Input | Action |
| --- | --- |
| Space | Play / pause |
| Left / Right | Seek −5 / +5 seconds |
| Transport buttons | Seek −10 / +10 seconds |
| Up / Down | Volume |
| M | Mute |
| F, Escape | Fullscreen, close panel or exit fullscreen |
| Ctrl+O | Open file |
| Ctrl+Shift+S | Save video frame to PNG |
| A / S | Cycle audio / subtitles |
| [ / ] / 0 | Slower / faster / reset speed |
| . / , | Next / previous frame |
| L | Mark or clear A–B repeat |
| PgUp / PgDn | Previous / next queue item |
| Tab / Shift+Tab / Enter | Focus and activate primary controls |

On video playback, controls hide after inactivity and reappear on mouse movement or the first click. Audio playback keeps its visible controls responsive. Local media only; playlists/reference formats, remote streams, DRM and automatic subtitle scanning are not part of this version.

## Performance and privacy

The application is a small native executable, but the decoding runtime is a much larger dependency. Windows Auto decoding uses libmpv's vendor-neutral capability detection with copy-back acceleration and CPU fallback; actual D3D11VA copy-back was measured on one compatible NVIDIA GPU. Intel/AMD physical hardware coverage is not yet demonstrated. Video composition is not claimed to be zero-copy GPU rendering. No claim of VLC superiority or broad physical-hardware parity.

No accounts, telemetry, online service or network media features. Local resume entries contain local paths; history is opt-in and can be cleared. The Windows resume/PNG helpers enforce local path and no-overwrite/private-storage checks. This is not a general security sandbox for hostile media files; keep the upstream decoder current and do not open untrusted files indiscriminately.

## Build from source

The pinned compiler is **Anomaly Blood 0.0.28**: https://github.com/anomalyco/blood/releases/tag/v0.0.28 . Verify the published compiler archive SHA-256. The Windows native build requires an existing licensed x64 MSVC/Windows SDK toolchain and clang/lld-link (16+, verified clang 19). The scripts do not install or accept SDK terms.

Extract the exact verified Full19 runtime from the matching distribution and retain `full19-runtime-closure.json` from this source. From an x64 Visual Studio Native Tools prompt with PowerShell:

```powershell
.\build-windows-full19.ps1 -WorkRoot C:\path\to\new\bloodvi-build -LlvmBin C:\path\to\LLVM\bin -RuntimeRoot C:\path\to\Full19\bin -RuntimeClosure .\full19-runtime-closure.json
```

This path-parameter adaptation retains pinned official development archives for headers/import libraries and Blood/compiler inputs but copies only exact SHA-checked Full19 DLLs, never the older opaque upstream libmpv runtime DLL. The revised path-parameter recipe has not yet been rerun; the original compiled application and exact Full19 runtime were separately native-tested. See `WINDOWS-CANDIDATE.md`. Build in a fresh directory, no auto SDK installation or term acceptance. Do not substitute nonidentical rebuilt binaries into a verified package without retest.

Linux x64: install compatible system development packages for SDL2, SDL2_ttf and libmpv using your distribution's normal package manager, and clang 16+. With the pinned Blood compiler on PATH, create local `vendor/include` and `vendor/lib` directories; provide the correct headers/import libraries if your environment needs explicit vendor paths. Then:

```sh
blood check
blood lint
blood test --engine vm
blood build --release -o bloodvi
```

The previous numeric patch was compiled and tested on Debian 13 x64. The final Windows refinement requires separate Linux regression before a corresponding Linux release. Do not mix platform binaries or assume an installer is interchangeable.

## Verification and distribution

The development QA uses synthetic media only, real native SDL event dispatch, actual libmpv decoding and hidden native framebuffer captures. Four DPI geometry cases passed; simulated DPI and dummy rendering are not physical display or complete sound/device tests. Intel/AMD physical GPU, ARM64/x86, broad unusual-codec coverage and the final Linux refinement remain unverified. No universal performance or competitor-superiority claim.

Independent third-party licenses are in `legal/` and `assets/FONT-LICENSE.txt`. The release engine uses locked LGPL/permissive sources (mpv 0.42, FFmpeg 9.0.3, dav1d 1.5.5 and exact other components). The original verified runtime is unchanged; independent clean source rebuilding matched all 19 DLL import/export interfaces and configuration, not bit-identical except compiler runtimes.

Corresponding source/build configuration and installer sources must be available alongside the matching release. Exact release assets: [media corresponding source](https://github.com/SadButCuteDante/Bloodvi/releases/download/v0.10.0/Bloodvi-0.10.0-media-corresponding-source.zip), [toolchain corresponding source](https://github.com/SadButCuteDante/Bloodvi/releases/download/v0.10.0/Bloodvi-0.10.0-toolchain-corresponding-source.zip), [installer source](https://github.com/SadButCuteDante/Bloodvi/releases/download/v0.10.0/Bloodvi-0.10.0-installer-source.zip), [checksums](https://github.com/SadButCuteDante/Bloodvi/releases/download/v0.10.0/SHA256SUMS.txt). Keep all compatible LGPL libraries separable and replaceable, with the player closed; the application does not technically block modification or replacement. Copyright license permission does not settle regional codec patent obligations. The original Bloodvi application is licensed under GPL-3.0-only; third-party components retain their respective licenses.

`tests/` contains only original small synthetic media, plain subtitle text, and local smoke scripts. No recordings or music. The scripts use throwaway directories and dummy SDL where indicated; this is not physical output validation. See `tests/README.md`.

## Кратко по-русски

Bloodvi — нативный локальный плеер на Blood: видео, аудио и GIF/APNG, удобные дорожки и субтитры, четыре звуковых профиля, очередь, точная перемотка и сохранение кадра. Интерфейс на русском, английском и испанском. История включается только по желанию. Обычная версия остаётся компактной; дополнительные студийные инструменты не входят в этот выпуск.
