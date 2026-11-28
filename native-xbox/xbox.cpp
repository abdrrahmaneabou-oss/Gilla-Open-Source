#include <jni.h>
#include <android/log.h>
#include <dlfcn.h>
#include <shadowhook.h>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <thread>
#include <mutex>
#include <cstring>
#include <unordered_map>
#include <string>
#include <cstdint>
#include <initializer_list>
#include <vector>
#include <cstdio>
#include <iterator>
#include <atomic>

#define LOG(...) __android_log_print(ANDROID_LOG_INFO,"GillaXbox",__VA_ARGS__)
struct Vec2 { float x=0,y=0; };
struct Vec3 { float x=0,y=0,z=0; Vec3 operator+(Vec3 b)const{return{x+b.x,y+b.y,z+b.z};} Vec3 operator*(float f)const{return{x*f,y*f,z*f};} };
struct Quat { float x=0,y=0,z=0,w=1; };
// Unity Matrix4x4 value type: four contiguous columns, 16 floats.
struct Mat4 { float m[16]={}; };
static_assert(sizeof(Mat4)==64,"Unity Matrix4x4 layout");
struct Pad { float x=0,y=0,rx=0,ry=0,lt=0,rt=0; unsigned bits=0,known=0,axes=0,rawSequence=0,rawBit=0; bool present=false,modeChord=false; };
static Pad input;
static constexpr unsigned ShareBit=1024, UpBit=2048, DownBit=4096, LeftBit=8192, RightBit=16384;
static constexpr unsigned MenuBits=ShareBit|UpBit|DownBit|LeftBit|RightBit|3;
static constexpr unsigned QueuedBits=MenuBits|4|8|16|32|64|128|512;
static constexpr float AimOn=.12f,AimOff=.08f;
static bool aimLatched(float v,bool was){return v>=(was?AimOff:AimOn);}
static unsigned reachSelection(float lt,float rt){return (lt>=AimOn?1u:0u)|(rt>=AimOn?2u:0u);}
static bool nativeLeftAim=false,nativeRightAim=false;
static unsigned pendingReleased=0;
static unsigned pendingGripSelection=0;
static unsigned pendingMenuEdges=0;
static unsigned inputResetSerial=0;
static JavaVM* vm=nullptr;
static jclass bridgeClass=nullptr;
static jmethodID hudMethod=nullptr,inputHudMethod=nullptr;
static bool menuMode=false,menuBConsumed=false;
static float menuScanClock=0;
static int chosenId=0;

static std::mutex lock;
static Pad readFrame(unsigned& edges,unsigned& released,unsigned& selected,unsigned& reset){std::lock_guard<std::mutex> g(lock);edges=pendingMenuEdges;released=pendingReleased;selected=pendingGripSelection;reset=inputResetSerial;pendingMenuEdges=pendingReleased=pendingGripSelection=0;return input;}
static bool finite(float f){return std::isfinite(f);}
static float clamp(float x,float lo,float hi){return finite(x)?std::clamp(x,lo,hi):0.f;}
static Pad snapshot(){std::lock_guard<std::mutex> g(lock);return input;}
extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeState(JNIEnv*,jclass,jfloat x,jfloat y,jfloat rx,jfloat ry,jfloat lt,jfloat rt,jint axes,jint bits,jint known,jint sequence,jint rawBit,jboolean modeChord){
    std::lock_guard<std::mutex> g(lock);
    unsigned rising=unsigned(bits)&~input.bits;
    pendingMenuEdges|=rising&QueuedBits;
    pendingReleased|=(input.bits&~unsigned(bits))&QueuedBits;
    if(axes&4)nativeLeftAim=aimLatched(clamp(lt,0,1),nativeLeftAim);else nativeLeftAim=false;
    if(axes&8)nativeRightAim=aimLatched(clamp(rt,0,1),nativeRightAim);else nativeRightAim=false;
    if(rising&1){
        // Capture the trigger selection at A-down, not at a later Unity frame.
        // Bits 2/3 record which analog channels were actually provided.
        pendingGripSelection=(nativeLeftAim?1u:0u)|(nativeRightAim?2u:0u)|((unsigned(axes)&12u));
    }
    input=Pad{clamp(x,-1,1),clamp(y,-1,1),clamp(rx,-1,1),clamp(ry,-1,1),clamp(lt,0,1),clamp(rt,0,1),unsigned(bits),unsigned(known),unsigned(axes),unsigned(sequence),unsigned(rawBit),bool(axes||known),bool(modeChord)};
}
extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeClear(JNIEnv*,jclass){
    std::lock_guard<std::mutex> g(lock);++inputResetSerial;input=Pad{};pendingMenuEdges=0;pendingGripSelection=0;pendingReleased=0;nativeLeftAim=nativeRightAim=false;
}

extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeUiInit(JNIEnv* env,jclass cls){
    if(!bridgeClass)bridgeClass=(jclass)env->NewGlobalRef(cls);
    if(bridgeClass){hudMethod=env->GetStaticMethodID(bridgeClass,"menuHud","(ZFFFF)V");inputHudMethod=env->GetStaticMethodID(bridgeClass,"inputHud","(ILjava/lang/String;)V");}
    if(env->ExceptionCheck()){env->ExceptionClear();hudMethod=nullptr;}
}
static void hud(bool enabled,float x=-1,float y=-1,float w=0,float h=0){
    if(!vm||!bridgeClass||!hudMethod)return;
    JNIEnv* env=nullptr;bool attached=false;
    if(vm->GetEnv((void**)&env,JNI_VERSION_1_6)==JNI_EDETACHED){
        if(vm->AttachCurrentThread(&env,nullptr)!=JNI_OK)return;attached=true;
    }
    if(env){env->CallStaticVoidMethod(bridgeClass,hudMethod,jboolean(enabled),x,y,w,h);
        if(env->ExceptionCheck())env->ExceptionClear();}
    if(attached)vm->DetachCurrentThread();
}
static void diagnostic(unsigned sequence,const char* report){
    if(!vm||!bridgeClass||!inputHudMethod)return;
    JNIEnv* env=nullptr;bool attached=false;
    if(vm->GetEnv((void**)&env,JNI_VERSION_1_6)==JNI_EDETACHED){
        if(vm->AttachCurrentThread(&env,nullptr)!=JNI_OK)return;attached=true;
    }
    if(env){auto str=env->NewStringUTF(report);if(str){env->CallStaticVoidMethod(bridgeClass,inputHudMethod,jint(sequence),str);env->DeleteLocalRef(str);}
        if(env->ExceptionCheck())env->ExceptionClear();}
    if(attached)vm->DetachCurrentThread();
}
static void closeMenu(){if(menuMode)hud(false);menuMode=false;chosenId=0;menuScanClock=0;}

// Only exported IL2CPP APIs for managed lookup/invocation. No fixed game addresses.
struct Api {
    void*(*domain_get)();
    const void**(*domain_get_assemblies)(void*,size_t*);
    void*(*assembly_get_image)(const void*);
    void*(*class_from_name)(void*,const char*,const char*);
    void*(*class_get_method_from_name)(void*,const char*,int);
    void*(*class_get_field_from_name)(void*,const char*);
    void*(*class_get_parent)(void*);
    void*(*object_get_class)(void*);
    void*(*runtime_invoke)(void*,void*,void**,void**);
    void*(*object_unbox)(void*);
    void(*field_get_value)(void*,void*,void*);
    void(*field_set_value)(void*,void*,void*);
    void(*field_static_get_value)(void*,void*);
    void*(*string_new)(const char*);
    void*(*object_new)(void*);
    void*(*value_box)(void*,void*);
    const void*(*class_get_type)(void*);
    void*(*type_get_object)(const void*);
    void*(*class_get_methods)(void*,void**);
    const char*(*method_get_name)(const void*);
    bool(*method_is_generic)(const void*);
    int32_t(*class_value_size)(void*,uint32_t*);
    uint32_t(*method_get_flags)(const void*,uint32_t*);
    uint32_t(*method_get_param_count)(const void*);
    const void*(*method_get_param)(const void*,uint32_t);
    char*(*type_get_name)(const void*);
    void(*free_mem)(void*);
    uintptr_t(*array_length)(void*);
    int32_t(*string_length)(void*);
    const uint16_t*(*string_chars)(void*);
    void*(*thread_attach)(void*);
    void(*thread_detach)(void*);
} api{};
static void* playerClass=nullptr;
static void* sticksClass=nullptr;
static void* handsClass=nullptr;
static void* timeClass=nullptr;
static void* lampClass=nullptr;
static void* snapClass=nullptr;
static void* poseClass=nullptr;
static void* gamepadClass=nullptr;
static void* joystickClass=nullptr;
static void* inputControlClass=nullptr;
static void* joystickChildMethod=nullptr;
static void* xrTrackingClass=nullptr;
static void* xrDevicesClass=nullptr;
static void* cameraClass=nullptr;
static void* gameObjectClass=nullptr;
static void* objectClass=nullptr;
static void* physicsClass=nullptr;
static void* prefsClass=nullptr;
static void* freecamClass=nullptr;
static void* killcamClass=nullptr;
static void* monsterPlayerClass=nullptr;
static void* skinnedRendererClass=nullptr;
static void* childRenderersMethod=nullptr;
static bool scriptedSuspended=false;

static void* baseCam=nullptr;
static bool thirdWanted=false,prefsLoaded=false,viewArmed=false;
static Vec3 viewSafe{};
static float viewBlend=0;
static const char* viewState="FIRST PERSON";
using MonoClock=std::chrono::steady_clock;
struct SlowScope {
    const char* label;MonoClock::time_point start=MonoClock::now();
    explicit SlowScope(const char* s):label(s){}
    ~SlowScope(){float ms=std::chrono::duration<float,std::milli>(MonoClock::now()-start).count();
        if(ms>=40.f)LOG("PERF phase=%s elapsed=%.1f ms",label,ms);}
};
static MonoClock::time_point viewRetryAt{};
static MonoClock::time_point viewRequestedAt{};
static std::atomic<int> renderRoute{0}; // 1 camera stack, 2 pipeline
static std::atomic<unsigned> renderCalls{0};
static unsigned thirdDraws=0;
static thread_local bool viewUnityThread=false;
static thread_local void* scopedCamera=nullptr;
static bool viewFailureReported=false;
static constexpr float ViewDuration=.25f, ViewDistance=2.4f, ViewHeight=.45f;
static constexpr int MirrorOnlyLayer=1<<10, FirstPersonLayer=1<<9;
static void* cameraCast=nullptr;
static void* findMenuObjects=nullptr;
static void* arrayGet=nullptr;
static void* projectPoint=nullptr;
static void* menuRay=nullptr;
static std::vector<void*> menuTypes;
static constexpr float YawRate=150.f, PitchRate=100.f, PitchLimit=85.f;
// View-relative hand aim; stick motion integrates the angles rather than
// recentering the hand whenever the stick returns to neutral.
struct HandAim { float yaw=0,pitch=0,reach=0; };
static HandAim aims[2];
static constexpr float HandYawLimit=65.f,HandPitchLimit=55.f;
static constexpr float HandYawRate=115.f,HandPitchRate=100.f;
static constexpr float Rad=.017453292519943295f;
static bool aimLeftHeld=false,aimRightHeld=false,sprintMoved=false;
static float sprintNeutralTime=0;
static void resetHands(){aims[0]=HandAim{};aims[1]=HandAim{};aimLeftHeld=aimRightHeld=sprintMoved=false;sprintNeutralTime=0;}
static void* lookRotation=nullptr;
static void* climbRay=nullptr;
static void* hitClass=nullptr;
static void* sweepMethod=nullptr;
static void* groundCast=nullptr;
static void* jumpForce=nullptr;
static float jumpCooldown=0;
static void* pendingJumpBody=nullptr;
static float pendingJumpTarget=0,pendingJumpY=0,pendingJumpAge=0;
static void clearPendingJump(){pendingJumpBody=nullptr;pendingJumpTarget=pendingJumpY=pendingJumpAge=0;}
static float jumpBuffer=0;
struct ClimbState {
    bool on=false,gravity=true,mantle=false;
    void* body=nullptr;
    Vec3 normal{},top{},mantleStart{};
    float phase=0,timeout=0;
    Vec2 moving{};
};
static ClimbState climb;
static constexpr float ClimbSpeed=2.f,ClimbRange=1.05f,ClimbGap=.48f;
static void endClimb(bool neutralize=true);
static void* originalPlayerMethod=nullptr;
using Frame=void(*)(void*,const void*);
using Press=bool(*)(const void*);
static Frame origUpdate=nullptr,origSnap=nullptr,origPose=nullptr,origHandsLate=nullptr;
static Frame origKillFreeze=nullptr,origKillLate=nullptr,origKillFixed=nullptr;
static bool fixedMotionHooked=false;
static Vec3 fixedWish{};
static bool fixedWishReady=false;
static MonoClock::time_point fixedWishAt{};
using GripRead=bool(*)(int,bool,const void*);
static GripRead origGripRead=nullptr;
static Press origPressed=nullptr;
static bool active=false,nativeMode=false,manualOff=false,sprint=false,crouch=false;
static bool origTrigger=false,origEnabled=false,colliderSaved=false;
static void* savedCollider=nullptr;
// Floor support geometry only; never offset the tracked head or avatar.
struct FloorSupportState {
    void* cap=nullptr;
    float originalHeight=0,appliedHeight=0;
    Vec3 originalCenter{},appliedCenter{};
};
static FloorSupportState floorSupport;
static constexpr float FloorClearance=.015f;
static MonoClock::time_point floorNextCheck{};
static unsigned floorAttempts=0;
static MonoClock::time_point activateAfter{};
static unsigned closedHands=0;
static void* dynamiteClass=nullptr;
struct CrouchState {
    void* cap=nullptr;
    void* head=nullptr;
    float height=0,drop=0,capReduction=0;
    Vec3 center{},baseHead{},localDrop{},lastHead{};
    bool applied=false,capChanged=false;
};
static CrouchState duck;
static void restoreCrouch();
static void resetGrip();
static void* localPlayer=nullptr;
static unsigned previous=0;
static float pitch=0,bridgeTime=0;
static bool firstTick=true;
// Metadata cache: literal names have static lifetime, no per-frame string allocation.
struct MetaKey {
    void* klass;const char* name;int argc;
    bool operator==(const MetaKey& b)const{return klass==b.klass&&argc==b.argc&&std::strcmp(name,b.name)==0;}
};
struct MetaHash {
    size_t operator()(const MetaKey& k)const{
        size_t h=reinterpret_cast<uintptr_t>(k.klass)^(size_t(k.argc)*16777619u);
        for(const char* p=k.name;*p;p++)h=(h^static_cast<unsigned char>(*p))*16777619u;
        return h;
    }
};
static thread_local std::unordered_map<MetaKey,void*,MetaHash> methods,fields;

static void* klass(const char* ns,const char* name){
    size_t n=0; auto d=api.domain_get(); if(!d)return nullptr;
    auto as=api.domain_get_assemblies(d,&n);
    for(size_t i=0;as&&i<n;++i){auto c=api.class_from_name(api.assembly_get_image(as[i]),ns,name);if(c)return c;}return nullptr;
}
static void* method(void* c,const char* name,int argc){
    if(!c)return nullptr;
    MetaKey key{c,name,argc};
    auto it=methods.find(key);if(it!=methods.end())return it->second;
    for(void* p=c;p;p=api.class_get_parent(p)){auto m=api.class_get_method_from_name(p,name,argc);if(m){methods.emplace(key,m);return m;}}
    methods.emplace(key,nullptr);return nullptr;
}
static void* invoke(void* m,void* o,void** a=nullptr){
    if(!m)return nullptr;void* ex=nullptr;void* result=api.runtime_invoke(m,o,a,&ex);
    if(ex){static std::atomic<unsigned> reports{0};if(reports.fetch_add(1,std::memory_order_relaxed)<10)LOG("Managed call failed (exception); check logcat");return nullptr;}return result;
}
static void* call(void* o,const char* n,int count=0,void** args=nullptr){
    return o?invoke(method(api.object_get_class(o),n,count),o,args):nullptr;
}
template<typename T> static T unbox(void* o,T fallback=T{}){
    if(!o)return fallback;auto p=api.object_unbox(o);if(!p)return fallback;T t;std::memcpy(&t,p,sizeof(T));return t;
}
template<typename T> static T get(void* o,const char* n,T fallback=T{}){return unbox<T>(call(o,n),fallback);}
template<typename T> static void set(void* o,const char* n,T v){void* a[]={&v};call(o,n,1,a);}
static void* cachedField(void* c,const char* name){
    if(!c)return nullptr;
    MetaKey key{c,name,-1};auto it=fields.find(key);
    if(it!=fields.end())return it->second;
    auto f=api.class_get_field_from_name(c,name);fields.emplace(key,f);return f;
}
template<typename T> static T field(void* o,const char* n,T fallback=T{}){
    if(!o)return fallback;auto f=cachedField(api.object_get_class(o),n);if(!f)return fallback;
    T t{};api.field_get_value(o,f,&t);return t;
}
template<typename T> static void put(void* o,const char* n,T v){
    if(!o)return;auto f=cachedField(api.object_get_class(o),n);if(f)api.field_set_value(o,f,&v);
}
static void* transform(void* o){return call(o,"get_transform");}
static bool alive(void* o){
    if(!o)return false;
    void* a[]={o};
    auto m=method(objectClass,"op_Implicit",1);
    return m&&unbox<bool>(invoke(m,nullptr,a));
}
static void* exact(void* c,const char* name,std::initializer_list<const char*> types){
    if(!c||!api.class_get_methods||!api.method_get_param_count||!api.method_get_name||
       !api.method_get_param||!api.type_get_name||!api.free_mem)return nullptr;
    void* iter=nullptr;
    while(auto m=api.class_get_methods(c,&iter)){
        if(std::strcmp(api.method_get_name(m),name)||api.method_get_param_count(m)!=types.size())continue;
        bool match=true;uint32_t i=0;
        for(auto expected:types){
            char* actual=api.type_get_name(api.method_get_param(m,i++));
            if(!actual||std::strcmp(actual,expected))match=false;
            if(actual)api.free_mem(actual);
        }
        if(match)return m;
    }
    return nullptr;
}
static float length(Vec3 v){return std::sqrt(v.x*v.x+v.y*v.y+v.z*v.z);}
static void* localKillCam(){
    void* k=nullptr;
    if(killcamClass&&api.field_static_get_value){if(auto f=cachedField(killcamClass,"Local"))api.field_static_get_value(f,&k);}
    return alive(k)?k:nullptr;
}
static bool killBusy(){auto k=localKillCam();return k&&get<bool>(k,"get_Busy");}
// Own only the original camera's presentation state. Never disable it,
// blank its mask, create a competing XR camera, or move the tracked head.
static void viewStatus(const char* state){
    if(std::strcmp(viewState,state)){viewState=state;LOG("VIEW: %s",state);}
}
static void destroyThird(){
    // The scoped render hook restores the real camera before returning.
    // Outside that scope there are no modified transforms or XR settings.
    baseCam=nullptr;viewBlend=0;viewSafe={};viewRequestedAt={};
}
static void loadView(){
    if(prefsLoaded)return;
    prefsLoaded=true;
    // Use a new preference key; never boot into the failed legacy camera mode.
    if(!prefsClass||!api.string_new)return;
    auto key=api.string_new("GillaXboxView11");
    int def=0;void* a[]={key,&def};
    thirdWanted=unbox<int>(invoke(method(prefsClass,"GetInt",2),nullptr,a))!=0;
}
static void saveView(){
    if(!prefsClass||!api.string_new)return;
    auto key=api.string_new("GillaXboxView11");
    int value=thirdWanted?1:0;void* a[]={key,&value};
    invoke(method(prefsClass,"SetInt",2),nullptr,a);
    // Unity flushes PlayerPrefs on normal app lifecycle; no synchronous
    // disk Save in a gameplay button callback.
}
static bool blocked(Vec3 from,Vec3 dir,float distance){
    // Same solid layer exclusions used by KillCam; never look through walls.
    float radius=.12f;int mask=~0x1F34,ignore=1;
    if(cameraCast){
        void* a[]={&from,&radius,&dir,&distance,&mask,&ignore};
        auto answer=invoke(cameraCast,nullptr,a);if(answer)return unbox<bool>(answer);
    }
    if(menuRay){
        void* a[]={&from,&dir,&distance,&mask,&ignore};
        auto answer=invoke(menuRay,nullptr,a);if(answer)return unbox<bool>(answer);
    }
    return true;
}
static Vec3 safeOffset(Vec3 origin,Vec3 offset){
    float dist=length(offset);
    if(dist<.001f)return {};
    Vec3 dir=offset*(1.f/dist);
    // The original boolean query repeated a SphereCast for every binary-search
    // step. The exact out-hit overload returns the nearest distance in one call.
    if(groundCast&&hitClass&&api.value_box){
        alignas(16) unsigned char storage[128]={};
        float radius=.12f;int mask=~0x1F34,ignore=1;
        void* args[]={&origin,&radius,&dir,storage,&dist,&mask,&ignore};
        auto answer=invoke(groundCast,nullptr,args);
        if(answer){
            if(!unbox<bool>(answer))return offset;
            auto hit=api.value_box(hitClass,storage);
            float distance=field<float>(hit,"m_Distance",-1.f);
            if(finite(distance)&&distance>=0.f&&distance<=dist)
                return dir*std::max(0.f,distance-.08f);
        }
    }
    // Retain the verified clearance algorithm if metadata or hit distance fails.
    if(!blocked(origin,dir,dist))return offset;
    float lo=0,hi=dist;
    for(int i=0;i<8;i++){
        float mid=(lo+hi)*.5f;
        if(blocked(origin,dir,mid))hi=mid;else lo=mid;
    }
    return dir*std::max(0.f,lo-.08f);
}
// Keep the exact original Camera, XR target, URP renderer and camera stack.
// Offset its real transform before URP constructs XRLayout / culling data;
// restore it on every return. No second camera or persistent matrix override.
template<typename T> static bool checkedSet(void* o,const char* name,T value){
    if(!o)return false;auto m=method(api.object_get_class(o),name,1);if(!m)return false;
    void* a[]={&value};void* ex=nullptr;api.runtime_invoke(m,o,a,&ex);return ex==nullptr;
}
struct ScopedView {
    void* cam=nullptr;void* tr=nullptr;void* parent=nullptr;
    Vec3 originalLocal{},originalWorld{};int originalMask=0;
    bool moved=false,maskChanged=false,entered=false;
    explicit ScopedView(void* candidate){
        if(!viewUnityThread||scopedCamera||!active||scriptedSuspended||candidate!=baseCam||!candidate||
           length(viewSafe)<.02f)return;
        if(!alive(candidate)||!get<bool>(candidate,"get_enabled"))return;
        cam=candidate;tr=transform(cam);
        if(!alive(tr))return;
        auto local=call(tr,"get_localPosition"),world=call(tr,"get_position"),mask=call(cam,"get_cullingMask");
        if(!local||!world||!mask)return;
        originalLocal=unbox<Vec3>(local);originalWorld=unbox<Vec3>(world);originalMask=unbox<int>(mask);
        auto wanted=originalWorld+viewSafe;
        if(!finite(wanted.x)||!finite(wanted.y)||!finite(wanted.z))return;
        parent=call(tr,"get_parent");
        // Set the guard before the write, so failure also restores the pose.
        moved=true;
        if(!checkedSet(tr,"set_position",wanted)||length(get<Vec3>(tr,"get_position")+wanted*(-1.f))>.025f){
            viewStatus("VIEW FAILED / RENDER TRANSFORM");return;
        }
        int wantedMask=length(viewSafe)>.40f?(originalMask|MirrorOnlyLayer)&~FirstPersonLayer:originalMask;
        if(wantedMask!=originalMask){
            maskChanged=true;
            if(!checkedSet(cam,"set_cullingMask",wantedMask)){viewStatus("VIEW FAILED / MASK");return;}
        }
        scopedCamera=cam;entered=true;
    }
    void restore(){
        if(maskChanged&&alive(cam))checkedSet(cam,"set_cullingMask",originalMask);
        if(moved&&alive(tr)){
            bool sameParent=call(tr,"get_parent")==parent;
            bool restored=sameParent?checkedSet(tr,"set_localPosition",originalLocal):checkedSet(tr,"set_position",originalWorld);
            if(!restored){LOG("VIEW restore failed; trying original world pose");checkedSet(tr,"set_position",originalWorld);}
        }
        if(entered)scopedCamera=nullptr;
        moved=maskChanged=entered=false;
    }
    ~ScopedView(){restore();}
    void beforeOriginal(){
        if(!entered)restore();
    }
    void completed(){
        if(!entered)return;
        ++thirdDraws;
        if(thirdDraws==1){
            LOG("VIEW actual original camera render completed route=%d offset=%.2f mask=%d",renderRoute.load(),length(viewSafe),originalMask);
            viewStatus("THIRD PERSON / ORIGINAL RENDER");
        }
    }
};
// Unity 6000.3 uses an IntPtr plus AtomicSafetyHandle in this context.
// Confirm its actual IL2CPP value size and alignment before hooking;
// ARM64 passes non-HFA structs of >16 bytes indirectly by value.
template<size_t N> struct alignas(8) RenderContext { unsigned char data[N]; };
template<size_t N> using StackFn=void(*)(RenderContext<N>,void*,bool,const void*);
template<size_t N> using PipelineFn=void(*)(void*,RenderContext<N>,void*,const void*);
template<size_t N> static StackFn<N> originalStack=nullptr;
template<size_t N> static PipelineFn<N> originalPipeline=nullptr;
template<size_t N> static void renderedStack(RenderContext<N> ctx,void* camera,bool last,const void* info){
    renderCalls.fetch_add(1,std::memory_order_relaxed);
    if(!viewUnityThread||!active||camera!=baseCam||length(viewSafe)<.02f){
        originalStack<N>(ctx,camera,last,info);return;
    }
    SlowScope timing("original URP camera stack");
    ScopedView scope(camera);scope.beforeOriginal();
    originalStack<N>(ctx,camera,last,info);scope.completed();
}
template<size_t N> static void renderedPipeline(void* self,RenderContext<N> ctx,void* cameras,const void* info){
    renderCalls.fetch_add(1,std::memory_order_relaxed);
    if(!viewUnityThread||!active||!baseCam||length(viewSafe)<.02f){
        originalPipeline<N>(self,ctx,cameras,info);return;
    }
    SlowScope timing("original URP pipeline");
    ScopedView scope(baseCam);scope.beforeOriginal();
    originalPipeline<N>(self,ctx,cameras,info);scope.completed();
}
// URP can late-latch the tracked headset over the render pose. Suppress
// only the matching Begin/End pair for this one scoped third-person draw.
using LateFn=void(*)(void*,void*,const void*);
static LateFn originalLateBegin=nullptr,originalLateEnd=nullptr;
static std::atomic<bool> pairedLateHooks{false};
static thread_local void* skippedLatePass=nullptr;
static void lateBegin(void* camera,void* pass,const void* info){
    if(pairedLateHooks.load()&&scopedCamera==camera&&camera&&pass){skippedLatePass=pass;return;}
    originalLateBegin(camera,pass,info);
}
static void lateEnd(void* camera,void* pass,const void* info){
    if(pairedLateHooks.load()&&scopedCamera==camera&&camera&&pass&&skippedLatePass==pass){skippedLatePass=nullptr;return;}
    originalLateEnd(camera,pass,info);
}
static void renderView(void* head,float dt,bool advance){
    SlowScope timing("camera clearance");
    if(!active||scriptedSuspended)return;
    viewUnityThread=true;
    if(!advance)return; // rendering hook owns all camera writes
    loadView();
    if(!thirdWanted&&viewBlend<=0.f){if(baseCam)destroyThird();viewStatus("FIRST PERSON");return;}
    if(!renderRoute.load()){viewStatus("UNAVAILABLE / URP RENDER HOOK");return;}
    if(!alive(head)){destroyThird();return;}
    void* kill=nullptr;
    if(killcamClass&&api.field_static_get_value){
        auto f=cachedField(killcamClass,"Local");
        if(f)api.field_static_get_value(f,&kill);
    }
    if((alive(kill)&&get<bool>(kill,"get_Busy"))||
       unbox<bool>(invoke(method(freecamClass,"get_On",0),nullptr))){
        destroyThird();viewStatus("SUSPENDED / ORIGINAL CAMERA");return;
    }
    auto original=invoke(method(cameraClass,"get_main",0),nullptr);
    if(!alive(original)||!get<bool>(original,"get_enabled")){
        destroyThird();viewStatus("WAITING / MAIN CAMERA");return;
    }
    if(baseCam!=original){baseCam=original;viewBlend=0;thirdDraws=0;viewFailureReported=false;viewRequestedAt=MonoClock::now();}
    if(!cameraCast&&!menuRay){viewSafe={};viewStatus("UNAVAILABLE / COLLISION API");return;}
    viewBlend=clamp(viewBlend+(thirdWanted?1.f:-1.f)*dt/ViewDuration,0,1);
    if(!thirdWanted&&viewBlend<=0.f){destroyThird();viewStatus("FIRST PERSON");return;}
    auto tr=transform(original);
    if(!alive(tr)){destroyThird();viewStatus("WAITING / CAMERA TRANSFORM");return;}
    auto raw=call(tr,"get_position");if(!raw){viewSafe={};return;}
    float t=viewBlend*viewBlend*(3.f-2.f*viewBlend);
    Vec3 forward=get<Vec3>(head,"get_forward"),up=get<Vec3>(head,"get_up");
    viewSafe=safeOffset(unbox<Vec3>(raw),(forward*(-ViewDistance)+up*ViewHeight)*t);
    if(length(viewSafe)<.02f){viewStatus("THIRD PERSON / CLOSE TO WALL");return;}
    if(!thirdDraws){
        viewStatus("THIRD PERSON / WAITING FOR RENDER");
        if(!viewFailureReported&&viewRequestedAt!=MonoClock::time_point{}&&MonoClock::now()-viewRequestedAt>std::chrono::seconds(1)){
            viewFailureReported=true;LOG("VIEW no scoped draw: route=%d allRenderCalls=%u offset=%.2f",renderRoute.load(),renderCalls.load(),length(viewSafe));
        }
    }else viewStatus("THIRD PERSON / ORIGINAL RENDER");
}
// Menu interactions use original world buttons and their existing Click handlers.
struct MenuChoice{void* obj;int id;Vec3 pos;Vec3 screen;float range;bool back;};
static std::string keyId(void* obj){
    auto s=field<void*>(obj,"id");
    if(!s||!api.string_chars||!api.string_length)return {};
    const uint16_t* chars=api.string_chars(s);int n=api.string_length(s);
    std::string out;
    for(int i=0;chars&&i<n&&i<64;i++){
        char c=chars[i]<128?char(chars[i]):'?';out+=(c>='a'&&c<='z')?char(c-32):c;
    }
    return out;
}
static bool menuVisible(Vec3 from,Vec3 point){
    Vec3 d=point+from*(-1);float n=length(d);
    if(n<=.12f)return true;
    if(!menuRay)return false; // fail closed if wall checking is unavailable
    d=d*(1.f/n);float dist=n-.12f;int mask=~0x1F04,ignore=1;
    void* a[]={&from,&d,&dist,&mask,&ignore};
    return !unbox<bool>(invoke(menuRay,nullptr,a));
}
static std::vector<MenuChoice> menuChoices(void* head){
    std::vector<MenuChoice> out;
    if(!findMenuObjects||!arrayGet||!projectPoint||!api.array_length||!api.class_get_type||!api.type_get_object||!head)return out;
    auto cam=invoke(method(cameraClass,"get_main",0),nullptr);
    if(!alive(cam))return out;
    Vec3 origin=get<Vec3>(head,"get_position");
    for(auto c:menuTypes){
        auto t=api.type_get_object(api.class_get_type(c));int sort=0;
        void* a[]={t,&sort};auto arr=invoke(findMenuObjects,nullptr,a);
        if(!arr)continue;
        auto count=std::min<uintptr_t>(api.array_length(arr),2048);
        for(uintptr_t i=0;i<count;i++){
            int index=int(i);void* aa[]={&index};auto o=invoke(arrayGet,arr,aa);
            if(!alive(o)||!get<bool>(o,"get_isActiveAndEnabled")||!method(api.object_get_class(o),"Click",0))continue;
            auto tr=transform(o);if(!tr)continue;
            Vec3 pos=get<Vec3>(tr,"get_position");float range=length(pos+origin*(-1));
            if(range>2.5f||range<.025f)continue;
            void* pa[]={&pos};auto screen=unbox<Vec3>(invoke(projectPoint,cam,pa));
            if(screen.z<=.02f||screen.x<0||screen.x>1||screen.y<0||screen.y>1||!menuVisible(origin,pos))continue;
            int id=get<int>(o,"GetInstanceID");if(!id)continue;
            std::string k=keyId(o);
            bool back=k=="BACK"||k=="CANCEL"||k=="ESC"||k=="ESCAPE"||k=="RETURN";
            out.push_back({o,id,pos,screen,range,back});
        }
    }
    return out;
}
static void menuFrame(void* head,unsigned edges){
    if(!menuMode)return;
    auto list=menuChoices(head);int selected=-1;
    for(int i=0;i<int(list.size());i++)if(list[i].id==chosenId){selected=i;break;}
    if(selected<0){
        float best=1e9f;
        for(int i=0;i<int(list.size());i++){
            auto p=list[i].screen;float dx=p.x-.5f,dy=p.y-.5f;
            float score=dx*dx+dy*dy+.015f*list[i].range;
            if(score<best){selected=i;best=score;}
        }
    }
    Vec2 direction{float(bool(edges&RightBit))-float(bool(edges&LeftBit)),float(bool(edges&UpBit))-float(bool(edges&DownBit))};
    if(selected>=0&&(direction.x||direction.y)){
        auto p=list[selected].screen;float best=1e9f;int next=selected;
        float norm=std::sqrt(direction.x*direction.x+direction.y*direction.y);
        for(int i=0;i<int(list.size());i++){
            if(i==selected)continue;
            auto q=list[i].screen;float dx=q.x-p.x,dy=q.y-p.y;
            float along=(dx*direction.x+dy*direction.y)/norm;
            if(along<=.003f)continue;
            float cross=std::abs(dx*direction.y-dy*direction.x)/norm;
            float score=along+cross*3.f+.025f*std::abs(list[i].range-list[selected].range);
            if(score<best){best=score;next=i;}
        }
        selected=next;
    }
    if(edges&2){
        // Use only an explicit nearby cancel/back key; otherwise leave menu mode.
        int back=-1;float best=.65f;
        if(selected>=0)for(int i=0;i<int(list.size());i++)if(list[i].back){
            float d=length(list[i].pos+list[selected].pos*(-1));
            if(d<best){best=d;back=i;}
        }
        if(back>=0&&alive(list[back].obj))call(list[back].obj,"Click");
        closeMenu();return;
    }
    if(selected<0){chosenId=0;hud(true);return;}
    auto c=list[selected];chosenId=c.id;
    // Project a small world-space frame around the original button.
    float size=clamp(.08f/std::max(c.screen.z,.1f),.028f,.16f);
    hud(true,c.screen.x,1.f-c.screen.y,size,size);
    if((edges&1)&&alive(c.obj)){
        call(c.obj,"Click");chosenId=0;
        LOG("Menu confirm on original nearby button");
    }
}
static float mag(Vec2 v){return std::sqrt(v.x*v.x+v.y*v.y);}
static Vec2 dead(Vec2 v,float dz=.16f){float m=mag(v);if(m<=dz||!finite(m))return{};float a=(std::min(m,1.f)-dz)/(1-dz);return{v.x*a/m,v.y*a/m};}
static Vec2 xr(int node){
    if(!sticksClass)return{};float dz=0;void* a[]={&node,&dz};
    return unbox<Vec2>(invoke(method(sticksClass,"Read",2),nullptr,a));
}
// Poll Unity's Gamepad as a secondary path when GameActivity does not deliver Android events.
static void* unityPad(){return invoke(method(gamepadClass,"get_current",0),nullptr);}
static Vec2 padStick(void* pad,const char* name){
    return unbox<Vec2>(call(call(pad,name),"ReadValue"));
}
static bool padL3(void* pad){return get<bool>(call(pad,"get_leftStickButton"),"get_isPressed");}
// XR fallback: the same primary axis click used by Unity CommonUsages.
static bool xrFeature(int node,const char* featureName){
    if(!xrTrackingClass||!xrDevicesClass||!api.string_new)return false;
    void* args[]={&node};
    auto id=unbox<uint64_t>(invoke(method(xrTrackingClass,"GetDeviceIdAtXRNode",1),nullptr,args),UINT64_MAX);
    if(id==UINT64_MAX)return false;
    auto usage=api.string_new(featureName);
    bool down=false;
    void* feature[]={&id,usage,&down};
    return unbox<bool>(invoke(method(xrDevicesClass,"TryGetFeatureValue_bool",3),nullptr,feature))&&down;
}
static bool xrStickClick(int node){return xrFeature(node,"Primary2DAxisClick");}
static bool padButton(void* pad,const char* name){return get<bool>(call(pad,name),"get_isPressed");}
static float padTrigger(void* pad,const char* name){
    auto raw=call(call(pad,name),"ReadValue");
    if(!raw)return -1.f;
    float value=unbox<float>(raw,-1.f);return finite(value)&&value>=0.f?clamp(value,0,1):-1.f;
}
static bool fractionalTrigger(float v){return v>.001f&&v<.999f;}
// Native pressure is preferred once demonstrated analog. Otherwise use
// the Unity control if it has demonstrated analog travel. Preserve zero
// release from the chosen source, not a max of competing signals.
struct PressureChannel {
    int source=0;float value=0;bool proven=false;
    float update(float androidValue,bool androidValid,bool androidProven,
                 float unityValue,bool unityProven,bool digital){
        bool unityValid=finite(unityValue)&&unityValue>=0.f;
        bool nativeValid=androidValid&&finite(androidValue)&&androidValue>=0.f;
        // A proven analog source owns every pressure including zero release.
        // Provisional sources are used until a genuine fractional sample arrives.
        if(source==1&&(!nativeValid||!androidProven))proven=false;
        if(source==2&&(!unityValid||!unityProven))proven=false;
        if(!proven){
            if(nativeValid&&androidProven){source=1;proven=true;}
            else if(unityValid&&unityProven){source=2;proven=true;}
            else if(nativeValid)source=1;
            else if(unityValid)source=2;
            else source=3;
        }
        value=clamp(source==1?androidValue:source==2?unityValue:digital?1.f:0.f,0.f,1.f);
        return value;
    }
};
static Vec2 strongest(Vec2 a,Vec2 b){return mag(a)>=mag(b)?a:b;}
// Only explicit semantic control names are assigned Xbox actions. Generic
// numbered buttons/trigger are not guessed, since layouts vary by vendor.
struct JoySample {unsigned bits=0,known=0;Vec2 left{},right{};float lt=-1,rt=-1;bool genericTrigger=false,available=false;void* device=nullptr;};
static JoySample readJoystick(){
    JoySample out;
    auto joy=invoke(method(joystickClass,"get_current",0),nullptr);
    static void* owner=nullptr;static void* buttons[15]={};
    static void* l=nullptr;static void* rr=nullptr;static void* lt=nullptr;static void* rt=nullptr;
    if(joy!=owner){
        owner=joy;std::fill(std::begin(buttons),std::end(buttons),nullptr);l=rr=lt=rt=nullptr;
        if(joy&&joystickChildMethod&&api.string_new){
            auto child=[&](std::initializer_list<const char*> names)->void*{
                for(auto n:names){auto name=api.string_new(n);void* args[]={name};auto v=invoke(joystickChildMethod,joy,args);if(v)return v;}
                return nullptr;
            };
            buttons[0]=child({"buttonSouth","a","buttonA"});
            buttons[1]=child({"buttonEast","b","buttonB"});
            buttons[2]=child({"buttonWest","x","buttonX"});
            buttons[3]=child({"buttonNorth","y","buttonY"});
            buttons[4]=child({"leftShoulder","leftBumper","lb"});
            buttons[5]=child({"rightShoulder","rightBumper","rb"});
            buttons[6]=child({"leftStickButton","leftStickPress","l3"});
            buttons[7]=child({"rightStickButton","rightStickPress","r3"});
            buttons[8]=child({"startButton","menuButton","start"});
            buttons[9]=child({"selectButton","viewButton","back"});
            buttons[10]=child({"shareButton","captureButton"});
            buttons[11]=child({"dpad/up","hat/up"});
            buttons[12]=child({"dpad/down","hat/down"});
            buttons[13]=child({"dpad/left","hat/left"});
            buttons[14]=child({"dpad/right","hat/right"});
            l=child({"leftStick","stick"});rr=child({"rightStick"});
            lt=child({"leftTrigger","lt"});rt=child({"rightTrigger","rt"});
        }
    }
    if(!joy)return out;out.available=true;out.device=joy;
    for(unsigned i=0;i<15;i++)if(buttons[i]&&method(api.object_get_class(buttons[i]),"get_isPressed",0)){
        out.known|=1u<<i;if(get<bool>(buttons[i],"get_isPressed"))out.bits|=1u<<i;
    }
    // Verify the managed return type by using StickControl getters for the
    // two axes. Never unbox a scalar as Vector2 on an unusual HID layout.
    auto stick=[&](void* c)->Vec2{
        if(!c)return {};
        auto x=call(c,"get_x"),y=call(c,"get_y");
        return {clamp(unbox<float>(call(x,"ReadValue")),-1,1),clamp(unbox<float>(call(y,"ReadValue")),-1,1)};
    };
    out.left=stick(l?l:call(joy,"get_stick"));out.right=stick(rr);
    auto analog=[](void* control){
        if(!control||!method(api.object_get_class(control),"get_isPressed",0))return -1.f;
        auto raw=call(control,"ReadValue");if(!raw)return -1.f;
        float v=unbox<float>(raw,-1.f);return finite(v)&&v>=0.f?clamp(v,0,1):-1.f;
    };
    out.lt=analog(lt);out.rt=analog(rt);
    out.genericTrigger=get<bool>(call(joy,"get_trigger"),"get_isPressed");
    return out;
}
static void applyPitch(void* head){
    if(!head)return;
    auto e=get<Vec3>(head,"get_localEulerAngles");
    e.x=pitch;
    set(head,"set_localEulerAngles",e);
}
static void grip(int hand,bool down){void* a[]={&hand,&down};invoke(method(handsClass,"GripForTest",2),nullptr,a);}
static bool validVelocity(Vec3 v){return finite(v.x)&&finite(v.y)&&finite(v.z);}
static bool readVelocity(void* body,Vec3& out){
    auto value=call(body,"get_linearVelocity");if(!value)return false;
    out=unbox<Vec3>(value);return validVelocity(out);
}
static bool writeVelocity(void* body,Vec3 v){
    if(!body||!validVelocity(v))return false;
    auto m=method(api.object_get_class(body),"set_linearVelocity",1);if(!m)return false;
    void* a[]={&v};void* ex=nullptr;api.runtime_invoke(m,body,a,&ex);
    return ex==nullptr;
}
// Extend the lower end of the standing capsule. Keeping the original
// upper end fixed avoids expanding the upper collision envelope.
static void restoreFloorSupport(){
    auto s=floorSupport;floorSupport=FloorSupportState{};floorNextCheck={};floorAttempts=0;
    if(!alive(s.cap))return;
    auto height=call(s.cap,"get_height"),center=call(s.cap,"get_center");
    if(!height||!center)return;
    // Do not overwrite geometry changed by the original game while active.
    if(std::abs(unbox<float>(height)-s.appliedHeight)>.001f||
       length(unbox<Vec3>(center)+s.appliedCenter*(-1.f))>.001f)return;
    checkedSet(s.cap,"set_center",s.originalCenter);
    checkedSet(s.cap,"set_height",s.originalHeight);
}
// Fit the support to the visible local torso, not to a percentage of the
// old capsule height. Sample after the collider has been enabled.
struct Bounds3 {Vec3 center,extents;};
static bool colliderBounds(void* collider,Bounds3& out);
static std::string unityName(void* obj){
    auto s=call(obj,"get_name");if(!s||!api.string_chars||!api.string_length)return {};
    auto p=api.string_chars(s);int n=api.string_length(s);std::string out;
    for(int i=0;p&&i<n&&i<120;i++)out+=(p[i]<128?char(p[i]):'?');
    return out;
}
static bool localTorsoBottom(void* p,float& bottom,float& height){
    if(!monsterPlayerClass||!childRenderersMethod||!skinnedRendererClass||!arrayGet||!api.array_length||!api.class_get_type||!api.type_get_object)return false;
    auto local=invoke(method(monsterPlayerClass,"get_Local",0),nullptr);
    if(!alive(local)||field<void*>(local,"locomotion")!=p||
       unbox<bool>(invoke(method(monsterPlayerClass,"get_IsMonster",0),nullptr)))return false;
    auto bodies=field<void*>(local,"apeBodies");if(!bodies)return false;
    auto type=api.type_get_object(api.class_get_type(skinnedRendererClass));if(!type)return false;
    bool includeInactive=false,found=false;
    for(uintptr_t i=0;i<std::min<uintptr_t>(api.array_length(bodies),16);i++){
        int index=int(i);void* ba[]={&index};auto go=invoke(arrayGet,bodies,ba);
        if(!alive(go)||!get<bool>(go,"get_activeInHierarchy"))continue;
        void* args[]={type,&includeInactive};auto renderers=invoke(childRenderersMethod,go,args);
        if(!renderers)continue;
        for(uintptr_t n=0;n<std::min<uintptr_t>(api.array_length(renderers),64);n++){
            int ri=int(n);void* aa[]={&ri};auto renderer=invoke(arrayGet,renderers,aa);
            if(!alive(renderer)||!get<bool>(renderer,"get_enabled"))continue;
            auto mesh=call(renderer,"get_sharedMesh");auto name=unityName(mesh);
            if(name.find("Torso")==std::string::npos&&name.find("torso")==std::string::npos)continue;
            Bounds3 b;if(!colliderBounds(renderer,b)||!validVelocity(b.center)||!validVelocity(b.extents))continue;
            float low=b.center.y-b.extents.y,h=2.f*b.extents.y;
            if(h<.05f||h>2.f)continue;
            if(!found||low<bottom){bottom=low;height=h;found=true;}
        }
    }
    return found;
}
static void extendFloorSupport(void* p,void* cap,void* head){
    SlowScope timing("floor calibration");
    if(floorSupport.cap||floorAttempts>=3||MonoClock::now()<floorNextCheck)return;
    if(!alive(cap)||!alive(head))return;
    floorNextCheck=MonoClock::now()+std::chrono::seconds(1);
    ++floorAttempts;
    if(monsterPlayerClass&&unbox<bool>(invoke(method(monsterPlayerClass,"get_IsMonster",0),nullptr)))return;
    auto tr=transform(cap);if(!alive(tr))return;
    auto h=call(cap,"get_height"),ce=call(cap,"get_center"),r=call(cap,"get_radius");
    Bounds3 bounds;if(!h||!ce||!r||!colliderBounds(cap,bounds))return;
    float height=unbox<float>(h),radius=unbox<float>(r);Vec3 center=unbox<Vec3>(ce);
    if(!finite(height)||!finite(radius)||height<=0||radius<=0||!validVelocity(center))return;
    float waist=0,torsoHeight=0;
    bool measured=localTorsoBottom(p,waist,torsoHeight);
    if(!measured){
        // Original BackToApe places eyes at floor + apeEyeHeight + 0.1.
        auto local=invoke(method(monsterPlayerClass,"get_Local",0),nullptr);
        if(!alive(local)||field<void*>(local,"locomotion")!=p)return;
        float eye=field<float>(local,"apeEyeHeight",.5f);
        auto at=get<Vec3>(head,"get_position");
        if(!validVelocity(at)||!finite(eye)||eye<.15f||eye>1.5f)return;
        waist=at.y-eye-.1f;torsoHeight=eye;
    }
    float supportBottom=bounds.center.y-bounds.extents.y;
    float extension=clamp(supportBottom-waist+FloorClearance,0.f,std::min(.40f,torsoHeight*.60f));
    if(extension<.005f){floorSupport={cap,height,height,center,center};LOG("FLOOR support already low enough: support=%.3f waist=%.3f measured=%d",supportBottom,waist,measured);return;}
    Vec3 delta{0,-extension,0};void* args[]={&delta};
    auto local=call(tr,"InverseTransformVector",1,args);if(!local)return;
    Vec3 localDelta=unbox<Vec3>(local);if(!validVelocity(localDelta))return;
    bool upright=get<int>(cap,"get_direction",-1)==1&&get<Vec3>(tr,"get_up").y>.95f&&height+.001f>=2.f*radius;
    float newHeight=upright?height+std::abs(localDelta.y):height;
    Vec3 newCenter=center+localDelta*(upright?.5f:1.f);
    if(!checkedSet(cap,"set_height",newHeight)||!checkedSet(cap,"set_center",newCenter)||
       std::abs(get<float>(cap,"get_height")-newHeight)>.001f||
       length(get<Vec3>(cap,"get_center")+newCenter*(-1.f))>.001f){
        checkedSet(cap,"set_center",center);checkedSet(cap,"set_height",height);
        LOG("FLOOR geometry write failed");return;
    }
    floorSupport={cap,height,newHeight,center,newCenter};
    invoke(method(physicsClass,"SyncTransforms",0),nullptr);
    Bounds3 after;
    LOG("FLOOR waist=%.3f oldBottom=%.3f newBottom=%.3f requested=%.3f mesh=%d upright=%d",waist,supportBottom,colliderBounds(cap,after)?after.center.y-after.extents.y:supportBottom,extension,measured,upright);
}
static void stop(void* p,bool neutralize=true,bool reinitialize=true){
    // Inactive frames must not repeatedly clear hands/camera or invoke Unity.
    if(!active&&!colliderSaved&&!climb.on&&!duck.head&&!baseCam&&!closedHands)return;
    fixedWishReady=false;fixedWish={};
    endClimb(neutralize);restoreCrouch();resetGrip();destroyThird();viewArmed=false;resetHands();jumpBuffer=0;jumpCooldown=0;clearPendingJump();
    // Restore geometry before reinitializing the original locomotion.
    restoreFloorSupport();
    if(colliderSaved&&alive(savedCollider)){set(savedCollider,"set_isTrigger",origTrigger);set(savedCollider,"set_enabled",origEnabled);}
    if(active&&(neutralize||reinitialize)&&alive(p)){
        auto body=field<void*>(p,"playerRigidBody");
        if(neutralize&&body&&!get<bool>(body,"get_isKinematic",true)){Vec3 v;if(readVelocity(body,v)){v.x=v.z=0;writeVelocity(body,v);}}
        // Do not allocate a new original velocity history while the rig is
        // disabled, being destroyed, or missing its components.
        if(reinitialize&&body&&!field<bool>(p,"disableMovement")&&field<void*>(p,"headCollider")&&field<void*>(p,"leftHandFollower")&&field<void*>(p,"rightHandFollower")&&field<void*>(p,"leftHandTransform")&&field<void*>(p,"rightHandTransform"))call(p,"InitializeValues");
    }
    savedCollider=nullptr;active=false;nativeMode=false;colliderSaved=false;bridgeTime=0;sprint=crouch=false;LOG("Original locomotion restored");
}
static bool colliderBounds(void* collider,Bounds3& out){
    auto b=call(collider,"get_bounds");if(!b)return false;
    out=unbox<Bounds3>(b);
    return finite(out.center.y)&&finite(out.extents.y)&&out.extents.y>.001f&&out.extents.y<20.f;
}
static bool supportHit(void* p,void* body,unsigned char* storage){
    if(!hitClass||!api.value_box)return false;
    auto hit=api.value_box(hitClass,storage);if(!hit)return false;
    // RaycastHit is a value type. Read its stored fields before using
    // property invocation (which differs between IL2CPP value-type thunks).
    auto normal=field<Vec3>(hit,"m_Normal",Vec3{});
    if(length(normal)<.1f)normal=get<Vec3>(hit,"get_normal");
    if(!validVelocity(normal)||normal.y<.5f)return false;
    auto collider=call(hit,"get_collider");
    if(alive(collider)){
        if(call(collider,"get_attachedRigidbody")==body)return false;
        auto root=transform(p),tr=transform(collider);
        for(int i=0;i<32&&alive(tr);i++,tr=call(tr,"get_parent"))if(tr==root)return false;
        return true;
    }
    // If the value-type property is unavailable, validate its native ID
    // against the actual local head and body colliders. PlayerRig, Apes and
    // visual-only layers are excluded by every cast below.
    int id=field<int>(hit,"m_Collider",0);if(!id)return false;
    auto head=field<void*>(p,"headCollider"),cap=field<void*>(p,"bodyCollider");
    auto headId=call(head,"GetInstanceID"),capId=call(cap,"GetInstanceID");
    return headId&&capId&&id!=unbox<int>(headId)&&id!=unbox<int>(capId);
}
static bool ground(void* p,void* body,void* cap){
    Bounds3 b;Vec3 down{0,-1,0};int ignore=1;
    // Match the desktop rig's broad ground query, excluding known player,
    // UI, trigger and visual-only layers. Do not intersect with the VR hand
    // locomotion mask: a walkable floor need not be grippable by a hand.
    int mask=~0x1F34;
    auto sphere=[&](Vec3 origin,float radius,float range){
        if(!groundCast)return false;
        alignas(16) unsigned char hit[128]={};
        void* a[]={&origin,&radius,&down,hit,&range,&mask,&ignore};
        return unbox<bool>(invoke(groundCast,nullptr,a))&&supportHit(p,body,hit);
    };
    auto ray=[&](Vec3 origin,float range){
        if(!climbRay)return false;
        alignas(16) unsigned char hit[128]={};
        void* a[]={&origin,&down,hit,&range,&mask,&ignore};
        return unbox<bool>(invoke(climbRay,nullptr,a))&&supportHit(p,body,hit);
    };
    if(colliderBounds(cap,b)){
        float radius=clamp(std::min(b.extents.x,b.extents.z)*.65f,.035f,.20f);
        float bottom=b.center.y-b.extents.y;
        Vec3 origin{b.center.x,bottom+radius+.18f,b.center.z};
        if(sphere(origin,radius,.36f))return true;
        for(Vec3 off:{Vec3{},Vec3{radius,0,0},Vec3{-radius,0,0},Vec3{0,0,radius},Vec3{0,0,-radius}}){
            Vec3 from=origin+off;from.y=bottom+.22f;
            if(ray(from,.40f))return true;
        }
        // The reconstructed original desktop rig casts from the player
        // origin + 0.6 m. Use it only if consistent with actual capsule feet.
        auto root=transform(p);
        auto raw=call(root,"get_position");
        if(raw){
            auto feet=unbox<Vec3>(raw);
            if(validVelocity(feet)&&std::abs(feet.y-bottom)<=.35f&&
               sphere(feet+Vec3{0,.6f,0},.2f,.75f))return true;
        }
    }
    if(sweepMethod){
        alignas(16) unsigned char hit[128]={};float dist=.22f;
        void* a[]={&down,hit,&dist,&ignore};
        if(unbox<bool>(invoke(sweepMethod,body,a))&&supportHit(p,body,hit))return true;
    }
    return false;
}
static bool applyJumpImpulse(void* body,float delta){
    if(!jumpForce||!finite(delta)||delta<=0)return false;
    Vec3 impulse{0,delta,0};int mode=2; // ForceMode.VelocityChange
    void* a[]={&impulse,&mode};void* ex=nullptr;
    api.runtime_invoke(jumpForce,body,a,&ex);return ex==nullptr;
}
// Remaining fraction of the stick input after the hand reaches a limit.
// The camera receives only the overflow, including a partial boundary frame.
// Reduce initial trigger response by 15%, gradually recovering to full
// reach at full physical travel. Keep raw pressure for aim/grip selection.
static float handReachResponse(float pressure){
    float p=clamp(pressure,0.f,1.f);
    return p*(.85f+.15f*p);
}
static float aimAxis(float& angle,float input,float rate,float limit,float dt){
    if(dt<=0||std::abs(input)<.001f)return 0;
    float delta=input*rate*dt;
    float next=clamp(angle+delta,-limit,limit);
    float excess=delta-(next-angle);
    angle=next;
    return std::abs(excess)<.0001f?0:clamp(excess/(rate*dt),-1,1);
}
static Vec2 aimHand(int h,Vec2 stick,float dt){
    return {aimAxis(aims[h].yaw,stick.x,HandYawRate,HandYawLimit,dt),
            aimAxis(aims[h].pitch,stick.y,HandPitchRate,HandPitchLimit,dt)};
}
// Same direction: strongest request wins. Opposite requests cancel the axis.
static float combineEdge(float a,float b){
    if(a*b<0)return 0;
    return std::abs(a)>=std::abs(b)?a:b;
}
static Vec2 combineEdge(Vec2 a,Vec2 b){
    return {combineEdge(a.x,b.x),combineEdge(a.y,b.y)};
}
static Vec3 normalized(Vec3 v,Vec3 fallback={0,0,1}){
    float n=length(v);return n>.0001f?v*(1.f/n):fallback;
}
static float dot(Vec3 a,Vec3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
static void* localHands(){
    if(!handsClass||!api.field_static_get_value)return nullptr;
    void* you=nullptr;
    if(auto f=cachedField(handsClass,"you"))api.field_static_get_value(f,&you);
    return alive(you)?you:nullptr;
}
static void fingers(void* hands,int h,bool closed){
    if(!hands)return;
    float amount=closed?1.f:0.f;void* a[]={&h,&amount};call(hands,"Fingers",2,a);
}
static void resetGrip(){
    if(closedHands||active){
        grip(0,false);grip(1,false);
        auto you=localHands();fingers(you,0,false);fingers(you,1,false);
    }
    closedHands=0;
}
static bool handClosed(int h){
    return (closedHands&(1u<<h))&&localPlayer&&
        !field<bool>(localPlayer,h?"rightHandDisabled":"leftHandDisabled");
}
static void applyGrip(){
    grip(0,handClosed(0));grip(1,handClosed(1));
}
static void toggleGrip(unsigned selected){
    selected&=3;
    if(!selected)return;
    // A simultaneous selection synchronizes the pair: close both if either
    // is open, open both if both are closed. Individual selections toggle only that hand.
    if(selected==3)closedHands=closedHands==3?0:3;
    else closedHands^=selected;
    LOG("Xbox grip mask=%u",closedHands);
}
static bool controllerGrip(int node,bool holding,const void* info){
    if(active&&(node==4||node==5))return handClosed(node==5?1:0);
    return origGripRead(node,holding,info);
}
static void handsLate(void* self,const void* info){
    origHandsLate(self,info);
    if(active&&self==localHands()){
        // GripForTest handles pickup/release; Fingers also closes empty hands.
        fingers(self,0,handClosed(0));fingers(self,1,handClosed(1));
    }
}
static bool toggleLamp(){
    // Use the original light state and setter; preserve the original
    // restriction while an incompatible held item is in the right hand.
    int right=1;void* h[]={&right};
    if(unbox<bool>(invoke(method(dynamiteClass,"InHand",1),nullptr,h)))return false;
    auto read=invoke(method(lampClass,"get_Lit",0),nullptr);
    if(!read)return false;
    bool on=!unbox<bool>(read);void* a[]={&on};
    invoke(method(lampClass,"Set",1),nullptr,a);
    auto after=invoke(method(lampClass,"get_Lit",0),nullptr);
    return after&&unbox<bool>(after)==on;
}
// Simulate a lower tracked head, independent of capsule shrink capacity.
static constexpr float CrouchDrop=.18f;
static void removeHeadDrop(){
    if(!duck.applied||!alive(duck.head))return;
    // Restore the exact saved standing pose before original head tracking,
    // not an accumulated inverse displacement.
    set(duck.head,"set_localPosition",duck.baseHead);
    duck.applied=false;
}
static void applyHeadDrop(){
    if(!crouch||!alive(duck.head))return;
    // Use a fixed baseline. TrackedPose may run again before rendering;
    // neither repeated gameplay frames nor tracking callbacks accumulate drop.
    Vec3 want=duck.baseHead+duck.localDrop;
    Vec3 now=get<Vec3>(duck.head,"get_localPosition",want);
    if(length(now+want*(-1.f))>.0001f)set(duck.head,"set_localPosition",want);
    duck.lastHead=want;duck.applied=true;
}
static void restoreCrouch(){
    if(alive(duck.head)&&duck.drop>0)set(duck.head,"set_localPosition",duck.baseHead);
    if(duck.capChanged&&alive(duck.cap)&&duck.height>0){
        set(duck.cap,"set_height",duck.height);set(duck.cap,"set_center",duck.center);
    }
    duck=CrouchState{};crouch=false;
}
// A missing optional API is not the same as a detected ceiling. Use the
// original game's raycast overload as a fallback for head clearance.
static bool crouchBlocked(Vec3 origin,float radius,float distance,int mask){
    if(distance<=.001f||!mask)return false;
    Vec3 up{0,1,0};int ignore=1;
    if(cameraCast){
        void* a[]={&origin,&radius,&up,&distance,&mask,&ignore};
        auto answer=invoke(cameraCast,nullptr,a);
        if(answer)return unbox<bool>(answer);
    }
    if(climbRay){
        alignas(16) unsigned char storage[128]={};
        void* a[]={&origin,&up,storage,&distance,&mask,&ignore};
        auto answer=invoke(climbRay,nullptr,a);
        if(answer)return unbox<bool>(answer);
    }
    LOG("Crouch clearance API unavailable");
    return false;
}
static bool canStand(void* p){
    if(!crouch||!alive(duck.head))return true;
    int mask=field<int>(p,"locomotionEnabledLayers",0)&~0x1F34;
    Vec3 origin=get<Vec3>(duck.head,"get_position");
    auto hc=field<void*>(p,"headCollider");
    Vec3 hs=get<Vec3>(duck.head,"get_lossyScale",{1,1,1});
    float radius=clamp(get<float>(hc,"get_radius",.13f)*std::max({std::abs(hs.x),std::abs(hs.y),std::abs(hs.z)}),.06f,.5f);
    if(crouchBlocked(origin,radius,duck.drop+.02f,mask))return false;
    if(!duck.capChanged||!alive(duck.cap))return true;
    auto tr=transform(duck.cap);if(!tr)return true;
    Vec3 center=get<Vec3>(duck.cap,"get_center");void* ca[]={&center};
    auto world=call(tr,"TransformPoint",1,ca);if(!world)return true;
    center=unbox<Vec3>(world);
    Vec3 scale=get<Vec3>(tr,"get_lossyScale",{1,1,1});
    float sy=std::max(.01f,std::abs(scale.y));
    float rr=clamp(get<float>(duck.cap,"get_radius",.25f)*std::max(std::abs(scale.x),std::abs(scale.z)),.06f,1.f);
    float currentHeight=get<float>(duck.cap,"get_height")*sy;
    origin=center+Vec3{0,std::max(0.f,currentHeight*.5f-rr),0};
    return !crouchBlocked(origin,rr,duck.capReduction*sy+.02f,mask);
}
static bool setCrouch(void* p,void* cap,void* head,bool wanted){
    if(wanted==crouch)return true;
    if(!wanted){
        if(!canStand(p)){LOG("Stand refused: overhead obstruction");return false;}
        restoreCrouch();LOG("Stand: original head and capsule restored");return true;
    }
    if(!alive(head)||!alive(cap))return false;
    // Never move a head which also owns the body support geometry.
    for(void* obj:{transform(cap),transform(field<void*>(p,"playerRigidBody"))}){
        for(int i=0;i<32&&alive(obj);i++,obj=call(obj,"get_parent"))
            if(obj==head){LOG("Crouch refused: head owns body support");return false;}
    }
    Bounds3 support,headBounds;
    if(!colliderBounds(cap,support)||!colliderBounds(field<void*>(p,"headCollider"),headBounds)){
        LOG("Crouch refused: cannot verify support bounds");return false;
    }
    float floor=support.center.y-support.extents.y;
    float headBottom=headBounds.center.y-headBounds.extents.y;
    float drop=clamp(headBottom-floor-.12f,0,CrouchDrop);
    if(drop<.035f){LOG("Crouch refused: insufficient safe head clearance");return false;}
    int mask=field<int>(p,"locomotionEnabledLayers",0)&~0x1F34;
    if(!mask)mask=~0x1F34;
    Vec3 down{0,-1,0};int ignore=1;
    if(cameraCast){
        float radius=clamp(std::min({headBounds.extents.x,headBounds.extents.y,headBounds.extents.z})*.85f,.025f,.4f);
        float distance=drop+.035f;
        void* a[]={&headBounds.center,&radius,&down,&distance,&mask,&ignore};
        auto answer=invoke(cameraCast,nullptr,a);
        if(!answer||unbox<bool>(answer)){LOG("Crouch refused: downward clearance");return false;}
    }else if(menuRay){
        Vec3 origin{headBounds.center.x,headBottom+.025f,headBounds.center.z};float distance=drop+.06f;
        void* a[]={&origin,&down,&distance,&mask,&ignore};
        auto answer=invoke(menuRay,nullptr,a);
        if(!answer||unbox<bool>(answer))return false;
    }else return false;
    duck=CrouchState{};duck.head=head;duck.baseHead=get<Vec3>(head,"get_localPosition");
    duck.drop=drop;duck.localDrop={0,-drop,0};
    auto parent=call(head,"get_parent");
    if(alive(parent)){
        void* a[]={&duck.localDrop};auto converted=call(parent,"InverseTransformVector",1,a);
        if(!converted){duck=CrouchState{};return false;}
        duck.localDrop=unbox<Vec3>(converted,duck.localDrop);
    }
    crouch=true;sprint=false;sprintMoved=false;sprintNeutralTime=0;
    applyHeadDrop();
    LOG("Crouch: head drop %.3f m, body support unchanged",duck.drop);
    return true;
}
static Vec3 cross(Vec3 a,Vec3 b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
struct SurfaceHit {Vec3 point{},normal{};float distance=0;};
static int surfaceMask(void* p){
    // Reuse the game's locomotion layers, excluding the local rig, avatars,
    // UI, water, and button colliders. Do not grant new climbable layers.
    return field<int>(p,"locomotionEnabledLayers",0)&~0x1F34;
}
static bool raySurface(void* p,Vec3 from,Vec3 direction,float range,SurfaceHit& out){
    if(!climbRay||!hitClass||!api.value_box||range<=0||!surfaceMask(p))return false;
    alignas(16) unsigned char storage[128]={};
    int mask=surfaceMask(p),ignore=1;direction=normalized(direction);
    void* args[]={&from,&direction,storage,&range,&mask,&ignore};
    if(!unbox<bool>(invoke(climbRay,nullptr,args)))return false;
    auto boxed=api.value_box(hitClass,storage);
    if(!boxed)return false;
    out.point=get<Vec3>(boxed,"get_point");
    out.normal=get<Vec3>(boxed,"get_normal");
    out.distance=get<float>(boxed,"get_distance",-1);
    if(!finite(out.distance)||out.distance<0||out.distance>range+.01f||length(out.normal)<.8f)return false;
    out.normal=normalized(out.normal);
    // Reject dynamic rigidbodies: this mode is for level geometry.
    auto collider=call(boxed,"get_collider");
    if(!alive(collider))return false;
    auto attached=call(collider,"get_attachedRigidbody");
    if(alive(attached)&&!get<bool>(attached,"get_isKinematic"))return false;
    auto sc=klass("GorillaLocomotion","Surface");
    if(sc&&api.class_get_type&&api.type_get_object){
        auto type=api.type_get_object(api.class_get_type(sc));
        auto gm=exact(api.object_get_class(collider),"GetComponent",{"System.Type"});
        // GetComponent(Type) is inherited; fall back to Component's declaration.
        if(!gm)gm=exact(klass("UnityEngine","Component"),"GetComponent",{"System.Type"});
        void* a[]={type};auto surf=invoke(gm,collider,a);
        if(alive(surf)&&field<float>(surf,"slipPercentage")>=.5f)return false;
    }
    return true;
}
static bool wallHit(void* p,Vec3 from,Vec3 toward,float range,SurfaceHit& out){
    return raySurface(p,from,toward,range,out)&&std::abs(out.normal.y)<.65f;
}
static float clearTravel(void* body,Vec3 direction,float dist){
    // Rigidbody sweep prevents intentional movement through solid geometry.
    // If the exact overload isn't present, refuse climbing entirely.
    if(!sweepMethod||dist<=0)return 0;
    alignas(16) unsigned char storage[128]={};int ignore=1;
    void* a[]={&direction,storage,&dist,&ignore};
    auto result=invoke(sweepMethod,body,a);
    if(!result)return 0;
    if(!unbox<bool>(result))return dist;
    auto hit=api.value_box(hitClass,storage);
    return hit?clamp(get<float>(hit,"get_distance")-.025f,0,dist):0;
}
static void endClimb(bool neutralize){
    if(climb.on&&alive(climb.body)){
        set(climb.body,"set_useGravity",climb.gravity);
        if(neutralize&&!get<bool>(climb.body,"get_isKinematic",true))set(climb.body,"set_linearVelocity",Vec3{});
        LOG("Climb ended; original gravity restored");
    }
    climb=ClimbState{};
}
static bool beginClimb(void* p,void* body,void* head,Vec3 forward){
    if(!climbRay||!hitClass||!api.value_box||!sweepMethod||
       !method(api.object_get_class(body),"set_useGravity",1)||!method(api.object_get_class(body),"get_useGravity",0))return false;
    if(field<bool>(p,"leftHandDisabled")&&field<bool>(p,"rightHandDisabled"))return false;
    Vec3 eyes=get<Vec3>(head,"get_position"),chest=eyes+Vec3{0,-.45f,0};
    SurfaceHit hit;
    if(!wallHit(p,chest,forward,ClimbRange,hit)&&!wallHit(p,eyes,forward,ClimbRange,hit))return false;
    climb=ClimbState{};climb.on=true;climb.body=body;climb.normal=hit.normal;
    climb.gravity=get<bool>(body,"get_useGravity",true);
    set(body,"set_useGravity",false);set(body,"set_linearVelocity",Vec3{});
    sprint=false;LOG("Climb attached");return true;
}
static bool nearbyWall(void* p,Vec3 chest,Vec3 normal,Vec3 move,SurfaceHit& hit){
    Vec3 inward=normal*(-1.f),right=normalized(cross(Vec3{0,1,0},inward),{1,0,0});
    // Prefer the current wall; sample diagonal directions for corners.
    Vec3 probe=chest+move;
    if(wallHit(p,probe,inward,ClimbRange,hit)&&dot(hit.normal,normal)>.05f)return true;
    for(float side:{-1.f,1.f}){
        if(wallHit(p,probe,normalized(inward+right*side),ClimbRange,hit)&&dot(hit.normal,normal)>-.15f)return true;
    }
    return false;
}
static bool tryMantle(void* p,void* head,void* cap,Vec3 chest){
    // Only start when a real walkable top is located above the body, ahead
    // of the current wall. Limit top search to the natural reach region.
    Vec3 eyes=get<Vec3>(head,"get_position"),inward=climb.normal*(-1.f);
    inward.y=0;inward=normalized(inward);
    float arm=clamp(field<float>(p,"maxArmLength",1.5f),.5f,1.5f);
    SurfaceHit top,obstruction;
    float radius=clamp(get<float>(cap,"get_radius",.25f),.12f,.6f);
    float height=clamp(get<float>(cap,"get_height",1.4f),radius*2,2.2f);
    Vec3 from=chest+inward*(ClimbGap+radius+.16f)+Vec3{0,arm+.25f,0};
    if(raySurface(p,eyes,Vec3{0,1,0},arm,obstruction))return false;
    if(!raySurface(p,from,Vec3{0,-1,0},arm+.8f,top)||top.normal.y<.75f||
       top.point.y<chest.y-.2f||top.point.y>chest.y+arm)return false;
    auto ct=transform(cap);Vec3 center=get<Vec3>(ct,"get_position");
    center=center+get<Vec3>(cap,"get_center");
    float feet=center.y-height*.5f;
    // Confirm a top with space for the body, rather than teleport onto it.
    Vec3 above=top.point+Vec3{0,.05f,0};
    if(raySurface(p,above,Vec3{0,1,0},height,obstruction))return false;
    climb.top=top.point;climb.mantle=true;climb.phase=0;
    climb.mantleStart={center.x,feet,center.z};climb.timeout=0;
    LOG("Climb ledge transition");return true;
}
static bool climbVelocity(void* p,void* body,void* cap,void* head,Vec2 stick,float dt,Vec3& out){
    if(!climb.on||body!=climb.body)return false;
    if((field<bool>(p,"leftHandDisabled")&&field<bool>(p,"rightHandDisabled"))||dt<=0){
        endClimb();return false;
    }
    Vec3 chest=get<Vec3>(head,"get_position")+Vec3{0,-.45f,0};
    auto ct=transform(cap);Vec3 center=get<Vec3>(ct,"get_position")+get<Vec3>(cap,"get_center");
    float height=clamp(get<float>(cap,"get_height",1.4f),.24f,2.2f);
    float feet=center.y-height*.5f;
    Vec3 inward=climb.normal*(-1.f);inward.y=0;inward=normalized(inward);
    Vec3 up{0,1,0};
    if(climb.mantle){
        climb.timeout+=dt;
        if(climb.timeout>2.5f||stick.y<-.1f){endClimb();return false;}
        if(stick.y<=.001f){out={};climb.moving={};return true;}
        if(climb.phase==0&&feet>=climb.top.y+.05f)climb.phase=1;
        if(climb.phase==0)out=up*ClimbSpeed;
        else{
            Vec3 delta=climb.top+center*(-1.f);delta.y=0;
            if(length(delta)<.1f){endClimb();out={};return false;}
            out=normalized(delta)*std::min(ClimbSpeed,length(delta)/std::max(dt,.016f));
        }
    }else{
        SurfaceHit wall;
        Vec3 right=normalized(cross(up,inward),{1,0,0});
        Vec3 along=normalized(cross(climb.normal,right),up);
        if(along.y<0)along=along*(-1);
        Vec3 desired=(right*stick.x+along*stick.y)*ClimbSpeed;
        if(!nearbyWall(p,chest,climb.normal,{},wall)){
            if(stick.y>.1f&&tryMantle(p,head,cap,chest)){out=up*ClimbSpeed;}
            else{endClimb();return false;}
        }else{
            climb.normal=wall.normal;
            inward=climb.normal*(-1.f);inward.y=0;inward=normalized(inward);
            right=normalized(cross(up,inward),{1,0,0});along=normalized(cross(climb.normal,right),up);
            if(along.y<0)along=along*(-1);
            desired=(right*stick.x+along*stick.y)*ClimbSpeed;
            SurfaceHit ahead;
            if(mag(stick)>.01f&&!nearbyWall(p,chest,climb.normal,desired*(dt+.10f),ahead)){
                if(stick.y>.1f&&tryMantle(p,head,cap,chest))out=up*ClimbSpeed;
                else out={};
            }else{
                // A floor beneath the capsule ends downward climbing.
                if(stick.y<-.1f&&ground(p,body,cap)){endClimb();return false;}
                float correction=clamp((wall.distance-ClimbGap)*7.f,-1.f,1.f);
                out=desired+inward*correction;
            }
        }
    }
    float speed=length(out);
    if(speed>.001f){
        Vec3 dir=out*(1.f/speed);
        float step=std::max(dt,.016f);
        float permitted=clearTravel(body,dir,speed*step+.025f);
        if(permitted<speed*step)out=dir*(permitted/step);
    }
    climb.moving=stick;climb.phase=climb.mantle?climb.phase:0;
    return true;
}
static bool climbHand(void* p,bool right,void* head,Vec3& at,Vec3& dir){
    if(!climb.on||climb.mantle)return false;
    Vec3 chest=get<Vec3>(head,"get_position")+Vec3{0,-.30f,0};
    Vec3 inward=climb.normal*(-1.f);
    Vec3 side=normalized(cross(Vec3{0,1,0},inward),{1,0,0});
    // Cosmetic alternating reach: one hand remains near the surface while
    // the other moves. Surface contact is verified independently of the pose.
    float phase=climb.timeout*6.f+(right?3.14159265f:0.f);
    float amount=mag(climb.moving);
    float lift=.20f+.22f*std::sin(phase)*amount;
    Vec3 from=chest+side*(right?.28f:-.28f)+Vec3{0,lift,0};
    SurfaceHit hit;
    if(!wallHit(p,from,inward,ClimbRange,hit))return false;
    at=hit.point+hit.normal*(.035f+.055f*std::max(0.f,std::cos(phase))*amount);
    dir=inward;return true;
}
struct HandBasis {Vec3 pos,f,side,up;float arm;};
static HandBasis sampleHands(void* p,void* head){
    HandBasis b{get<Vec3>(head,"get_position"),normalized(get<Vec3>(head,"get_forward")),
        normalized(get<Vec3>(head,"get_right"),{1,0,0}),normalized(get<Vec3>(head,"get_up"),{0,1,0}),
        field<float>(p,"maxArmLength",1.5f)};
    if(!finite(b.arm)||b.arm<=0)b.arm=1.5f;return b;
}
static void hand(void* p,bool right,void* head,const HandBasis& basis){
    SlowScope timing(right?"right hand":"left hand");
    if(!p||!head)return;
    auto t=field<void*>(p,right?"rightHandTransform":"leftHandTransform");
    auto follower=field<void*>(p,right?"rightHandFollower":"leftHandFollower");
    if(!t||!follower)return;
    const auto& aim=aims[right?1:0];
    Vec3 h=basis.pos,f=basis.f,side=basis.side,up=basis.up;
    // Separate angular aim and analog radial extension; both hands retain
    // their individual aim while sticks are reassigned to walk/look.
    float y=aim.yaw*Rad, a=aim.pitch*Rad;
    Vec3 dir=normalized((f*std::cos(y)+side*std::sin(y))*std::cos(a)+up*std::sin(a));
    Vec3 shoulder=side*(right?.23f:-.23f)+Vec3{0,-.28f,0};
    float arm=basis.arm;
    // Never extend past the original game's maximum head-to-hand distance.
    // Solve |shoulder + dir*d| <= arm for the forward distance d.
    float b=dot(shoulder,dir);
    float maxD=std::max(0.f,-b+std::sqrt(std::max(0.f,b*b+arm*arm-dot(shoulder,shoulder))));
    float nearD=std::min(.18f,maxD);
    float d=nearD+(maxD-nearD)*clamp(aim.reach,0,1);
    Vec3 at=h+shoulder+dir*d;
    Vec3 delta=at+h*(-1);
    if(length(delta)>arm)at=h+normalized(delta)*arm;
    climbHand(p,right,head,at,dir);
    delta=at+h*(-1);
    if(length(delta)>arm)at=h+normalized(delta)*arm;
    if(field<bool>(p,right?"rightHandDisabled":"leftHandDisabled"))at=h;
    if(lookRotation){
        void* args[]={&dir,&up};
        auto q=invoke(lookRotation,nullptr,args);
        if(q){auto rot=unbox<Quat>(q);set(t,"set_rotation",rot);set(follower,"set_rotation",rot);}
    }
    set(t,"set_position",at);
    // Preserve the game's original hand offsets and reach clamp if callable.
    auto actual=call(p,right?"CurrentRightHandPosition":"CurrentLeftHandPosition");
    Vec3 target=unbox<Vec3>(actual,at);
    if(method(api.object_get_class(p),"FollowerToHand",2)){
        void* a[]={follower,&target};call(p,"FollowerToHand",2,a);
    }else set(follower,"set_position",target);
}
// Native walking replaces Player.Update, so its private VR pose history
// otherwise becomes increasingly distant from the real rig. Turn() uses
// that history for collision sweeps; synchronize it before invoking Turn.
static void syncOriginalPose(void* p,void* head){
    auto copyPosition=[&](void* tr,const char* name){
        auto raw=call(tr,"get_position");if(!raw)return;
        auto v=unbox<Vec3>(raw);if(validVelocity(v))put(p,name,v);
    };
    copyPosition(transform(p),"lastPosition");
    copyPosition(head,"lastHeadPosition");
    copyPosition(field<void*>(p,"leftHandFollower"),"lastLeftHandPosition");
    copyPosition(field<void*>(p,"rightHandFollower"),"lastRightHandPosition");
    for(int h=0;h<2;h++){
        auto tr=field<void*>(p,h?"rightHandTransform":"leftHandTransform");
        auto raw=call(tr,"get_rotation");if(!raw)continue;
        auto q=unbox<Quat>(raw);
        if(finite(q.x)&&finite(q.y)&&finite(q.z)&&finite(q.w))
            put(p,h?"lastRightTurn":"lastLeftTurn",q);
    }
}
static bool confirmedModeChord(bool nativeChord,unsigned nativeKnown,unsigned unityBits,unsigned joystickBits){
    return nativeChord||(!(nativeKnown&768u)&&((unityBits&768u)==768u||(joystickBits&768u)==768u));
}
static unsigned locomotionEdges(unsigned edges,bool bufferedJump){
    unsigned motion=edges&(2u|8u|4u|64u);
    unsigned winner=(motion&2u)||bufferedJump?2u:(motion&8u)?8u:(motion&4u)?4u:(motion&64u)?64u:0u;
    // A buffered jump suppresses conflicting transitions but must never
    // synthesize a new B press or keep extending the buffer.
    return (edges&~(2u|8u|4u|64u))|(motion&winner);
}
static void updated(void* p,const void* info){
    using PerfClock=std::chrono::steady_clock;
    const auto frameStart=PerfClock::now();
    static auto prevFrameEnd=frameStart;
    auto gap=std::chrono::duration<float,std::milli>(frameStart-prevFrameEnd).count();
    if(gap>500.f)LOG("PERF gap between Player.Update calls %.1f ms",gap);
    struct PerfEnd {
        PerfClock::time_point start;PerfClock::time_point& end;
        ~PerfEnd(){end=PerfClock::now();float ms=std::chrono::duration<float,std::milli>(end-start).count();
            if(ms>40.f)LOG("PERF slow controller update %.1f ms",ms);}
    } perfEnd{frameStart,prevFrameEnd};
    if(firstTick){firstTick=false;LOG("Player.Update reached on Unity thread");}
    if(!p){origUpdate(p,info);return;}
    // The original Player is a singleton; a transient duplicate must not
    // steal input ownership or reset the active rig.
    auto instance=invoke(method(playerClass,"get_Instance",0),nullptr);
    if(instance&&instance!=p){origUpdate(p,info);return;}
    static MonoClock::time_point chordSince{};
    static bool chordLatched=false;
    if(p!=localPlayer){
        chordSince=MonoClock::time_point{};chordLatched=false;
        stop(localPlayer,false,false);closeMenu();resetHands();viewArmed=false;jumpBuffer=0;
        localPlayer=p;manualOff=false;previous=0;bridgeTime=0;sprint=crouch=false;
        activateAfter=MonoClock::time_point{};
    }
    unsigned gripSelection=0,menuEdges=0,released=0,reset=0;
    Pad in=readFrame(menuEdges,released,gripSelection,reset);
    static unsigned seenReset=0;
    // KillCam disables Player.Update, so its own hooks also suspend us.
    // Never run original locomotion manually while the game owns the rig.
    if(killBusy()){
        if(active)stop(p,false,false);
        scriptedSuspended=true;closeMenu();previous=in.bits;seenReset=reset;return;
    }
    if(scriptedSuspended){scriptedSuspended=false;previous=in.bits;menuEdges=released=gripSelection=0;pitch=get<Vec3>(transform(field<void*>(p,"headCollider")),"get_localEulerAngles").x;LOG("SCRIPTED rig returned to gameplay");}
    if(reset!=seenReset){
        seenReset=reset;chordSince=MonoClock::time_point{};chordLatched=false;stop(p,true,true);closeMenu();previous=0;bridgeTime=0;
        activateAfter=MonoClock::now()+std::chrono::milliseconds(250);
        LOG("INPUT reset generation %u; fresh native sample=%d",reset,in.present);
        if(!in.present){origUpdate(p,info);return;}
        activateAfter=MonoClock::time_point{};
    }
    const unsigned queuedNative=menuEdges;
    unsigned nativeBits=in.bits,unityBits=0,xrBits=0;
    // Native bridge first; skip Joystick sampling when Gamepad is authoritative.
    // Keep unobserved channels on their existing fallback routes.
    void* gp=unityPad();
    auto joy=gp?JoySample{}:readJoystick();unsigned joystickBits=joy.bits;
    if(!(in.known&64)&&padL3(gp))unityBits|=64;
    if(!(in.known&128)&&padButton(gp,"get_rightStickButton"))unityBits|=128;
    if(!(in.known&32)&&padButton(gp,"get_rightShoulder"))unityBits|=32;
    if(!(in.known&16)&&padButton(gp,"get_leftShoulder"))unityBits|=16;
    // Proven Android analog channels are authoritative. If Android only
    // reports endpoints, allow Unity's actual analog ReadValue to take over.
    // The proof persists through release but resets on source/lifecycle change.
    static void* pressureDevice=nullptr;
    static unsigned pressureReset=0,unityPressureProof=0;
    static PressureChannel pressure[2];
    void* pressureSource=gp?gp:joy.device;
    if(reset!=pressureReset){
        pressureReset=reset;pressure[0]={};pressure[1]={};unityPressureProof=0;
    }
    if(pressureSource!=pressureDevice){
        pressureDevice=pressureSource;unityPressureProof=0;
        for(auto& channel:pressure)if(channel.source==2)channel={};
    }
    // Read the Unity control only when Android has no proven channel or
    // Unity is still the selected owner. Android wins at a neutral boundary.
    float unityLT=((in.axes&16)&&pressure[0].source!=2)?-1.f:gp?padTrigger(gp,"get_leftTrigger"):joy.lt;
    float unityRT=((in.axes&32)&&pressure[1].source!=2)?-1.f:gp?padTrigger(gp,"get_rightTrigger"):joy.rt;
    if(fractionalTrigger(unityLT))unityPressureProof|=1;
    if(fractionalTrigger(unityRT))unityPressureProof|=2;
    // A lost Android owner means actual removal/clear, not a partial
    // motion event (Java preserves the validity bit for partial events).
    if(pressure[0].source==1&&!(in.axes&4))pressure[0]={};
    if(pressure[1].source==1&&!(in.axes&8))pressure[1]={};
    float androidLT=in.lt,androidRT=in.rt;auto pressureNow=MonoClock::now();
    in.lt=pressure[0].update(in.lt,bool(in.axes&4),bool(in.axes&16),unityLT,bool(unityPressureProof&1),bool(nativeBits&32768u));
    in.rt=pressure[1].update(in.rt,bool(in.axes&8),bool(in.axes&32),unityRT,bool(unityPressureProof&2),bool(nativeBits&65536u));
    if(pressure[0].source!=1)gripSelection&=~4u;
    if(pressure[1].source!=1)gripSelection&=~8u;
    static auto pressureLog=MonoClock::now();
    if(pressureNow-pressureLog>=std::chrono::milliseconds(750)){
        LOG("PRESSURE_NATIVE Android=%.3f/%.3f Unity=%.3f/%.3f chosen=%.3f/%.3f owners=%d/%d flags=%x digital=%x proven=%d/%d",androidLT,androidRT,unityLT,unityRT,in.lt,in.rt,pressure[0].source,pressure[1].source,in.axes,nativeBits&98304u,pressure[0].proven,pressure[1].proven);
        pressureLog=pressureNow;
    }
    if(!(in.known&512)&&get<bool>(call(gp,"get_selectButton"),"get_isPressed"))unityBits|=512;
    if(!(in.known&256)&&get<bool>(call(gp,"get_startButton"),"get_isPressed"))unityBits|=256;
    auto dpad=((in.known&(UpBit|DownBit|LeftBit|RightBit))!=(UpBit|DownBit|LeftBit|RightBit))?call(gp,"get_dpad"):nullptr;
    if(!(in.known&UpBit)&&get<bool>(call(dpad,"get_up"),"get_isPressed"))unityBits|=UpBit;
    if(!(in.known&DownBit)&&get<bool>(call(dpad,"get_down"),"get_isPressed"))unityBits|=DownBit;
    if(!(in.known&LeftBit)&&get<bool>(call(dpad,"get_left"),"get_isPressed"))unityBits|=LeftBit;
    if(!(in.known&RightBit)&&get<bool>(call(dpad,"get_right"),"get_isPressed"))unityBits|=RightBit;
    if(!(in.known&1)&&get<bool>(call(gp,"get_buttonSouth"),"get_isPressed"))unityBits|=1;
    if(!(in.known&2)&&get<bool>(call(gp,"get_buttonEast"),"get_isPressed"))unityBits|=2;
    if(!(in.known&8)&&padButton(gp,"get_buttonNorth"))unityBits|=8;
    if(!(in.known&4)&&padButton(gp,"get_buttonWest"))unityBits|=4;
    // Native observation is per control, never per entire controller.
    // XR fallback is used only when neither Android nor a Unity Gamepad supplies that button.
    if(!gp&&!in.present){
        if(!((in.known|joy.known)&64)&&xrStickClick(4))xrBits|=64;
        if(!((in.known|joy.known)&128)&&xrStickClick(5))xrBits|=128;
        if(!((in.known|joy.known)&1)&&xrFeature(5,"PrimaryButton"))xrBits|=1;
        if(!((in.known|joy.known)&2)&&xrFeature(5,"SecondaryButton"))xrBits|=2;
        if(!((in.known|joy.known)&4)&&xrFeature(4,"PrimaryButton"))xrBits|=4;
        if(!((in.known|joy.known)&8)&&xrFeature(4,"SecondaryButton"))xrBits|=8;
        if(!((in.known|joy.known)&256)&&xrFeature(4,"MenuButton"))xrBits|=256;
    }
    joystickBits&=~in.known;
    // A Gamepad is authoritative when present; Joystick contributes only
    // when no Gamepad is exposed, with XR used for unknown controls.
    if(gp)joystickBits=0;
    else xrBits&=~joy.known;
    in.bits=nativeBits|((unityBits|joystickBits|xrBits)&~in.known);
    unsigned actionEdges=menuEdges|(in.bits&~previous);
    menuEdges=actionEdges&MenuBits;
    if(!in.present&&!gp&&!joy.available)closeMenu();
    bool wasMenu=menuMode;
    bool changedMode=(menuEdges&ShareBit)!=0;
    if(menuEdges&ShareBit){
        if(menuMode)closeMenu();
        else{menuMode=true;chosenId=0;hud(true);}
        menuEdges=0; // do not activate an option on the same frame as mode change
        LOG("Menu mode %s",menuMode?"on":"off");
    }
    if(!(in.bits&2))menuBConsumed=false;
    if(menuMode&&(in.bits&2))menuBConsumed=true;
    bool suppressActions=wasMenu||menuMode||changedMode||bool((in.bits|previous)&ShareBit);
    // A merged Menu from one device and View from another must never
    // silently disable the controller. Require a deliberate same-source hold.
    bool chord=confirmedModeChord(in.modeChord,in.known,unityBits,joystickBits);
    if(!chord){chordSince=MonoClock::time_point{};chordLatched=false;}
    else{
        auto now=MonoClock::now();
        if(chordSince==MonoClock::time_point{})chordSince=now;
        if(!chordLatched&&now-chordSince>=std::chrono::milliseconds(250)){
            chordLatched=true;closeMenu();viewArmed=false;manualOff=!manualOff;
            LOG("INPUT deliberate mode chord; manualOff=%d",manualOff);
            if(manualOff)stop(p);
        }
    }
    if(in.bits&256)viewArmed=false;
    if(!in.present&&nativeMode){stop(p);closeMenu();previous=0;activateAfter=MonoClock::now()+std::chrono::milliseconds(250);origUpdate(p,info);return;}
    float dt=clamp(unbox<float>(invoke(method(timeClass,"get_deltaTime",0),nullptr),.016f),0,.05f);
    // In native mode an available Unity Gamepad supplies missing axes;
    // unrelated XR tracking must not compete with a physical stick.
    auto fallbackStick=[&](int node,const char* name,Vec2 joystick){
        if(gp){auto v=padStick(gp,name);return in.present?v:strongest(xr(node),v);}
        return in.present?joystick:strongest(xr(node),joystick);
    };
    Vec2 left=(in.axes&1)?Vec2{in.x,in.y}:fallbackStick(4,"get_leftStick",joy.left);
    Vec2 look=(in.axes&2)?Vec2{in.rx,in.ry}:fallbackStick(5,"get_rightStick",joy.right);
    // The scope guard reports after the action branches (including early
    // exits). Only an actual state readback is described as confirmed.
    struct DebugState {
        unsigned last=0,count=0,sourceNative=0,sourceUnity=0,sourceJoystick=0,sourceXR=0,seq=0,triggers=0;
        std::string result[17];float elapsed=0;
    };
    static DebugState debug;
    unsigned triggerNow=(in.lt>.5f?32768u:0u)|(in.rt>.5f?65536u:0u);
    unsigned debugEdges=actionEdges|(triggerNow&~debug.triggers);
    debug.triggers=triggerNow;
    if(debugEdges){
        debug.last=debugEdges;debug.sourceNative=(nativeBits|queuedNative)&debugEdges;
        debug.sourceUnity=unityBits&debugEdges;debug.sourceJoystick=joystickBits&debugEdges;debug.sourceXR=xrBits&debugEdges;
        if((debugEdges&32768)&&(in.axes&4))debug.sourceNative|=32768;
        if((debugEdges&65536)&&(in.axes&8))debug.sourceNative|=65536;
        for(unsigned i=0;i<17;i++)if(debugEdges&(1u<<i)){debug.count++;debug.result[i]="RECEIVED / not yet executed";}
    }
    if(in.rawSequence!=debug.seq){debug.seq=in.rawSequence;
        if(in.rawBit&&!(debugEdges&in.rawBit)){
            // Key arrived, but no mapped press was retained by this frame.
            debug.last=in.rawBit;debug.sourceNative=in.rawBit;debug.sourceUnity=debug.sourceJoystick=debug.sourceXR=0;
            for(unsigned i=0;i<17;i++)if(in.rawBit&(1u<<i))debug.result[i]="NO NEW EDGE";
        }
    }
    auto result=[&](unsigned bit,const char* label){
        if(!(debug.last&bit))return;
        for(unsigned i=0;i<17;i++)if(bit&(1u<<i))debug.result[i]=label;
    };
    if(debugEdges&32768)result(32768,"LEFT REACH + AIM input");
    if(debugEdges&65536)result(65536,"RIGHT REACH + AIM input");
    // Real monotonic wall time, not clamped gameplay deltaTime. Count
    // Unity frames between completed updates; fallback is labelled update Hz.
    using Clock=std::chrono::steady_clock;
    static auto reportAt=Clock::now(),sampleAt=reportAt;
    static int priorFrame=-1;static unsigned completedUpdates=0;static float fps=0;static bool fpsFromFrames=false;
    auto flush=[&](){
        ++completedUpdates;
        auto now=Clock::now();
        float interval=std::chrono::duration<float>(now-sampleAt).count();
        if(interval>=.75f){
            auto f=invoke(method(timeClass,"get_frameCount",0),nullptr);
            int frame=unbox<int>(f,-1);
            fpsFromFrames=frame>=0&&priorFrame>=0&&frame>=priorFrame;
            fps=fpsFromFrames?float(frame-priorFrame)/interval:float(completedUpdates)/interval;
            priorFrame=frame;completedUpdates=0;sampleAt=now;
        }
        if(!debugEdges&&std::chrono::duration<float>(now-reportAt).count()<2.f)return;
        reportAt=now;
        const char* labels[]={"A","B","X","Y","LB","RB","L3","R3","Menu","View","Share","Up","Down","Left","Right","LT","RT"};
        std::string line="Engine: ";
        if(!debug.last)line+="waiting for button";
        else{
            for(unsigned i=0;i<17;i++)if(debug.last&(1u<<i)){
                unsigned bit=1u<<i;line+=labels[i];line+=" [";
                line+=(debug.sourceNative&bit)?"Android":(debug.sourceUnity&bit)?"Gamepad":(debug.sourceJoystick&bit)?"Joystick":(debug.sourceXR&bit)?"XR":"axis/unknown";
                line+="] ";line+=debug.result[i];line+="\n";
            }
        }
        char tail[256];std::snprintf(tail,sizeof(tail),"Engine presses %u | Sprint %s\n%s %.1f | Gamepad %s | Joystick %s\nGeneric trigger %s\nL %.2f %.2f R %.2f %.2f\nLT %.2f RT %.2f",
            debug.count,sprint?"ON":"OFF",fpsFromFrames?"FPS":"Update Hz",fps,gp?"YES":"NO",joy.available?"YES":"NO",joy.genericTrigger?"ON":"OFF",left.x,left.y,look.x,look.y,in.lt,in.rt);
        line+="\n";line+=tail;line+="\nView: ";line+=viewState;
        // Passive logging from existing sampled values; no additional managed
        // calls or hooks. Log edges immediately, and heartbeat every 2 seconds.
        static auto lastLog=Clock::time_point{};
        if(debugEdges||std::chrono::duration<float>(now-lastLog).count()>=2.f){
            lastLog=now;
            LOG("CONTROL 17 ANALOG STABILITY native=%05X gamepad=%05X joystick=%05X xr=%05X merged=%05X edge=%05X seq=%u axes=%X known=%05X | %s",
                nativeBits,unityBits,joystickBits,xrBits,in.bits,debugEdges,in.rawSequence,in.axes,in.known,line.c_str());
        }
        // Logcat only: no JNI attach/detach or Android view refresh in gameplay.
    };
    struct FlushOnExit {decltype(flush)& f;~FlushOnExit(){f();}} onExit{flush};
    if(changedMode)result(ShareBit,menuMode?"MENU MODE ON":"MENU MODE OFF");
    if(suppressActions&&!changedMode){
        for(unsigned bit:{1u,2u,4u,8u,16u,32u})if(debugEdges&bit)result(bit,"BLOCKED / MENU MODE");
    }
    if(debugEdges&256)result(256,chord?"MODE CHORD":"UNASSIGNED");
    // Engage the fallback with either stick, stick click or sprint button.
    if(!in.present){
        if(mag(left)>.45f||mag(look)>.45f)bridgeTime+=dt;else bridgeTime=0;
    }
    // Cancel is higher priority than confirm. A menu action may change
    // scene/player ownership; never continue with stale gameplay objects.
    if(menuMode&&(menuEdges&2))menuEdges&=~1u;
    auto body=field<void*>(p,"playerRigidBody");auto cap=field<void*>(p,"bodyCollider");
    auto head=transform(field<void*>(p,"headCollider"));
    if(menuMode){
        endClimb();
        menuScanClock+=dt;
        if(menuEdges||menuScanClock>=.10f){menuScanClock=0;menuFrame(head,menuEdges);
            if(menuEdges&1)result(1,"MENU confirm requested");
            if(menuEdges&2)result(2,"MENU cancel requested");
            for(unsigned bit:{UpBit,DownBit,LeftBit,RightBit})if(menuEdges&bit)result(bit,"MENU navigation requested");
            if(menuEdges&3){jumpBuffer=0;previous=in.bits;return;}
        }
    }
    bool disabled=field<bool>(p,"disableMovement");
    bool ready=body&&cap&&head&&!get<bool>(body,"get_isKinematic",true);
    if(disabled||!ready){
        for(unsigned bit:{1u,2u,4u,8u,16u,32u,64u,128u,512u})if(debugEdges&bit)result(bit,"BLOCKED / PLAYER NOT READY");
        if(active){LOG("INPUT suspended: disableMovement=%d rigReady=%d",disabled,ready);if(ready)syncOriginalPose(p,head);}
        stop(p,false,false);previous=in.bits;if(get<bool>(p,"get_isActiveAndEnabled")&&ready&&!disabled)origUpdate(p,info);return;
    }
    if(active&&cap!=savedCollider){stop(p,false,false);previous=in.bits;origUpdate(p,info);return;}
    if(!active&&!manualOff&&!chord&&MonoClock::now()>=activateAfter&&(in.present||bridgeTime>.35f||(in.bits&(64|8|32))||(actionEdges&(1|2|4|8|16|32|64)))){
        if(!method(api.object_get_class(body),"set_linearVelocity",1)||!method(api.object_get_class(head),"get_forward",0)){origUpdate(p,info);return;}
        origEnabled=get<bool>(cap,"get_enabled");origTrigger=get<bool>(cap,"get_isTrigger");
        savedCollider=cap;colliderSaved=true;set(cap,"set_enabled",true);set(cap,"set_isTrigger",false);
        pitch=get<Vec3>(head,"get_localEulerAngles").x;if(pitch>180)pitch-=360;
        active=true;nativeMode=in.present;sprint=crouch=false;
        LOG("Xbox mode: %s",nativeMode?"Android native input":"XR left stick");
    }
    if(!active){for(unsigned bit:{1u,2u,4u,8u,16u,32u,64u,128u,512u})if(debugEdges&bit)result(bit,"BLOCKED / XBOX MODE OFF");previous=in.bits;origUpdate(p,info);return;}
    if(in.present)nativeMode=true;
    if(!crouch&&!climb.on)extendFloorSupport(p,cap,head);
    if(suppressActions)jumpBuffer=0;
    unsigned motionEdges=suppressActions?0:locomotionEdges(actionEdges,jumpBuffer>0);
    for(unsigned bit:{2u,4u,8u,64u})
        if(!suppressActions&&(actionEdges&bit)&&!(motionEdges&bit))result(bit,"Deferred / conflicting locomotion input");
    // RB alone toggles perspective on a queued press. View and R3 no
    // longer toggle the camera; Menu+View retains its existing chord.
    loadView();
    unsigned viewEdges=actionEdges&32u;
    if(viewEdges&&!suppressActions&&!chord){
        thirdWanted=!thirdWanted;viewRetryAt=MonoClock::time_point{};viewRequestedAt=MonoClock::now();thirdDraws=0;viewFailureReported=false;saveView();
        result(viewEdges,thirdWanted?"THIRD PERSON requested":"FIRST PERSON requested");
        LOG("VIEW RB edge native=%d unity=%d joystick=%d route=%d target=%s",bool((nativeBits|queuedNative)&32),bool(unityBits&32),bool(joystickBits&32),renderRoute.load(),thirdWanted?"third person":"first person");
    }else if(viewEdges)result(viewEdges,"VIEW suppressed / MENU");
    // Trigger-held aim: each trigger changes only its corresponding stick.
    // A small hysteresis prevents switching on/off around the resting value.
    left=dead(left);look=dead(look);
    aimLeftHeld=aimLatched(in.lt,aimLeftHeld);
    aimRightHeld=aimLatched(in.rt,aimRightHeld);
    // Resolve climbing before choosing stick ownership or applying grip.
    // An already-climbing B press remains a wall jump, never a reattach.
    if(motionEdges&8){
        if(climb.on){endClimb();result(8,"CLIMB released");}
        else{
            Vec3 forward=get<Vec3>(head,"get_forward");forward.y=0;forward=normalized(forward);
            if((!crouch||setCrouch(p,cap,head,false))&&beginClimb(p,body,head,forward)){
                sprint=false;sprintMoved=false;sprintNeutralTime=0;jumpBuffer=0;result(8,"CLIMB attached");
            }else{result(8,"CLIMB refused / wall or API");LOG("Climb refused: no eligible nearby wall or physics API");}
        }
    }
    bool leftAim=aimLeftHeld&&!climb.on&&!suppressActions;
    bool rightAim=aimRightHeld&&!climb.on&&!suppressActions;
    if(debugEdges&128)result(128,"UNASSIGNED");
    if(debugEdges&512)result(512,chord?"MODE CHORD":"UNASSIGNED");
    if(debugEdges&64&&leftAim)result(64,"SPRINT refused / LEFT HAND AIM");
    if(!suppressActions){
        if(motionEdges&4){
            if(climb.on)result(4,"BLOCKED / CLIMBING");
            else if(setCrouch(p,cap,head,!crouch))result(4,crouch?"CROUCH / support unchanged":"STAND original pose restored");
            else result(4,"CROUCH / STAND refused; see log");
        }
        if(actionEdges&16){bool ok=toggleLamp();result(16,ok?"LAMP state changed":"LAMP refused / unavailable");}
        if((actionEdges&1)&&!climb.on){
            unsigned selected=(leftAim?1u:0u)|(rightAim?2u:0u);
            // Prefer the atomic Android trigger snapshot for channels that
            // were actually observed at the moment A was pressed.
            if(gripSelection&4)selected=(selected&~1u)|(gripSelection&1u);
            if(gripSelection&8)selected=(selected&~2u)|(gripSelection&2u);
            toggleGrip(selected);
            result(1,selected==0?"HOLD LT OR RT":!localHands()?"GRIP state set / hands unavailable":selected==3?"BOTH grip state set":selected==1?"LEFT grip state set":"RIGHT grip state set");
        }else if(actionEdges&1)result(1,"BLOCKED / CLIMBING");
    }
    applyHeadDrop();
    applyGrip();
    Vec2 walking=leftAim?Vec2{}:left;
    Vec2 camera=rightAim?Vec2{}:look;
    Vec2 overflowL=leftAim?aimHand(0,left,dt):Vec2{};
    Vec2 overflowR=rightAim?aimHand(1,look,dt):Vec2{};
    Vec2 overflow=combineEdge(overflowL,overflowR);
    // Explicit free-camera input takes priority per axis, otherwise use
    // the hand overflow. Never add two requests into a faster camera turn.
    if(std::abs(camera.x)<.001f)camera.x=overflow.x;
    if(std::abs(camera.y)<.001f)camera.y=overflow.y;
    aims[0].reach=handReachResponse(in.lt);aims[1].reach=handReachResponse(in.rt);
    // L3 arms sprint on click (including a click shorter than a frame).
    // No need to keep the stick physically pressed while moving.
    if(leftAim||climb.on||suppressActions){sprint=false;sprintMoved=false;sprintNeutralTime=0;}
    if(motionEdges&64){
        if(!leftAim&&!climb.on&&(!crouch||setCrouch(p,cap,head,false))){
            sprint=true;sprintMoved=false;sprintNeutralTime=0;result(64,"SPRINT armed");
        }else result(64,"SPRINT refused / AIM, CLIMB or CROUCH");
    }
    if(sprint){
        if(mag(walking)>.001f){sprintMoved=true;sprintNeutralTime=0;result(64,"SPRINT moving");}
        else if(sprintMoved){sprintNeutralTime+=dt;if(sprintNeutralTime>=.12f){sprint=false;sprintMoved=false;sprintNeutralTime=0;result(64,"SPRINT ended / neutral");}}
    }else{sprintMoved=false;sprintNeutralTime=0;}
    if(std::abs(camera.x)>.001f){
        float turn=camera.x*YawRate*dt;
        if(std::abs(turn)>.0001f){syncOriginalPose(p,head);void* a[]={&turn};call(p,"Turn",1,a);}
    }
    pitch=clamp(pitch-camera.y*PitchRate*dt,-PitchLimit,PitchLimit);
    applyPitch(head);
    Vec3 f=get<Vec3>(head,"get_forward");f.y=0;float len=std::sqrt(f.x*f.x+f.z*f.z);
    if(len>.001f)f=f*(1/len);else f={0,0,1};Vec3 side{f.z,0,-f.x};
    Vec3 v{};
    static unsigned velocityFailures=0;
    auto failedVelocity=[&](){
        if(++velocityFailures==1)LOG("INPUT velocity access failed; will retry");
        if(velocityFailures>=3){LOG("INPUT velocity API failed three frames; restoring original control");stop(p,false,true);activateAfter=MonoClock::now()+std::chrono::milliseconds(250);velocityFailures=0;origUpdate(p,info);}
        previous=in.bits;
    };
    if(!readVelocity(body,v)){failedVelocity();return;}
    bool jumped=false;float queuedImpulse=0;
    jumpCooldown=std::max(0.f,jumpCooldown-dt);
    if(pendingJumpBody){
        if(pendingJumpBody!=body||climb.on||suppressActions)clearPendingJump();
        else{
            pendingJumpAge+=dt;
            auto pos=call(body,"get_position");
            if(!pos){clearPendingJump();}
            else{
                float rise=unbox<Vec3>(pos).y-pendingJumpY;
                if(v.y>.5f||rise>.05f){LOG("JUMP physics verified: vy=%.3f rise=%.3f",v.y,rise);clearPendingJump();}
                else if(pendingJumpAge>=.12f){
                    // Only retry once, while still standing at the original height.
                    // Never apply a second airborne impulse or bypass game locks.
                    if(std::abs(rise)<.05f&&std::abs(v.y)<.5f&&get<bool>(body,"get_useGravity")&&!(get<int>(body,"get_constraints")&4)&&ground(p,body,cap)){
                        v.y=pendingJumpTarget;jumped=true;LOG("JUMP physics impulse had no observed rise; single grounded velocity fallback");
                    }else LOG("JUMP physics verification inconclusive; no retry");
                    clearPendingJump();
                }
            }
        }
    }
    if(climb.on&&(motionEdges&2)){
        Vec3 away=climb.normal;endClimb();v=away*3.2f+Vec3{0,4.5f,0};jumped=true;jumpBuffer=0;result(2,"WALL JUMP requested");
    }
    if(climb.on){
        fixedWishReady=false;
        // Keep both hands on the wall; manual hand offsets are retained for
        // resuming ordinary gameplay. Automatic climbing keeps both sticks in walk/look roles.
        if(!climb.mantle)climb.timeout+=dt;
        Vec3 climbingVelocity{};
        if(climbVelocity(p,body,cap,head,walking,dt,climbingVelocity)){
            if(!writeVelocity(body,climbingVelocity)){failedVelocity();return;}velocityFailures=0;
            {auto basis=sampleHands(p,head);hand(p,false,head,basis);hand(p,true,head,basis);}
            put(p,"wasLeftHandTouching",false);put(p,"wasRightHandTouching",false);
            renderView(head,dt,true);previous=in.bits;return;
        }
        if(!readVelocity(body,v)){failedVelocity();return;}
    }
    // User measured about 25% below peers: 1 / 0.75 restores parity
    // if the estimate is accurate. Preserve crouch speed.
    float speed=crouch?2.2f:sprint?15.f:9.f;
    Vec3 wish=(f*walking.y+side*walking.x)*speed;
    // Distinguish a suppressed stick from a physics obstruction without
    // overriding collision, scripted immobilization or server gameplay.
    static float blockedFor=0;
    if(dt>0&&mag(left)>.45f&&length(Vec3{v.x,0,v.z})<.10f){
        blockedFor+=dt;if(blockedFor>=.75f){LOG("MOTION held but slow: left %.2f %.2f LT %.2f aim=%d menu=%d axes=%X velocity %.2f %.2f",left.x,left.y,in.lt,leftAim,suppressActions,in.axes,v.x,v.z);blockedFor=0;}
    }else blockedFor=0;
    fixedWish=wish;fixedWishReady=!jumped;fixedWishAt=MonoClock::now();
    // Use the actual physics tick for horizontal movement, as DesktopTestRig
    // does. Retain the old Update fallback if the fixed hook cannot install.
    if(!fixedMotionHooked&&!jumped){
        float step=1.f-std::exp(-dt*(sprint?12.f:22.f));
        v.x+=(wish.x-v.x)*step;v.z+=(wish.z-v.z)*step;
    }
    static auto speedLog=MonoClock::now();static Vec3 speedPos{};static bool speedPosValid=false;
    auto nowSpeed=MonoClock::now();
    if(nowSpeed-speedLog>=std::chrono::milliseconds(750)){
        auto pos=get<Vec3>(body,"get_position");float elapsed=std::chrono::duration<float>(nowSpeed-speedLog).count();
        float moved=speedPosValid?length(Vec3{pos.x-speedPos.x,0,pos.z-speedPos.z})/elapsed:0;
        if(mag(left)>.15f)LOG("WALK_MEASURE input=%.3f target=%.3f bodySpeed=%.3f travel=%.3f sprint=%d aim=%d fixed=%d damping=%.3f",mag(left),length(wish),length(Vec3{v.x,0,v.z}),moved,sprint,leftAim,fixedMotionHooked,get<float>(body,"get_linearDamping",-1));
        speedPos=pos;speedPosValid=true;speedLog=nowSpeed;
    }
    if(suppressActions||menuMode||climb.on)jumpBuffer=0;
    else if(!jumped&&(motionEdges&2))jumpBuffer=.25f;
    if(jumpBuffer>0&&!jumped){
        bool gravityOn=get<bool>(body,"get_useGravity");
        int constraints=get<int>(body,"get_constraints");
        if(jumpCooldown<=0&&v.y<=.5f&&gravityOn&&!(constraints&4)&&ground(p,body,cap)){
            jumpBuffer=0;
            if(crouch&&!setCrouch(p,cap,head,false)){result(2,"JUMP refused / overhead");}
            else{
                Vec3 gravity=unbox<Vec3>(invoke(method(physicsClass,"get_gravity",0),nullptr),{0,-7.6f,0});
                float target=std::sqrt(2.f*clamp(std::abs(gravity.y),1.f,20.f)*(2.f/.75f));
                // Queue a mass-independent physics-step impulse rather than
                // relying only on an Update-time velocity write. If the exact
                // AddForce overload is absent, use the original direct velocity path.
                queuedImpulse=std::max(0.f,target-v.y);
                if(!jumpForce){v.y=target;queuedImpulse=0;}
                jumped=true;jumpCooldown=.35f;result(2,"JUMP support verified / physics queued");
                LOG("JUMP support verified target=%.3f gravity=%.3f constraints=%d forceAPI=%d",target,gravity.y,constraints,jumpForce!=nullptr);
            }
        }else{
            jumpBuffer=std::max(0.f,jumpBuffer-dt);
            if(jumpBuffer<=0){result(2,"JUMP refused / support or body state");LOG("JUMP refused: sphere=%d ray=%d sweep=%d vy=%.3f gravity=%d constraints=%d",groundCast!=nullptr,climbRay!=nullptr,sweepMethod!=nullptr,v.y,gravityOn,constraints);}
        }
    }
    if(!fixedMotionHooked||jumped){
        if(!writeVelocity(body,v)){failedVelocity();return;}
    }
    velocityFailures=0;
    if(queuedImpulse>0){
        if(!applyJumpImpulse(body,queuedImpulse)){
            v.y+=queuedImpulse;
            if(!writeVelocity(body,v)){failedVelocity();return;}
            LOG("JUMP AddForce unavailable at runtime; used velocity fallback");
        }else{
            auto pos=call(body,"get_position");
            if(pos){auto at=unbox<Vec3>(pos);if(validVelocity(at)){pendingJumpBody=body;pendingJumpY=at.y;pendingJumpTarget=v.y+queuedImpulse;pendingJumpAge=0;}}
        }
    }
    if(jumped)LOG("JUMP requested, immediate vy=%.3f",get<Vec3>(body,"get_linearVelocity").y);
    {auto basis=sampleHands(p,head);hand(p,false,head,basis);hand(p,true,head,basis);}
    // The latched grips were applied before locomotion, including climbing frames.
    put(p,"wasLeftHandTouching",false);put(p,"wasRightHandTouching",false);
    renderView(head,dt,true);
    previous=in.bits;
}
// Handoff before Freeze disables Player.Update; after handoff the original
// KillCam owns all position, camera, grip and physics changes.
static bool isLocalKillCam(void* k){
    if(!alive(k))return false;
    auto local=localKillCam();
    return local?k==local:localPlayer&&field<void*>(k,"locomotion")==localPlayer;
}
static void suspendForKillCam(void* k){
    if(!isLocalKillCam(k))return;
    if(!scriptedSuspended){
        scriptedSuspended=true;
        if(active)stop(localPlayer,false,false);
        closeMenu();previous=0;
        LOG("SCRIPTED KillCam owns the rig; Xbox camera and locomotion suspended");
    }
}
static void killFreeze(void* k,const void* info){
    suspendForKillCam(k);
    origKillFreeze(k,info);
}
static void killLate(void* k,const void* info){
    if(isLocalKillCam(k)&&get<bool>(k,"get_Busy"))suspendForKillCam(k);
    origKillLate(k,info);
}
// The original KillCam already has a FixedUpdate callback on the local rig.
// Do not alter its original flying/death logic. Apply ordinary walking only
// after the original callback and only when locomotion still owns the body.
static void killFixed(void* k,const void* info){
    SlowScope timing("KillCam.FixedUpdate");
    origKillFixed(k,info);
    if(!active||scriptedSuspended||!fixedWishReady||climb.on||
       MonoClock::now()-fixedWishAt>std::chrono::milliseconds(250)||
       !isLocalKillCam(k)||get<bool>(k,"get_Busy")||
       field<float>(k,"flying")>0||!alive(localPlayer)||!get<bool>(localPlayer,"get_isActiveAndEnabled")||
       field<bool>(localPlayer,"disableMovement"))return;
    auto body=field<void*>(localPlayer,"playerRigidBody");
    if(!alive(body)||get<bool>(body,"get_isKinematic",true))return;
    Vec3 v;if(!readVelocity(body,v))return;
    float dt=clamp(unbox<float>(invoke(method(timeClass,"get_fixedDeltaTime",0),nullptr),.02f),0,.05f);
    Vec3 delta{fixedWish.x-v.x,0,fixedWish.z-v.z};
    float n=length(delta),maxStep=60.f*dt;
    if(n>maxStep&&n>.0001f)delta=delta*(maxStep/n);
    if(length(delta)>.001f){v.x+=delta.x;v.z+=delta.z;writeVelocity(body,v);}
}
static void snapped(void* p,const void* info){if(!active)origSnap(p,info);}
// TrackedPose also runs onBeforeRender. Do not let XR tracking overwrite
// the local controller-driven hand targets; unrelated objects and inactive
// VR retain the original behavior.
static void posed(void* p,const void* info){
    // Do not change the displaced local head during its scoped XR draw.
    if(scopedCamera&&active&&p&&localPlayer&&field<int>(p,"node",-1)==3&&
       transform(p)==transform(field<void*>(localPlayer,"headCollider")))return;
    if(active&&p&&localPlayer){
        auto tr=transform(p);
        int node=field<int>(p,"node",-1);
        auto head=transform(field<void*>(localPlayer,"headCollider"));
        if((node==4||node==5)&&tr){
            bool right=node==5;
            auto target=field<void*>(localPlayer,right?"rightHandTransform":"leftHandTransform");
            auto follower=field<void*>(localPlayer,right?"rightHandFollower":"leftHandFollower");
            if(head&&(tr==target||tr==follower)){return;}
        }
    }
    bool ownHead=active&&p&&localPlayer&&field<int>(p,"node",-1)==3&&
        transform(p)==duck.head;
    if(ownHead)removeHeadDrop();
    origPose(p,info);
    if(active&&p&&field<int>(p,"node",-1)==3){
        auto head=transform(p);
        auto playerHead=localPlayer?transform(field<void*>(localPlayer,"headCollider")):nullptr;
        if(head!=playerHead)return;
        applyPitch(head);
        applyHeadDrop();
        auto localHead=localPlayer?transform(field<void*>(localPlayer,"headCollider")):nullptr;
        // Hand collision and positioning run once per Player.Update only.
        // Rendering callbacks must not repeat physics queries.
        // Camera offset now belongs exclusively to the actual URP render scope.
        (void)localHead;
    }
}
static bool pressed(const void* info){
    // Active Xbox input toggles the lamp once from LB via the original Set().
    // Do not also process the legacy VR/keyboard button while active.
    if(active||menuMode)return false;
    return origPressed(info);
}
template<class T> static bool hook(void* c,const char* name,int n,T replacement,T* original){
    if(!c)return false;
    auto m=api.class_get_method_from_name(c,name,n);
    if(!m){LOG("Method missing: %s",name);return false;}
    void* address=*reinterpret_cast<void**>(m);Dl_info di{};
    if(!address||!dladdr(address,&di)||!di.dli_fname||!std::strstr(di.dli_fname,"libil2cpp.so")){LOG("Unsupported method pointer: %s",name);return false;}
    void* stub=shadowhook_hook_func_addr(address,reinterpret_cast<void*>(replacement),reinterpret_cast<void**>(original));
    int rc=stub?0:shadowhook_get_errno();
    LOG("Hook %s result=%d",name,rc);return stub!=nullptr;
}
// Install only exact managed methods with verified return/argument ABI.
// If the expected camera-stack method was stripped, use the exact list-based
// Render override. Do not hook both routes and apply the offset twice.
template<class T> static bool hookResolved(void* m,const char* label,T replacement,T* original){
    if(!m)return false;
    auto address=*reinterpret_cast<void**>(m);Dl_info di{};
    if(!address||!dladdr(address,&di)||!di.dli_fname||!std::strstr(di.dli_fname,"libil2cpp.so"))return false;
    void* stub=shadowhook_hook_func_addr(address,reinterpret_cast<void*>(replacement),reinterpret_cast<void**>(original));
    LOG("VIEW hook %s result=%d",label,stub?0:shadowhook_get_errno());return stub!=nullptr;
}
static bool staticMethod(void* m,bool expected){
    if(!m||!api.method_get_flags)return false;
    uint32_t impl=0;return bool(api.method_get_flags(m,&impl)&0x10)==expected;
}
template<size_t N> static int installRenderSize(void* stack,void* pipeline){
    if(staticMethod(stack,true)&&hookResolved(stack,"RenderCameraStack",renderedStack<N>,&originalStack<N>))return 1;
    if(staticMethod(pipeline,false)&&hookResolved(pipeline,"Render(List<Camera>)",renderedPipeline<N>,&originalPipeline<N>))return 2;
    return 0;
}
static void installViewHook(){
    if(!api.class_value_size||!api.method_get_flags||!api.class_get_methods||
       !api.method_get_name||!api.method_get_param_count||!api.method_get_param||
       !api.type_get_name||!api.free_mem){LOG("VIEW runtime ABI metadata unavailable");return;}
    auto context=klass("UnityEngine.Rendering","ScriptableRenderContext");
    auto urp=klass("UnityEngine.Rendering.Universal","UniversalRenderPipeline");
    if(!context||!urp){LOG("VIEW URP or context class unavailable");return;}
    uint32_t alignment=0;int32_t size=api.class_value_size(context,&alignment);
    if(alignment!=8||(size!=8&&size!=16&&size!=24&&size!=32)){
        LOG("VIEW unexpected render context ABI size=%d alignment=%u",size,alignment);return;
    }
    auto stack=exact(urp,"RenderCameraStack",{"UnityEngine.Rendering.ScriptableRenderContext","UnityEngine.Camera","System.Boolean"});
    void* pipeline=nullptr;void* it=nullptr;
    while(auto m=api.class_get_methods(urp,&it)){
        if(std::strcmp(api.method_get_name(m),"Render")||api.method_get_param_count(m)!=2)continue;
        char* a=api.type_get_name(api.method_get_param(m,0));
        char* b=api.type_get_name(api.method_get_param(m,1));
        bool match=a&&b&&!std::strcmp(a,"UnityEngine.Rendering.ScriptableRenderContext")&&
            std::strstr(b,"System.Collections.Generic.List")&&std::strstr(b,"UnityEngine.Camera");
        if(a)api.free_mem(a);if(b)api.free_mem(b);
        if(match){pipeline=m;break;}
    }
    int route=0;
    switch(size){
        case 8:route=installRenderSize<8>(stack,pipeline);break;
        case 16:route=installRenderSize<16>(stack,pipeline);break;
        case 24:route=installRenderSize<24>(stack,pipeline);break;
        case 32:route=installRenderSize<32>(stack,pipeline);break;
    }
    renderRoute.store(route);
    LOG("VIEW URP route=%d context=%d alignment=%u",route,size,alignment);
    if(!route)return;
    auto xr=klass("UnityEngine.Rendering.Universal","XRSystemUniversal");
    auto begin=exact(xr,"BeginLateLatching",{"UnityEngine.Camera","UnityEngine.Rendering.Universal.XRPassUniversal"});
    auto end=exact(xr,"EndLateLatching",{"UnityEngine.Camera","UnityEngine.Rendering.Universal.XRPassUniversal"});
    if(staticMethod(begin,true)&&staticMethod(end,true)){
        bool first=hookResolved(begin,"BeginLateLatching",lateBegin,&originalLateBegin);
        bool second=first&&hookResolved(end,"EndLateLatching",lateEnd,&originalLateEnd);
        pairedLateHooks.store(first&&second);
    }
    LOG("VIEW paired late-latching guard=%d",pairedLateHooks.load());
}
static void install(){
    for(int tries=0;tries<240;++tries){
        void* lib=dlopen("libil2cpp.so",RTLD_NOW|RTLD_NOLOAD);
        if(!lib){std::this_thread::sleep_for(std::chrono::milliseconds(500));continue;}
#define SYM(n) api.n=reinterpret_cast<decltype(api.n)>(dlsym(lib,"il2cpp_" #n));if(!api.n){LOG("Missing IL2CPP export " #n);return;}
        SYM(domain_get);SYM(domain_get_assemblies);SYM(assembly_get_image);SYM(class_from_name);
        SYM(class_get_method_from_name);SYM(class_get_field_from_name);SYM(class_get_parent);SYM(object_get_class);
        SYM(runtime_invoke);SYM(object_unbox);SYM(field_get_value);SYM(field_set_value);SYM(thread_attach);SYM(thread_detach);
#undef SYM
#define OPTIONAL(n,s) api.n=reinterpret_cast<decltype(api.n)>(dlsym(lib,"il2cpp_" s));
        OPTIONAL(string_new,"string_new");OPTIONAL(object_new,"object_new");OPTIONAL(value_box,"value_box");
        OPTIONAL(field_static_get_value,"field_static_get_value");
        OPTIONAL(class_get_type,"class_get_type");OPTIONAL(type_get_object,"type_get_object");
        OPTIONAL(class_get_methods,"class_get_methods");OPTIONAL(method_get_name,"method_get_name");OPTIONAL(method_is_generic,"method_is_generic");
        OPTIONAL(method_get_param_count,"method_get_param_count");OPTIONAL(method_get_param,"method_get_param");
        OPTIONAL(class_value_size,"class_value_size");OPTIONAL(method_get_flags,"method_get_flags");
        OPTIONAL(type_get_name,"type_get_name");OPTIONAL(free_mem,"free");
        OPTIONAL(array_length,"array_length");OPTIONAL(string_length,"string_length");OPTIONAL(string_chars,"string_chars");
#undef OPTIONAL
        auto domain=api.domain_get();if(!domain){dlclose(lib);std::this_thread::sleep_for(std::chrono::milliseconds(500));continue;}
        auto thread=api.thread_attach(domain);
        playerClass=klass("GorillaLocomotion","Player");sticksClass=klass("","GillaSticks");
        handsClass=klass("","GillaHands");timeClass=klass("UnityEngine","Time");
        lampClass=klass("","GillaHeadlamp");dynamiteClass=klass("","GillaDynamite");snapClass=klass("","SnapTurn");
        poseClass=klass("","TrackedPose");
        gamepadClass=klass("UnityEngine.InputSystem","Gamepad");
        joystickClass=klass("UnityEngine.InputSystem","Joystick");
        inputControlClass=klass("UnityEngine.InputSystem","InputControl");
        // Select the non-generic TryGetChildControl(string) only. Never
        // invoke an uninstantiated generic overload through IL2CPP.
        if(inputControlClass&&api.method_is_generic&&api.class_get_methods&&api.method_get_name&&api.method_get_param_count&&api.method_get_param&&api.type_get_name&&api.free_mem){
            void* it=nullptr;
            while(auto m=api.class_get_methods(inputControlClass,&it)){
                if(std::strcmp(api.method_get_name(m),"TryGetChildControl")||api.method_is_generic(m)||api.method_get_param_count(m)!=1)continue;
                char* type=api.type_get_name(api.method_get_param(m,0));
                bool match=type&&!std::strcmp(type,"System.String");if(type)api.free_mem(type);
                if(match){joystickChildMethod=m;break;}
            }
        }
        LOG("Joystick fallback: class=%d named controls=%d",joystickClass!=nullptr,joystickChildMethod!=nullptr);
        xrTrackingClass=klass("UnityEngine.XR","InputTracking");
        xrDevicesClass=klass("UnityEngine.XR","InputDevices");
        cameraClass=klass("UnityEngine","Camera");
        gameObjectClass=klass("UnityEngine","GameObject");
        objectClass=klass("UnityEngine","Object");
        physicsClass=klass("UnityEngine","Physics");
        prefsClass=klass("UnityEngine","PlayerPrefs");
        freecamClass=klass("","GillaFreecam");
        killcamClass=klass("","KillCam");
        monsterPlayerClass=klass("","MonsterPlayer");
        skinnedRendererClass=klass("UnityEngine","SkinnedMeshRenderer");
        childRenderersMethod=exact(gameObjectClass,"GetComponentsInChildren",{"System.Type","System.Boolean"});
        findMenuObjects=exact(objectClass,"FindObjectsByType",{"System.Type","UnityEngine.FindObjectsSortMode"});
        arrayGet=exact(klass("System","Array"),"GetValue",{"System.Int32"});
        projectPoint=exact(cameraClass,"WorldToViewportPoint",{"UnityEngine.Vector3"});
        menuRay=exact(physicsClass,"Raycast",{"UnityEngine.Vector3","UnityEngine.Vector3","System.Single","System.Int32","UnityEngine.QueryTriggerInteraction"});
        menuTypes.clear();
        for(auto name:{"PressKey","GillaDoorButton","GillaModeButton","BecomeMonsterButton"}){
            if(auto c=klass("",name))menuTypes.push_back(c);
        }
        if(!findMenuObjects||!arrayGet||!projectPoint||!menuRay)LOG("Menu API incomplete: no world-button selection");
        lookRotation=exact(klass("UnityEngine","Quaternion"),"LookRotation",{"UnityEngine.Vector3","UnityEngine.Vector3"});
        hitClass=klass("UnityEngine","RaycastHit");
        climbRay=exact(physicsClass,"Raycast",{"UnityEngine.Vector3","UnityEngine.Vector3","UnityEngine.RaycastHit&","System.Single","System.Int32","UnityEngine.QueryTriggerInteraction"});
        groundCast=exact(physicsClass,"SphereCast",{"UnityEngine.Vector3","System.Single","UnityEngine.Vector3","UnityEngine.RaycastHit&","System.Single","System.Int32","UnityEngine.QueryTriggerInteraction"});
        auto rigidbodyClass=klass("UnityEngine","Rigidbody");
        sweepMethod=exact(rigidbodyClass,"SweepTest",{"UnityEngine.Vector3","UnityEngine.RaycastHit&","System.Single","UnityEngine.QueryTriggerInteraction"});
        jumpForce=exact(rigidbodyClass,"AddForce",{"UnityEngine.Vector3","UnityEngine.ForceMode"});
        if(!climbRay||!sweepMethod||!hitClass||!api.value_box)LOG("Climb unavailable: exact physics API missing");
        cameraCast=exact(physicsClass,"SphereCast",{"UnityEngine.Vector3","System.Single","UnityEngine.Vector3","System.Single","System.Int32","UnityEngine.QueryTriggerInteraction"});
        if(!cameraCast&&!menuRay)LOG("Third person unavailable: no camera clearance API");
        if(!playerClass||!timeClass){if(thread)api.thread_detach(thread);dlclose(lib);std::this_thread::sleep_for(std::chrono::milliseconds(500));continue;}
        bool ok=hook(playerClass,"Update",0,updated,&origUpdate);
        if(ok){
            if(!hook(snapClass,"Update",0,snapped,&origSnap))LOG("WARNING: smooth turn may conflict with original SnapTurn");
            if(!hook(poseClass,"Apply",0,posed,&origPose))LOG("WARNING: head tracking may override pitch");
            hook(lampClass,"Pressed",0,pressed,&origPressed);
            if(!hook(handsClass,"Grip",2,controllerGrip,&origGripRead))LOG("WARNING: original XR grip may still affect Xbox grip");
            if(!hook(handsClass,"LateUpdate",0,handsLate,&origHandsLate))LOG("WARNING: empty hand finger animation may be unavailable");
            installViewHook();
            hook(killcamClass,"Freeze",0,killFreeze,&origKillFreeze);
            hook(killcamClass,"LateUpdate",0,killLate,&origKillLate);
            fixedMotionHooked=hook(killcamClass,"FixedUpdate",0,killFixed,&origKillFixed);
        }
        if(thread)api.thread_detach(thread);
        LOG("Native controller initialization %s",ok?"complete":"failed");return;
    }
    LOG("IL2CPP initialization timed out; original game untouched");
}
extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* javaVm,void*){
    vm=javaVm;
    LOG("XBOX CONTROL 17 ANALOG STABILITY native library loaded");int rc=shadowhook_init(SHADOWHOOK_MODE_UNIQUE,false);if(rc==0)std::thread(install).detach();else LOG("ShadowHook initialization error %d",rc);return JNI_VERSION_1_6;
}
