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
#include <cstdint>
#include <initializer_list>
#include <atomic>

#define LOG(...) __android_log_print(ANDROID_LOG_INFO,"GillaXbox",__VA_ARGS__)

// Stage 1: one input source, one player update, three controls.
// No grip, hand aiming, sprint, menu, third-person, XR fallback or render hooks.
struct V2 { float x=0,y=0; };
struct V3 { float x=0,y=0,z=0; };
struct Bounds { V3 center,extents; };
static bool valid(V3 v){return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);}
static float bounded(float x,float lo,float hi){return std::isfinite(x)?std::clamp(x,lo,hi):0.f;}
static V2 stick(float x,float y){
    x=bounded(x,-1,1);y=bounded(y,-1,1);
    float n=std::hypot(x,y);
    if(n<=.16f)return {};
    float gain=(std::min(n,1.f)-.16f)/(.84f*n);
    return {x*gain,y*gain};
}
static V3 moveToward(V3 current,V3 target,float step){
    float x=target.x-current.x,z=target.z-current.z,n=std::hypot(x,z);
    if(n>step&&n>0){x*=step/n;z*=step/n;}
    return {current.x+x,current.y,current.z+z};
}
static float signedAngle(float a){return std::remainder(a,360.f);}
struct Input {V2 move,look;bool connected=false,held=false,jump=false;};
static std::mutex inputLock;
static Input input;
static Input takeInput(){
    std::lock_guard<std::mutex> guard(inputLock);
    Input copy=input;input.jump=false;return copy;
}
extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeState(JNIEnv*,jclass,jfloat x,jfloat y,jfloat rx,jfloat ry,jboolean b){
    std::lock_guard<std::mutex> guard(inputLock);
    input.move=stick(x,y);input.look=stick(rx,ry);
    input.jump=input.jump||(b&&!input.held);input.held=b;input.connected=true;
}
extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeClear(JNIEnv*,jclass){
    std::lock_guard<std::mutex> guard(inputLock);input=Input{};
}

// Engine adapter: only APIs required by the three controls.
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
    void(*field_static_get_value)(void*,void*);
    void*(*thread_attach)(void*);
    void(*thread_detach)(void*);
    void*(*class_get_methods)(void*,void**);
    const char*(*method_get_name)(const void*);
    uint32_t(*method_get_param_count)(const void*);
    const void*(*method_get_param)(const void*,uint32_t);
    char*(*type_get_name)(const void*);
    void(*free_mem)(void*);
    int32_t(*class_value_size)(void*,uint32_t*);
    void*(*value_box)(void*,void*);
} api{};
static void *playerClass=nullptr,*objectClass=nullptr,*timeClass=nullptr,*physicsClass=nullptr,
    *killClass=nullptr,*freeClass=nullptr,*hitClass=nullptr,*sphereCast=nullptr,*sweepTest=nullptr;
using Clock=std::chrono::steady_clock;
struct Timing {
    const char* name;Clock::time_point start=Clock::now();
    ~Timing(){auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-start).count();if(ms>=80)LOG("STALL %s %lld ms",name,(long long)ms);}
};
static void* klass(const char* ns,const char* name){
    size_t count=0;auto list=api.domain_get_assemblies(api.domain_get(),&count);
    for(size_t i=0;list&&i<count;i++)
        if(auto c=api.class_from_name(api.assembly_get_image(list[i]),ns,name))return c;
    return nullptr;
}
static void* method(void* c,const char* name,int argc){
    for(;c;c=api.class_get_parent(c))if(auto m=api.class_get_method_from_name(c,name,argc))return m;
    return nullptr;
}
static void* invoke(void* m,void* o=nullptr,void** args=nullptr){
    if(!m)return nullptr;
    void* ex=nullptr;auto result=api.runtime_invoke(m,o,args,&ex);
    return ex?nullptr:result;
}
static void* call(void* o,const char* name,int n=0,void** args=nullptr){
    return o?invoke(method(api.object_get_class(o),name,n),o,args):nullptr;
}
template<class T> static bool unbox(void* object,T& result){
    if(!object)return false;
    auto p=api.object_unbox(object);if(!p)return false;
    std::memcpy(&result,p,sizeof(T));return true;
}
template<class T> static bool read(void* o,const char* name,T& value){return unbox(call(o,name),value);}
template<class T> static T field(void* o,const char* name,T fallback={}){
    if(!o)return fallback;
    auto f=api.class_get_field_from_name(api.object_get_class(o),name);
    if(!f)return fallback;
    T value{};api.field_get_value(o,f,&value);return value;
}
template<class T> static bool set(void* o,const char* name,T value){
    if(!o)return false;
    auto m=method(api.object_get_class(o),name,1);if(!m)return false;
    void* args[]={&value};void* ex=nullptr;api.runtime_invoke(m,o,args,&ex);return !ex;
}
static bool alive(void* o){
    if(!o)return false;
    void* args[]={o};bool result=false;
    return unbox(invoke(method(objectClass,"op_Implicit",1),nullptr,args),result)&&result;
}
static void* exact(void* c,const char* name,std::initializer_list<const char*> types){
    if(!c)return nullptr;
    void* it=nullptr;
    while(auto m=api.class_get_methods(c,&it)){
        if(std::strcmp(api.method_get_name(m),name)||api.method_get_param_count(m)!=types.size())continue;
        bool match=true;unsigned i=0;
        for(auto expected:types){
            char* actual=api.type_get_name(api.method_get_param(m,i++));
            if(!actual||std::strcmp(actual,expected))match=false;
            if(actual)api.free_mem(actual);
        }
        if(match)return m;
    }
    return nullptr;
}
static bool scripted(){
    bool busy=false,on=false;void* kill=nullptr;
    if(killClass)if(auto f=api.class_get_field_from_name(killClass,"Local"))api.field_static_get_value(f,&kill);
    if(alive(kill)&&read(kill,"get_Busy",busy)&&busy)return true;
    return unbox(invoke(method(freeClass,"get_On",0)),on)&&on;
}

// All scene state below is confined to Unity callbacks.
struct Session {
    void* player=nullptr;void* body=nullptr;void* cap=nullptr;void* head=nullptr;
    bool enabled=false,trigger=false;
    float yaw=0,pitch=0,jumpCooldown=0;
};
static Session session;
static std::atomic<bool> ready{false};
using Frame=void(*)(void*,const void*);
static Frame originalUpdate=nullptr,originalPose=nullptr,originalSnap=nullptr,originalFreeze=nullptr;
static void stop(bool resumeOriginal){
    if(!session.player)return;
    Session old=session;session={};
    if(alive(old.cap)){
        set(old.cap,"set_isTrigger",old.trigger);
        set(old.cap,"set_enabled",old.enabled);
    }
    if(resumeOriginal&&alive(old.player)&&alive(old.body)&&!scripted()&&!field<bool>(old.player,"disableMovement",true)){
        V3 v{};bool kinematic=true;
        if(read(old.body,"get_isKinematic",kinematic)&&!kinematic&&read(old.body,"get_linearVelocity",v)&&valid(v)){
            v.x=v.z=0;set(old.body,"set_linearVelocity",v);
        }
        // Reinitialize VR pose history once when returning control to the game.
        if(alive(field<void*>(old.player,"leftHandFollower"))&&alive(field<void*>(old.player,"rightHandFollower"))&&
           alive(field<void*>(old.player,"leftHandTransform"))&&alive(field<void*>(old.player,"rightHandTransform"))&&alive(old.head))
            call(old.player,"InitializeValues");
    }
    LOG("Stage 1 controller released");
}
static bool start(void* player,void* body,void* cap,void* head){
    bool enabled=false,trigger=false;V3 angle{};
    if(!read(cap,"get_enabled",enabled)||!read(cap,"get_isTrigger",trigger)||!read(head,"get_eulerAngles",angle)||!valid(angle))return false;
    bool actualEnabled=false,actualTrigger=true;
    if(!set(cap,"set_enabled",true)||!set(cap,"set_isTrigger",false)||
       !read(cap,"get_enabled",actualEnabled)||!actualEnabled||!read(cap,"get_isTrigger",actualTrigger)||actualTrigger){
        set(cap,"set_isTrigger",trigger);set(cap,"set_enabled",enabled);return false;
    }
    session={player,body,cap,head,enabled,trigger,signedAngle(angle.y),bounded(signedAngle(angle.x),-85,85),0};
    LOG("Stage 1 controller active");return true;
}
static bool floorHit(void* player,void* cap,unsigned char* storage){
    auto boxed=api.value_box(hitClass,storage);if(!boxed)return false;
    auto normal=field<V3>(boxed,"m_Normal");
    int id=field<int>(boxed,"m_Collider",0),bodyId=0,headId=0;
    return valid(normal)&&normal.y>=.5f&&id&&read(cap,"GetInstanceID",bodyId)&&
       read(field<void*>(player,"headCollider"),"GetInstanceID",headId)&&id!=bodyId&&id!=headId;
}
static bool ground(void* player,void* body,void* cap){
    if(!sphereCast||!hitClass)return false;
    Bounds b{};
    if(!read(cap,"get_bounds",b)||!valid(b.center)||!valid(b.extents)||b.extents.y<=0)return false;
    float radius=bounded(std::min(b.extents.x,b.extents.z)*.65f,.035f,.2f);
    V3 origin{b.center.x,b.center.y-b.extents.y+radius+.18f,b.center.z},down{0,-1,0};
    float distance=.36f;int mask=-5893,ignore=1; // Original KillCam solid mask.
    alignas(16) unsigned char storage[128]={};
    void* args[]={&origin,&radius,&down,storage,&distance,&mask,&ignore};
    bool hit=false;
    if(unbox(invoke(sphereCast,nullptr,args),hit)&&hit&&floorHit(player,cap,storage))return true;
    if(sweepTest){
        std::memset(storage,0,sizeof(storage));distance=.22f;hit=false;
        void* sweepArgs[]={&down,storage,&distance,&ignore};
        if(unbox(invoke(sweepTest,body,sweepArgs),hit)&&hit&&floorHit(player,cap,storage))return true;
    }
    return false;
}
static bool look(V2 input,float dt){
    session.yaw=signedAngle(session.yaw+input.x*150.f*dt);
    session.pitch=bounded(session.pitch-input.y*100.f*dt,-85,85);
    return set(session.head,"set_eulerAngles",V3{session.pitch,session.yaw,0});
}
static bool walkAndJump(const Input& pad,float dt){
    V3 velocity{};
    if(!read(session.body,"get_linearVelocity",velocity)||!valid(velocity))return false;
    float a=session.yaw*.017453292519943295f;
    float x=pad.move.x,z=pad.move.y;
    V3 target{9.f*(std::cos(a)*x+std::sin(a)*z),0,9.f*(-std::sin(a)*x+std::cos(a)*z)};
    velocity=moveToward(velocity,target,60.f*dt);
    session.jumpCooldown=std::max(0.f,session.jumpCooldown-dt);
    if(pad.jump){
        bool gravity=false;int constraints=0;V3 g{};
        bool bodyOk=read(session.body,"get_useGravity",gravity)&&read(session.body,"get_constraints",constraints);
        bool gravityOk=unbox(invoke(method(physicsClass,"get_gravity",0)),g)&&valid(g)&&g.y<0;
        bool support=ground(session.player,session.body,session.cap);
        bool ok=session.jumpCooldown<=0&&velocity.y<=.5f&&bodyOk&&gravity&&!(constraints&4)&&gravityOk&&support;
        LOG("JUMP request support=%d body=%d gravity=%d constraints=%d vy=%.3f cooldown=%.3f gravityAPI=%d",support,bodyOk,gravity,constraints,velocity.y,session.jumpCooldown,gravityOk);
        if(ok){
            velocity.y=std::sqrt(2.f*std::abs(g.y)*2.f);
            float grace=.20f;void* args[]={&velocity,&grace};
            auto launch=method(api.object_get_class(session.player),"Launch",2);
            void* ex=nullptr;
            if(launch){api.runtime_invoke(launch,session.player,args,&ex);if(!ex){session.jumpCooldown=.35f;LOG("JUMP original Launch called vy=%.3f",velocity.y);return true;}}
            LOG("JUMP original Launch unavailable, velocity fallback");session.jumpCooldown=.35f;
        }
    }
    return set(session.body,"set_linearVelocity",velocity);
}
static void update(void* p,const void* info){
    Timing timing{"Player.Update total"};
    static Clock::time_point last{};auto now=Clock::now();
    if(last.time_since_epoch().count()&&now-last>std::chrono::milliseconds(500))LOG("STALL Update gap %lld ms",(long long)std::chrono::duration_cast<std::chrono::milliseconds>(now-last).count());
    last=now;
    if(!ready.load(std::memory_order_acquire)||!p){originalUpdate(p,info);return;}
    if(invoke(method(playerClass,"get_Instance",0))!=p){originalUpdate(p,info);return;}
    Input pad=takeInput();
    if(scripted()){stop(false);originalUpdate(p,info);return;}
    auto body=field<void*>(p,"playerRigidBody"),cap=field<void*>(p,"bodyCollider");
    auto head=call(field<void*>(p,"headCollider"),"get_transform");
    bool kinematic=true;
    if(!pad.connected||field<bool>(p,"disableMovement",true)||!alive(body)||!alive(cap)||!alive(head)||
       !read(body,"get_isKinematic",kinematic)||kinematic){
        stop(!pad.connected);originalUpdate(p,info);return;
    }
    if(session.player&&(session.player!=p||session.body!=body||session.cap!=cap||session.head!=head))stop(false);
    if(!session.player&&!start(p,body,cap,head)){originalUpdate(p,info);return;}
    // Keep original collision/history/hand-follow update alive. Controller
    // horizontal velocity is applied afterwards, never during a scripted launch.
    {Timing phase{"original Player.Update"};originalUpdate(p,info);}
    if(session.player!=p||session.body!=body)return; // original update may hand off to KillCam
    if(scripted()||field<bool>(p,"disableMovement",true)||!alive(body)||!read(body,"get_isKinematic",kinematic)||kinematic){stop(false);return;}
    float nowGame=0;
    if(unbox(invoke(method(timeClass,"get_time",0)),nowGame)&&field<float>(p,"launchedUntil",-1.f)>nowGame){
        if(pad.jump)LOG("JUMP deferred: original launch in progress");return;
    }
    float dt=0;
    if(!unbox(invoke(method(timeClass,"get_deltaTime",0)),dt)||!std::isfinite(dt)||dt<=0)return;
    dt=std::min(dt,.05f);
    bool lookOk=false,walkOk=false;
    {Timing phase{"controller camera"};lookOk=look(pad.look,dt);}
    if(lookOk){Timing phase{"controller movement/jump"};walkOk=walkAndJump(pad,dt);}
    if(!lookOk||!walkOk){LOG("Stage 1 engine call failed; restoring original control");stop(true);}
}
static void pose(void* p,const void* info){
    Timing timing{"TrackedPose.Apply"};originalPose(p,info);
    if(!ready.load(std::memory_order_acquire)||!session.player||!p||field<int>(p,"node",-1)!=3)return;
    if(call(p,"get_transform")==session.head)set(session.head,"set_eulerAngles",V3{session.pitch,session.yaw,0});
}
static void snap(void* p,const void* info){if(!ready.load(std::memory_order_acquire)||!session.player)originalSnap(p,info);}
static void freeze(void* p,const void* info){
    Timing timing{"KillCam.Freeze"};LOG("GAME KillCam.Freeze entered");
    if(ready.load(std::memory_order_acquire)&&session.player&&field<void*>(p,"locomotion")==session.player){
        stop(false);takeInput();
    }
    originalFreeze(p,info);
}
static bool hook(void* c,const char* name,Frame replacement,Frame* original){
    auto m=method(c,name,0);if(!m)return false;
    void* address=*reinterpret_cast<void**>(m);Dl_info d{};
    if(!address||!dladdr(address,&d)||!d.dli_fname||!std::strstr(d.dli_fname,"libil2cpp.so"))return false;
    return shadowhook_hook_func_addr(address,reinterpret_cast<void*>(replacement),reinterpret_cast<void**>(original))!=nullptr;
}
static void install(){
    for(int n=0;n<240;n++){
        void* lib=dlopen("libil2cpp.so",RTLD_NOW|RTLD_NOLOAD);
        if(!lib){std::this_thread::sleep_for(std::chrono::milliseconds(500));continue;}
#define LOAD(n) api.n=reinterpret_cast<decltype(api.n)>(dlsym(lib,"il2cpp_" #n));if(!api.n){LOG("Stage 1 missing API " #n);dlclose(lib);return;}
        LOAD(domain_get);LOAD(domain_get_assemblies);LOAD(assembly_get_image);LOAD(class_from_name);
        LOAD(class_get_method_from_name);LOAD(class_get_field_from_name);LOAD(class_get_parent);LOAD(object_get_class);
        LOAD(runtime_invoke);LOAD(object_unbox);LOAD(field_get_value);LOAD(field_static_get_value);
        LOAD(thread_attach);LOAD(thread_detach);LOAD(class_get_methods);LOAD(method_get_name);
        LOAD(method_get_param_count);LOAD(method_get_param);LOAD(type_get_name);
        LOAD(class_value_size);LOAD(value_box);
#undef LOAD
        api.free_mem=reinterpret_cast<decltype(api.free_mem)>(dlsym(lib,"il2cpp_free"));if(!api.free_mem){dlclose(lib);return;}
        auto domain=api.domain_get();if(!domain){dlclose(lib);std::this_thread::sleep_for(std::chrono::milliseconds(500));continue;}
        auto thread=api.thread_attach(domain);if(!thread){dlclose(lib);return;}
        playerClass=klass("GorillaLocomotion","Player");objectClass=klass("UnityEngine","Object");
        timeClass=klass("UnityEngine","Time");physicsClass=klass("UnityEngine","Physics");
        killClass=klass("","KillCam");freeClass=klass("","GillaFreecam");hitClass=klass("UnityEngine","RaycastHit");
        auto poseClass=klass("","TrackedPose"),snapClass=klass("","SnapTurn");
        if(!playerClass||!objectClass||!timeClass||!physicsClass||!killClass||!freeClass||!poseClass||!snapClass||!hitClass){
            api.thread_detach(thread);dlclose(lib);std::this_thread::sleep_for(std::chrono::milliseconds(500));continue;
        }
        uint32_t alignment=0;int32_t size=api.class_value_size(hitClass,&alignment);
        if(size>0&&size<=128&&alignment<=16)
            sphereCast=exact(physicsClass,"SphereCast",{"UnityEngine.Vector3","System.Single","UnityEngine.Vector3","UnityEngine.RaycastHit&","System.Single","System.Int32","UnityEngine.QueryTriggerInteraction"});
        sweepTest=exact(klass("UnityEngine","Rigidbody"),"SweepTest",{"UnityEngine.Vector3","UnityEngine.RaycastHit&","System.Single","UnityEngine.QueryTriggerInteraction"});
        bool ok=sphereCast&&hook(poseClass,"Apply",pose,&originalPose)&&hook(snapClass,"Update",snap,&originalSnap)&&
          hook(killClass,"Freeze",freeze,&originalFreeze)&&hook(playerClass,"Update",update,&originalUpdate);
        ready.store(ok,std::memory_order_release);
        api.thread_detach(thread);
        LOG("REWRITE 01 initialization %s",ok?"OK":"FAILED; original game retained");return;
    }
    LOG("REWRITE 01 initialization timed out");
}
extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM*,void*){
    if(shadowhook_init(SHADOWHOOK_MODE_UNIQUE,false)==0)std::thread(install).detach();
    return JNI_VERSION_1_6;
}
