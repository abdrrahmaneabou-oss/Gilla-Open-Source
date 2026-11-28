# Xbox Native experimental v0.1

This branch patches the published Gilla Redux v0.1.0 Android APK without Unity Editor or Unity licensing. The APK SHA-256 is pinned to the exact supplied file. No online services, authentication, matchmaking, or game assets are modified.

Build manually via the **Native Xbox APK** GitHub Actions workflow, on branch xbox-native. Push-triggered builds are disabled while mappings are being finalized. Artifact: GillaRedux-Xbox-Native.apk. The original application ID is retained deliberately: Unity/OpenXR manifest and resources stay byte-for-byte unchanged. A different signing key prevents installing over an existing differently signed APK. Back up app data before replacing an installed version. This experimental build is for offline personal use.

Implemented (not yet runtime verified):
- Native Android gamepad input via Activity dispatch; original events still forwarded.
- Left stick walking; L3 arms sprint (walking 4.5 m/s; sprinting 7.5 m/s; returning the stick to center after moving cancels sprint), R3 toggles reduced walking speed (physical crouch not yet implemented).
- Right stick continuous proportional yaw/pitch in native and XR fallback (150°/s horizontal, 100°/s vertical, ±85° pitch); A grounded jump, B original lamp, LT/RT arm reach, LB/RB grip.
- View (standalone press/release) switches First Person ↔ Third Person, with a 0.25 s smooth transition, 2.4 m rear offset and 1.3 m view-relative elevation at level pitch, collision shortening, shared yaw/pitch and saved preference. The render-only camera preserves the original MainCamera and movement; the local mirror-body layer is shown when the camera is far enough back. Returns to original camera during death/freecam or controller deactivation; restores preferred view on reactivation. Menu + View remains the existing native-mode chord, not a perspective change. Native mode resets when activity pauses or controller disconnects.
- XR fallback: hold either stick beyond 45% for ~0.35 s, or press L3. Original snap turning is suppressed while active; the head tracking callback preserves pitch. L3 is also sampled through Unity Gamepad and XR primary axis click when available; other Xbox buttons remain unchanged.
- Runtime IL2CPP method lookup, no hard-coded game addresses.
- ShadowHook 2.0.1 hook on Unity's Player.Update; no managed physics calls from background worker.
- Logs tagged GillaXbox: native library load, hook results, first Unity frame, input mode.

- Share/Capture toggles Menu Mode. D-pad arrows select nearby visible original world buttons spatially, A calls their original Click handler, B presses an explicit nearby cancel/back key if available and exits. HUD shows mode and projected selected-button frame. Supports PressKey (map votes and computer keys), GillaDoorButton, GillaModeButton and BecomeMonsterButton. Share mappings are provisional (MEDIA_RECORD, BUTTON_1, F12); log unmapped key/scan codes and test the physical controller. Other bespoke drag/panel interfaces are not yet supported. No game pause or network changes.

Not yet included: physical crouch, climbing, aim-dot interaction, hand tracking-driver coordination, XR fallback grip/trigger/jump. Runtime verification on target Android/XR environment is required, especially local avatar rendering, URP/XR camera output, camera clipping and view persistence. No claim of working gameplay before testing.
