# Frontend ABI Comprehensive File-by-File Audit

Goal: Every frontend must talk exclusively through a clean, gated C99 ABI (no direct
access to emulator internals, no card-specific pass-throughs, no weak core->frontend hooks,
and no re-exported internal headers/symbols in the ABI).

## Progress Summary

- **Total Files in Scope:** 156
- **Reviewed:** 156 / 156
- **Needs Rework:** 0
- **Clean:** 156

## ABI Headers, Core Bridge & Boundary Files

### `src/core/LinAppleCore.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/core/LinAppleCore_Audio.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/core/LinAppleCore_Config.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/core/LinAppleCore_Controls.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/core/LinAppleCore_Debug.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/core/LinAppleCore_Input.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/core/LinAppleCore_Peripheral.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/core/LinAppleCore_Snapshot.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/core/LinAppleCore_Storage.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/core/LinAppleCore_Types.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean (`app_mode_logo` and `app_mode_exit` retained for `linapple_video_display_logo` and frontend event-loop signaling; zero `apple2/` includes, zero frontend-only UI chrome flags).

### `src/core/LinAppleCore_Video.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/core/linapple_core.map`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

## Shared Peripheral Contract Headers

### `src/apple2/peripherals/Peripheral_Types.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/apple2/peripherals/Peripheral_Audio.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/apple2/peripherals/Peripheral_Storage.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/apple2/peripherals/Peripheral_Controls.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

## Frontend Files (`src/frontends/**`)

### `src/frontends/common/AppArgs.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/AppArgs.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/AppConfig.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/AppController.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/AppController.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/AppEnvironment.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/AppEnvironment.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/AudioDumper.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/AudioDumper.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/AudioMixer.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/AudioMixer.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/ChangedRows.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/ChangedRows.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/ControlsFrontend.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/ControlsFrontend.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/FileBrowser.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/FileBrowser.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/FramePacer.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/FramePacer.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/Frontend.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/FrontendConfig.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/FrontendLog.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/FrontendState.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/FrontendState.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/FtpDialog.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/HarddiskFrontend.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/HarddiskFrontend.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/HelpText.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/HostSink.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/HostSink.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/JoystickConfig.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/JoystickConfig.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/JoystickHat.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/KeyboardMaps.c`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/KeyboardMaps.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/KeyboardTranslator.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/KeyboardTranslator.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/MouseFrontend.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/MouseFrontend.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/PrinterFrontend.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/PrinterFrontend.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/SaveStateManager.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/SaveStateManager.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/ScopedVideoFrame.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/StorageFrontend.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/StorageFrontend.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/SuperSerialFrontend.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/SuperSerialFrontend.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/Util_Hash.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/Util_Hash.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/ftp/FtpClient.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/ftp/FtpClient.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/ftp/FtpParser.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/ftp/FtpParser.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/ftp/FtpTypes.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/imgui/ImGuiApp.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/imgui/ImGuiApp.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/imgui/ImGuiBackend.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/imgui/ImGuiLauncher.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/imgui/ImGuiLauncher.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/imgui/ImGuiPanels.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/imgui/ImGuiPanels.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/sdl/AudioDevice.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/sdl/AudioDevice.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/sdl/DiskChoose_Decl.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/sdl/DiskSelect.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/sdl/DiskUI.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/sdl/DiskUI.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/sdl/FtpDialog.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/sdl/Harddisk.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/sdl/JoystickFrontend.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/sdl/JoystickFrontend.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/sdl/Keyboard.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/sdl/MainSession.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/sdl/MouseInput.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/common/sdl/MouseInput.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/headless/Main.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl1/DiskChoose.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl1/DiskChoose.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl1/Frame.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl1/Frame.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl1/Main.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl1/SDL_Asset.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl1/SDL_Asset.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl1/SDL_Input.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl1/SDL_Video.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl1/SDL_Video.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl1/SdlBackend.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl1/SdlPtr.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl2/DiskChoose.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl2/DiskChoose.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl2/Frame.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl2/Frame.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl2/Main.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl2/SDL_Asset.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl2/SDL_Asset.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl2/SDL_Input.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl2/SDL_Video.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl2/SDL_Video.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl2/SdlBackend.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl2/SdlPtr.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3-imgui/DiskChoose.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3-imgui/DiskChoose.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3-imgui/Frame.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3-imgui/Frame.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3-imgui/Main.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3-imgui/SDL_Asset.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3-imgui/SDL_Asset.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3-imgui/SDL_Input.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3-imgui/SDL_Video.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3-imgui/SDL_Video.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3-imgui/Sdl3Gui.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3-imgui/Sdl3GuiImGui.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3-imgui/SdlBackend.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3-imgui/SdlPtr.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3/DiskChoose.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3/DiskChoose.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3/Frame.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3/Frame.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3/Main.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3/SDL_Asset.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3/SDL_Asset.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3/SDL_Input.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3/SDL_Video.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3/SDL_Video.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3/SdlBackend.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/sdl3/SdlPtr.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/tui/Main.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/tui/TuiAudio.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/tui/TuiAudio.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/tui/TuiDiskSelect.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/tui/TuiDiskSelect.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/tui/TuiInput.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/tui/TuiInput.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/tui/TuiShapeDetector.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/tui/TuiShapeDetector.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/tui/TuiTerminal.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/tui/TuiTerminal.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/tui/TuiVideo.cpp`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

### `src/frontends/tui/TuiVideo.h`
- [x] Reviewed
- [ ] Needs Rework
- **Findings:**
  - None — clean.

