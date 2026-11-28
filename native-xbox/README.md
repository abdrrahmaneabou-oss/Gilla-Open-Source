# Xbox Native experimental v0.1

This branch patches the published Gilla Redux v0.1.0 Android APK without Unity Editor or Unity licensing. The APK SHA-256 is pinned to the exact supplied file. No online services, authentication, matchmaking, or game assets are modified.

Build via the **Native Xbox APK** GitHub Actions workflow, on branch xbox-native. Artifact: GillaRedux-Xbox-Native.apk. The original application ID is retained deliberately: Unity/OpenXR manifest and resources stay byte-for-byte unchanged. A different signing key prevents installing over an existing differently signed APK. Back up app data before replacing an installed version. This experimental build is for offline personal use.

Implemented (not yet runtime verified):
- Native Android gamepad input via Activity dispatch; original events still forwarded.
- Left stick walking; L3 toggles sprint, R3 toggles reduced walking speed (physical crouch not yet implemented).
- Right stick yaw/pitch, A grounded jump, B original lamp, LT/RT arm reach, LB/RB grip.
- Menu + View toggles native mode. Native mode resets when activity pauses or controller disconnects.
- XR fallback: hold left stick beyond 45% for ~0.35 s; original XR turning remains active. XR fallback does not yet implement Xbox buttons.
- Runtime IL2CPP method lookup, no hard-coded game addresses.
- ShadowHook 2.0.1 hook on Unity's Player.Update; no managed physics calls from background worker.
- Logs tagged GillaXbox: native library load, hook results, first Unity frame, input mode.

Not yet included: physical crouch, climbing, aim-dot interaction, tracking-driver coordination, XR fallback grip/trigger/jump. Runtime verification on target Android/XR environment is required. No claim of working gameplay before testing.
