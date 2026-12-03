// Local Android gamepad adapter. Does not touch authentication, matchmaking or networking.
using System;
using System.Collections.Generic;
using UnityEngine;
using UnityEngine.InputSystem;
using UnityEngine.XR;
using XRDevice = UnityEngine.XR.InputDevice;
using XRUsage = UnityEngine.XR.CommonUsages;
using Player = GorillaLocomotion.Player;

[DefaultExecutionOrder(-120)]
public sealed class XboxRig : MonoBehaviour
{
    public static bool Active { get { return instance != null && instance.active; } }
    public static bool Owns(Player player) { return Active && instance.rig == player; }
    public static bool LampPressed { get { return Active && !instance.paused && !instance.blocked && instance.input.b; } }
    private static XboxRig instance;
    private Player rig;
    private Rigidbody body;
    private Transform head;
    private CapsuleCollider capsule;
    private bool active, fromXR, autoBlocked, paused, blocked, wasBlocked, switching;
    private bool sprint, crouch, climbMode, climbing, chordLatched;
    private bool vrWasEnabled, gravityWas, kinematicWas, capsuleWasEnabled, capsuleWasTrigger;
    private RigidbodyConstraints constraintsWas;
    private RigidbodyInterpolation interpolationWas;
    private Vector3 capsuleCenterWas;
    private float capsuleHeightWas;
    private int capsuleDirectionWas;
    private Vector3 capsulePositionWas;
    private Quaternion capsuleRotationWas;
    private readonly List<Behaviour> drivers = new List<Behaviour>();
    private struct Pose { public Transform t; public Vector3 p; public Quaternion r; }
    private readonly List<Pose> poses = new List<Pose>();
    private readonly RaycastHit[] hits = new RaycastHit[64];
    private struct Pad
    {
        public Vector2 move, look;
        public float lt, rt;
        public bool a, b, x, y, lb, rb, l3, r3, start, back, up, down, left, right;
    }
    private Pad input, previous;
    private Vector2 move, look;
    private Vector3 wish;
    private float yaw, pitch, eyeHeight, jumpUntil = -1f, groundAt = -10f, climbAt = -10f, chordTime;
    private float sensitivity = 1f, deadzone = .16f;
    private Vector3 wallNormal, leftContact, rightContact;
    private bool leftOn, rightOn;
    private GameObject dot;
    private Material dotMaterial;
    private Renderer dotRenderer;
    private const float WalkSpeed = 4.5f, RunSpeed = 7.5f, ClimbSpeed = 2.8f, JumpHeight = 2f;
    private const float Accel = 40f, AirAccel = 12f;

    // Called after the actual local player has initialized its existing VR rig.
    public static void Attach(Player player)
    {
        if (Application.platform != RuntimePlatform.Android || player == null) return;
        XboxRig x = player.GetComponent<XboxRig>();
        if (x == null) x = player.gameObject.AddComponent<XboxRig>();
        x.rig = player;
    }

    private void Awake() { rig = GetComponent<Player>(); instance = this; }
    private void Start()
    {
        sensitivity = Mathf.Clamp(PlayerPrefs.GetFloat("XboxLookSensitivity", 1f), .35f, 2.5f);
        deadzone = Mathf.Clamp(PlayerPrefs.GetFloat("XboxDeadzone", .16f), .08f, .35f);
    }

    private static Gamepad NativePad()
    {
        return Gamepad.current != null ? Gamepad.current : (Gamepad.all.Count > 0 ? Gamepad.all[0] : null);
    }
    private static bool Bool(XRDevice d, InputFeatureUsage<bool> use)
    { return d.isValid && d.TryGetFeatureValue(use, out bool value) && value; }
    private static float Axis(XRDevice d, InputFeatureUsage<float> use)
    { return d.isValid && d.TryGetFeatureValue(use, out float value) ? Mathf.Clamp01(value) : 0f; }
    private static Vector2 Stick(XRDevice d)
    { return d.isValid && d.TryGetFeatureValue(XRUsage.primary2DAxis, out Vector2 value) ? value : Vector2.zero; }
    private static bool ReadXR(out Pad p)
    {
        p = default;
        XRDevice l = InputDevices.GetDeviceAtXRNode(XRNode.LeftHand);
        XRDevice r = InputDevices.GetDeviceAtXRNode(XRNode.RightHand);
        if (!l.isValid || !r.isValid) return false;
        p.move = Stick(l); p.look = Stick(r);
        p.a = Bool(r, XRUsage.primaryButton); p.b = Bool(r, XRUsage.secondaryButton);
        p.x = Bool(l, XRUsage.primaryButton); p.y = Bool(l, XRUsage.secondaryButton);
        p.l3 = Bool(l, XRUsage.primary2DAxisClick); p.r3 = Bool(r, XRUsage.primary2DAxisClick);
        p.lt = Axis(l, XRUsage.trigger); p.rt = Axis(r, XRUsage.trigger);
        p.lb = Bool(l, XRUsage.gripButton) || Axis(l, XRUsage.grip) > .65f;
        p.rb = Bool(r, XRUsage.gripButton) || Axis(r, XRUsage.grip) > .65f;
        return true;
    }
    private static Pad ReadNative(Gamepad g)
    {
        return new Pad {
            move = g.leftStick.ReadValue(), look = g.rightStick.ReadValue(),
            a = g.buttonSouth.isPressed, b = g.buttonEast.isPressed,
            x = g.buttonWest.isPressed, y = g.buttonNorth.isPressed,
            lb = g.leftShoulder.isPressed, rb = g.rightShoulder.isPressed,
            lt = g.leftTrigger.ReadValue(), rt = g.rightTrigger.ReadValue(),
            l3 = g.leftStickButton.isPressed, r3 = g.rightStickButton.isPressed,
            start = g.startButton.isPressed, back = g.selectButton.isPressed,
            up = g.dpad.up.isPressed, down = g.dpad.down.isPressed,
            left = g.dpad.left.isPressed, right = g.dpad.right.isPressed
        };
    }
    private Vector2 Dead(Vector2 v, bool curve)
    {
        float m = Mathf.Min(v.magnitude, 1f);
        if (m <= deadzone) return Vector2.zero;
        float a = (m-deadzone)/(1f-deadzone);
        if (curve) a = a*a*.65f + a*.35f;
        return v.normalized*a;
    }
    private float Height { get { return (crouch ? .95f : 1.5f) * Mathf.Clamp(MonsterPlayer.ApeSize, .45f, 2f); } }
    private float Reach { get { return Mathf.Clamp(rig.maxArmLength, .25f, 2.5f); } }
    private void Notice(string top, string bottom)
    { if (GillaHud.Instance != null) GillaHud.Instance.Show(top, bottom); Debug.Log("[XboxRig] "+top+" "+bottom); }

    private void SavePose(Transform t)
    {
        if (t == null || t == transform) return;
        foreach (Pose p in poses) if (p.t == t) return;
        poses.Add(new Pose {t=t,p=t.localPosition,r=t.localRotation});
    }
    private bool EnablePad(bool xr, Pad initial)
    {
        if (GameBusy() || rig == null || rig.headCollider == null || rig.bodyCollider == null ||
            rig.leftHandTransform == null || rig.rightHandTransform == null) return false;
        body = rig.GetComponent<Rigidbody>();
        if (body == null) return false;
        head = rig.headCollider.transform;
        capsule = rig.bodyCollider;
        if (head == transform) return false;
        vrWasEnabled = rig.enabled;
        gravityWas = body.useGravity; kinematicWas = body.isKinematic;
        constraintsWas = body.constraints; interpolationWas = body.interpolation;
        capsuleWasEnabled = capsule.enabled; capsuleWasTrigger = capsule.isTrigger;
        capsuleCenterWas = capsule.center; capsuleHeightWas = capsule.height; capsuleDirectionWas = capsule.direction;
        capsulePositionWas = capsule.transform.localPosition; capsuleRotationWas = capsule.transform.localRotation;
        poses.Clear(); drivers.Clear();
        SavePose(head); SavePose(rig.leftHandTransform); SavePose(rig.rightHandTransform);
        SavePose(rig.leftHandFollower); SavePose(rig.rightHandFollower);
        // Keep the XR display running, but stop transform pose writers on the local rig.
        foreach (Behaviour driver in GetComponentsInChildren<Behaviour>(true))
        {
            if (driver == null || !driver.enabled) continue;
            string type = driver.GetType().Name;
            if (type != "TrackedPoseDriver") continue;
            Transform t = driver.transform;
            if (t == head || t.IsChildOf(head) || head.IsChildOf(t) ||
                t == rig.leftHandTransform || t.IsChildOf(rig.leftHandTransform) || rig.leftHandTransform.IsChildOf(t) ||
                t == rig.rightHandTransform || t.IsChildOf(rig.rightHandTransform) || rig.rightHandTransform.IsChildOf(t))
            { drivers.Add(driver); SavePose(t); driver.enabled = false; }
        }
        fromXR = xr; active = true; blocked = false; wasBlocked = false; switching = false;
        sprint = crouch = climbMode = climbing = false;
        eyeHeight = Height;
        yaw = (Quaternion.Inverse(transform.rotation)*head.rotation).eulerAngles.y;
        float x = (Quaternion.Inverse(transform.rotation)*head.rotation).eulerAngles.x;
        pitch = Mathf.Clamp(x > 180f ? x-360f : x, -80f, 80f);
        input = previous = initial;
        ClearMotion(); ConfigureBody(); CreateDot();
        rig.enabled = false;
        GillaSticks.DeskOn = true;
        MonsterPlayer.TestGrips = 0;
        ApplyPose();
        if (rig.leftHandFollower != null && rig.rightHandFollower != null) rig.InitializeValues();
        Application.onBeforeRender += RenderPose;
        Notice("XBOX ON", xr ? "XR input bridge" : "Native gamepad");
        return true;
    }
    private void ConfigureBody()
    {
        body.isKinematic = false; body.useGravity = true;
        body.constraints = RigidbodyConstraints.FreezeRotation;
        body.interpolation = RigidbodyInterpolation.Interpolate;
        capsule.enabled = true; capsule.isTrigger = false; capsule.direction = 1;
    }
    private void ClearMotion()
    {
        wish = Vector3.zero; move = look = Vector2.zero;
        jumpUntil = -1f; groundAt = climbAt = -10f; climbing = leftOn = rightOn = false;
        GillaSticks.DeskLeft = Vector2.zero;
        if (active) MonsterPlayer.TestGrips = 0;
    }
    private void DisablePad(bool manual)
    {
        if (!active) return;
        active = false; autoBlocked = manual;
        Application.onBeforeRender -= RenderPose;
        ClearMotion(); GillaSticks.DeskOn = false; MonsterPlayer.TestGrips = -1;
        if (dot != null) Destroy(dot); dot = null; dotRenderer = null;
        if (dotMaterial != null) Destroy(dotMaterial); dotMaterial = null;
        if (body != null)
        {
            if (!body.isKinematic) body.linearVelocity = Vector3.zero;
            body.useGravity = gravityWas; body.isKinematic = kinematicWas;
            body.constraints = constraintsWas; body.interpolation = interpolationWas;
        }
        if (capsule != null)
        {
            capsule.center = capsuleCenterWas; capsule.height = capsuleHeightWas; capsule.direction = capsuleDirectionWas;
            capsule.enabled = capsuleWasEnabled; capsule.isTrigger = capsuleWasTrigger;
            if (capsule.transform != transform) { capsule.transform.localPosition = capsulePositionWas; capsule.transform.localRotation = capsuleRotationWas; }
        }
        foreach (Pose p in poses) if (p.t != null) { p.t.localPosition = p.p; p.t.localRotation = p.r; }
        foreach (Behaviour driver in drivers) if (driver != null) driver.enabled = true;
        poses.Clear(); drivers.Clear();
        if (rig != null) { rig.enabled = vrWasEnabled; if (vrWasEnabled && rig.headCollider != null && rig.leftHandTransform != null && rig.rightHandTransform != null && rig.leftHandFollower != null && rig.rightHandFollower != null) rig.InitializeValues(); }
        Notice("XBOX OFF", "Original VR controls");
    }
    private bool GameBusy()
    { return GillaFreecam.On || (KillCam.Local != null && KillCam.Local.Busy) || (rig != null && rig.disableMovement); }

    private void Update()
    {
        if (rig == null || paused) return;
        Gamepad native = NativePad();
        Pad xr; bool xrOK = ReadXR(out xr);
        Pad n = native != null ? ReadNative(native) : default;
        // Native: Menu + View. XR-only bridges: hold both stick clicks OR X+Y.
        bool nativeChord = native != null && n.start && n.back;
        bool xrChord = xrOK && ((xr.l3 && xr.r3) || (xr.x && xr.y));
        bool chord = nativeChord || xrChord;
        switching = chord;
        if (!chord) { chordTime = 0f; chordLatched = false; }
        else if (!chordLatched)
        {
            chordTime += Time.unscaledDeltaTime;
            if (chordTime >= 1.1f)
            {
                chordLatched = true;
                if (active) { if (!GameBusy()) DisablePad(true); return; }
                if (nativeChord) EnablePad(false,n); else EnablePad(true,xr);
                return;
            }
        }
        if (!active)
        {
            if (native == null) autoBlocked = false;
            if (native != null && !autoBlocked && !chord) EnablePad(false,n);
            return;
        }
        if ((!fromXR && native == null) || (fromXR && !xrOK))
        { if (GameBusy()) { ClearMotion(); return; } DisablePad(false); return; }
        input = fromXR ? xr : n;
        blocked = GameBusy();
        if (blocked || chord)
        {
            ClearMotion(); previous = input; if (dotRenderer != null) dotRenderer.enabled = false;
            if (chord && !blocked && body != null) body.useGravity = true;
            return;
        }
        if (input.l3 && !previous.l3) sprint = !sprint;
        if (input.r3 && !previous.r3) { crouch = !crouch; if(crouch) sprint=false; }
        if (input.y && !previous.y)
        {
            climbMode = !climbMode;
            Notice(climbMode ? "CLIMB MODE" : "WALK MODE", climbMode ? "Hold LB/RB on a wall; left stick climbs" : "Left stick moves");
        }
        float ds = (input.up&&!previous.up ? .15f : 0f) - (input.down&&!previous.down ? .15f : 0f);
        float dd = (input.right&&!previous.right ? .02f : 0f) - (input.left&&!previous.left ? .02f : 0f);
        if (ds != 0 || dd != 0)
        {
            sensitivity = Mathf.Clamp(sensitivity+ds,.35f,2.5f); deadzone = Mathf.Clamp(deadzone+dd,.08f,.35f);
            PlayerPrefs.SetFloat("XboxLookSensitivity", sensitivity); PlayerPrefs.SetFloat("XboxDeadzone",deadzone); PlayerPrefs.Save();
            Notice("CONTROLLER", "Look "+sensitivity.ToString("0.00")+" / deadzone "+deadzone.ToString("0.00"));
        }
        move = Dead(input.move,false); look = Dead(input.look,true);
        yaw = Mathf.Repeat(yaw + look.x*180f*sensitivity*Time.unscaledDeltaTime,360f);
        pitch = Mathf.Clamp(pitch-look.y*125f*sensitivity*Time.unscaledDeltaTime,-80f,80f);
        Quaternion flat = transform.rotation * Quaternion.Euler(0f,yaw,0f);
        wish = Vector3.ProjectOnPlane(flat*new Vector3(move.x,0f,move.y),Vector3.up);
        wish = Vector3.ClampMagnitude(wish,1f)*(crouch?2.2f:sprint?RunSpeed:WalkSpeed);
        if (input.a && !previous.a) jumpUntil = Time.time+.14f;
        eyeHeight = Mathf.MoveTowards(eyeHeight,Height,4f*Time.deltaTime);
        GillaSticks.DeskOn = true; GillaSticks.DeskLeft = move;
        MonsterPlayer.TestGrips = (input.lb&&!rig.leftHandDisabled ? 1:0) | (input.rb&&!rig.rightHandDisabled ? 2:0);
        ApplyPose();
        UpdateAim(input.x&&!previous.x);
        previous = input;
    }

    private bool OwnCollider(Collider c)
    { return c == null || c.attachedRigidbody == body || c.transform.IsChildOf(transform); }
    private int SolidMask { get { int m = rig.locomotionEnabledLayers.value; return m == 0 ? ~0 : m; } }
    private bool SolidCast(Vector3 origin, float radius, Vector3 dir, float length, int mask, out RaycastHit best, bool floor=false)
    {
        best=default; float distance=float.PositiveInfinity;
        if (length<=.001f || dir.sqrMagnitude<.001f) return false;
        int n=Physics.SphereCastNonAlloc(origin,radius,dir.normalized,hits,length,mask,QueryTriggerInteraction.Ignore);
        for (int i=0;i<n;i++)
        {
            RaycastHit h=hits[i];
            if (OwnCollider(h.collider) || h.distance>=distance || (floor&&h.normal.y<.55f)) continue;
            best=h; distance=h.distance;
        }
        return distance<float.PositiveInfinity;
    }
    private bool Wall(bool right, out RaycastHit hit)
    {
        hit=default;
        if (right ? rig.rightHandDisabled || !input.rb || GillaHands.Holding(1)!=null || GillaHands.Reaches(1) :
                    rig.leftHandDisabled || !input.lb || GillaHands.Holding(0)!=null || GillaHands.Reaches(0)) return false;
        Quaternion flat=transform.rotation*Quaternion.Euler(0f,yaw,0f);
        Vector3 origin=head.position + flat*new Vector3(right ? .23f : -.23f,-.22f,0f);
        Vector3 forward=Vector3.ProjectOnPlane(head.forward,Vector3.up).normalized;
        if (!SolidCast(origin,.065f,forward,Reach*.92f,SolidMask,out hit)) return false;
        return Mathf.Abs(hit.normal.y)<.65f && Vector3.Dot(hit.normal,forward)<-.25f;
    }
    private void FixedUpdate()
    {
        if (!active || body==null || paused) return;
        if (GameBusy()) { wasBlocked=true; ClearMotion(); return; }
        if (wasBlocked)
        {
            wasBlocked=false; ConfigureBody(); rig.enabled=false;
            yaw=(Quaternion.Inverse(transform.rotation)*head.rotation).eulerAngles.y; pitch=0f;
        }
        if (rig.enabled) rig.enabled=false;
        if (body.isKinematic) return;
        if (blocked || switching) { body.useGravity=true; return; }
        float h=Mathf.Max(.3f,eyeHeight);
        // Check clearance before standing; never expand the body into an overhead surface.
        if (!crouch && h>capsule.height*Mathf.Abs(capsule.transform.lossyScale.y)+.05f &&
            SolidCast(transform.position+Vector3.up*(h-.25f),.16f,Vector3.up,.25f,SolidMask,out RaycastHit ceiling))
        { crouch=true; eyeHeight=Mathf.Min(eyeHeight,capsule.height*Mathf.Abs(capsule.transform.lossyScale.y)); h=eyeHeight; }
        float scale=Mathf.Max(.01f,Mathf.Abs(capsule.transform.lossyScale.y));
        capsule.enabled=true; capsule.isTrigger=false; capsule.direction=1;
        capsule.height=Mathf.Max(capsule.radius*2f,h/scale);
        if (capsule.transform!=transform && capsule.transform!=head) capsule.transform.rotation=Quaternion.identity;
        capsule.center=capsule.transform.InverseTransformPoint(transform.position+Vector3.up*h*.5f);

        bool grounded=SolidCast(transform.position+Vector3.up*.32f,.18f,Vector3.down,.23f,SolidMask,out RaycastHit floor,true);
        if (grounded) groundAt=Time.time;
        RaycastHit l=default,r=default;
        leftOn=climbMode&&Wall(false,out l); rightOn=climbMode&&Wall(true,out r);
        climbing=leftOn||rightOn;
        if(leftOn) leftContact=l.point+l.normal*.045f;
        if(rightOn) rightContact=r.point+r.normal*.045f;
        if(climbing)
        {
            wallNormal=(leftOn&&rightOn ? (l.normal+r.normal).normalized : leftOn?l.normal:r.normal);
            climbAt=Time.time;
        }
        Vector3 velocity=body.linearVelocity;
        bool jump=jumpUntil>=Time.time;
        if (climbing && jump)
        {
            climbing=leftOn=rightOn=false; climbMode=false; climbAt=-10f; jumpUntil=-1f;
            body.useGravity=true;
            velocity=Vector3.ClampMagnitude(wallNormal*3f+Vector3.up*Mathf.Sqrt(2f*Mathf.Abs(Physics.gravity.y)*JumpHeight),RunSpeed);
        }
        else if (climbing)
        {
            body.useGravity=false;
            Vector3 sideways=Vector3.Cross(Vector3.up,wallNormal).normalized;
            // Orient the wall tangent consistently with the camera's right vector.
            if(Vector3.Dot(sideways,head.right)<0f) sideways=-sideways;
            Vector3 up=Vector3.ProjectOnPlane(Vector3.up,wallNormal).normalized;
            Vector3 target=Vector3.ClampMagnitude(sideways*move.x+up*move.y,1f)*ClimbSpeed;
            velocity=Vector3.MoveTowards(velocity,target,Accel*Time.fixedDeltaTime);
        }
        else
        {
            body.useGravity=true;
            Vector3 horizontal=Vector3.MoveTowards(new Vector3(velocity.x,0,velocity.z),wish,(grounded?Accel:AirAccel)*Time.fixedDeltaTime);
            velocity.x=horizontal.x; velocity.z=horizontal.z;
            if(jump && (Time.time-groundAt<=.11f || Time.time-climbAt<=.11f))
            {
                velocity.y=Mathf.Sqrt(2f*Mathf.Abs(Physics.gravity.y)*JumpHeight);
                groundAt=climbAt=-10f; jumpUntil=-1f;
            }
        }
        body.linearVelocity=velocity;
    }

    private void ApplyPose()
    {
        if (!active || head==null || GameBusy()) return;
        ApplyHead();
        SetHand(false,rig.leftHandTransform,rig.leftHandFollower,input.lt,leftOn,leftContact);
        SetHand(true,rig.rightHandTransform,rig.rightHandFollower,input.rt,rightOn,rightContact);
    }
    private void SetHand(bool right,Transform hand,Transform follower,float reach,bool contact,Vector3 point)
    {
        if(hand==null) return;
        bool disabled=right?rig.rightHandDisabled:rig.leftHandDisabled;
        float length=Mathf.Lerp(.42f,Mathf.Min(Reach*.86f,1.15f),Mathf.Clamp01(reach));
        float swing=(!climbMode && !(right?input.rb:input.lb)) ? Mathf.Sin(Time.time*(sprint?12f:8f)+(right?Mathf.PI:0))*move.magnitude*.07f : 0f;
        Vector3 desired=disabled?head.position:head.position+head.rotation*new Vector3(right ? .24f : -.24f,-.31f+swing,length);
        if(contact&&!disabled && Vector3.Distance(head.position,point)<=Reach) desired=point;
        else if(!disabled && SolidCast(head.position,.045f,desired-head.position,Vector3.Distance(head.position,desired),SolidMask,out RaycastHit hit))
            desired=hit.point+hit.normal*.045f;
        desired=head.position+Vector3.ClampMagnitude(desired-head.position,Reach);
        hand.position=desired; hand.rotation=head.rotation*Quaternion.Euler(-60f,0f,0f);
        if(follower!=null) { follower.position=desired; follower.rotation=hand.rotation; }
    }
    private void ApplyHead()
    {
        head.position=transform.position+Vector3.up*eyeHeight;
        head.rotation=transform.rotation*Quaternion.Euler(pitch,yaw,0f);
    }
    private void LateUpdate() { if(active&&!paused&&!blocked&&!switching) ApplyPose(); }
    // Before render, refresh only the head. No physics casts or input polling here.
    private void RenderPose() { if(active&&!paused&&!blocked&&!switching&&head!=null&&!GameBusy()) ApplyHead(); }

    private void CreateDot()
    {
        dot=GameObject.CreatePrimitive(PrimitiveType.Sphere); dot.name="XboxAimDot"; dot.layer=2;
        Collider c=dot.GetComponent<Collider>(); if(c!=null){c.enabled=false;Destroy(c);}
        dotRenderer=dot.GetComponent<Renderer>(); dotRenderer.shadowCastingMode=UnityEngine.Rendering.ShadowCastingMode.Off;
        Shader shader=Shader.Find("Universal Render Pipeline/Unlit"); if(shader==null)shader=Shader.Find("Unlit/Color");
        if(shader!=null){dotMaterial=new Material(shader);dotRenderer.sharedMaterial=dotMaterial;}
        dotRenderer.enabled=false;
    }
    private void UpdateAim(bool click)
    {
        if(dot==null || head==null) return;
        float range=Mathf.Min(Reach+.12f,1.8f);
        int n=Physics.RaycastNonAlloc(head.position,head.forward,hits,range,~0,QueryTriggerInteraction.Collide);
        float distance=range; Collider target=null;
        for(int i=0;i<n;i++)
        {
            RaycastHit hit=hits[i]; Collider c=hit.collider;
            if(OwnCollider(c)||hit.distance>=distance)continue;
            if(c.isTrigger&&c.GetComponentInParent<PressKey>()==null&&c.GetComponentInParent<GillaDoorButton>()==null&&c.GetComponentInParent<GillaModeButton>()==null)continue;
            distance=hit.distance; target=c;
        }
        PressKey key=target!=null?target.GetComponentInParent<PressKey>():null;
        GillaDoorButton door=target!=null?target.GetComponentInParent<GillaDoorButton>():null;
        GillaModeButton mode=target!=null?target.GetComponentInParent<GillaModeButton>():null;
        bool usable=key!=null||door!=null||mode!=null;
        dotRenderer.enabled=!climbing;
        dot.transform.position=head.position+head.forward*Mathf.Max(.12f,distance-.025f);
        dot.transform.localScale=Vector3.one*Mathf.Clamp(distance*.012f,.003f,.022f);
        if(dotMaterial!=null) dotMaterial.color=usable?Color.green:Color.white;
        if(!click || !usable || climbing) return;
        if(key!=null)key.Click(); else if(door!=null)door.Click(); else if(mode!=null)mode.Click();
    }
    private void OnApplicationPause(bool value)
    {
        paused=value; if(!active)return;
        ClearMotion(); if(value&&body!=null&&!body.isKinematic&&!GameBusy()) { body.useGravity=true; Vector3 vel=body.linearVelocity; body.linearVelocity=new Vector3(0f,Mathf.Min(vel.y,0f),0f); }
        if(!value)
        {
            Gamepad pad=NativePad(); Pad xr; ReadXR(out xr);
            previous=input=fromXR?xr:pad!=null?ReadNative(pad):default;
        }
    }
    private void OnDisable() { if(active) DisablePad(false); }
    private void OnDestroy() { if(instance==this)instance=null; }
}
