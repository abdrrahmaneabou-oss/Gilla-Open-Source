# Gilla Redux Xbox (Android, experimental / local play)

This branch adds a separate Android controller adapter without editing Photon, PlayFab, authentication or matchmaking. Backend configuration remains as shipped in the public source (empty); existing online service is not included. It retains OpenXR rendering and the original VR controls when Xbox mode is disabled.

## Start
- Connect a standard Xbox-compatible controller before opening the game in MiruXR. A native Unity Gamepad is detected automatically on Android.
- If MiruXR exposes virtual XR controllers instead of a native gamepad, hold both thumbstick clicks (L3+R3) or X+Y for about 1.1 seconds. This attempts the XR input bridge; actual button/axis routing depends on MiruXR.
- Hold Menu+View on a native pad, or the XR chord, to switch back. Disconnecting the native controller restores the original VR rig. The in-game HUD and Unity log report activation.

## Controls
| Input | Action |
| --- | --- |
| Left stick | Camera-relative analog walking / horizontal and vertical motion while gripping a wall |
| Right stick | Smooth camera yaw and pitch, with radial deadzone and precision curve |
| L3 | Toggle run |
| R3 | Toggle crouch |
| A | Jump (ground or short coyote time); push off a wall when climbing |
| B | Headlamp (preserves existing lamp restrictions) |
| X | Press targeted computer keys, doors or mode buttons within reach |
| Y | Toggle climb mode |
| LT / RT | Analog left/right arm extension |
| LB / RB | Left/right grip to pick up items, or grip a reachable wall in climb mode |
| D-pad up/down | Increase/decrease camera sensitivity (native gamepad) |
| D-pad left/right | Decrease/increase stick deadzone (native gamepad) |

Climbing: face a wall, press Y, hold either shoulder button and use left stick to climb. Release the shoulder button to fall normally. Use A to jump away. The body is driven through the existing Rigidbody/capsule collision system; it does not teleport. Held items take priority over wall grips. A center dot indicates reachable button targets (green). Game/respawn/cutscene locks and disabled arms are respected. Walking and jumping use the values already present in DesktopTestRig; climbing is a new approximation, not the original arm-swing locomotion. Native gamepad mapping, XR fallback, rendering, and wall behavior require real-device testing.

## Build
Unity 6000.3.27f1 with Android Build Support, SDK/NDK and OpenJDK. Open the project, resolve packages, use **Gilla > Build Quest APK** or Unity batch mode with `-buildTarget Android -executeMethod GillaBuild.Apk`. Output: `Build/GillaRedux-Xbox.apk`, package `com.gillaredux.stripes.xbox`, ARM64/IL2CPP. The original Redux APK can remain installed. OpenXR is still required for this build; this is not a flat non-XR Android port.

## Smoke test (not yet run)
1. Install Xbox APK alongside original Redux; launch in MiruXR; verify HUD/log reports XBOX ON.
2. Test neutral-stick drift, both axes, camera pitch, run, crouch and jump without a wall.
3. Aim at a computer key, check dot color, press X once; test B once.
4. Reach and grip a nearby item using each arm; release it. Verify a disabled arm cannot grip.
5. Face a wall, enable Y, hold LB/RB; climb up/down/sideways, release to fall; A pushes off. Test a ledge and wall collision.
6. Disconnect the controller / toggle back; verify original VR tracking returns. Test pause/resume and respawn.
7. Verify no changes to Photon/PlayFab settings. Source still requires independent build/runtime validation.
