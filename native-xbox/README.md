# Xbox controller — clean rewrite, stage 1

The former controller implementation is archived on branch backup-xbox-control-17. This branch starts over with a single Android controller, an atomic input snapshot and a small Unity adapter. It uses the same verified original APK packaging, signing and original network code. No game assets or services are changed.

Stage 1 controls:
- Left stick: walking, 9 m/s maximum, radial dead zone.
- Right stick: proportional yaw and pitch (150/100 degrees per second).
- B: one grounded jump per press, no automatic repeat.

No custom A, X, Y, LB, RB, L3, R3, LT, RT, Share, D-pad, menu or third-person features are installed. No custom grip/hand poses, fallback input merger, extra camera/render hooks, custom fixed-update hook or diagnostic UI. Original game functionality remains outside the controller layer.

The original VR Player.Update is suspended only during an active controller session, following the separation in the reconstructed DesktopTestRig. Capsule state is saved and restored; scripted KillCam ownership is respected. The original controller is released on disconnect or Activity pause. Original event forwarding is unchanged.

Host regression tests: python3 native-xbox/tests/test_reduced_controls.py. The build workflow runs these before compiling the APK. These tests cover pure input/math and do not certify actual Unity movement, jumping, rendering or long-session stability.

Advance to stage 2 only after the user confirms the three controls on a real device, including a long-session test with simultaneous walking, looking and jumping. Then add at most three controls in the next revision. Full APK is the canonical test artifact; a delta is only generated from an explicitly identified base build.
