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

#define LOG(...) __android_log_print(ANDROID_LOG_INFO,"GillaXbox",__VA_ARGS__)
struct Vec2 { float x=0,y=0; };
struct Vec3 { float x=0,y=0,z=0; Vec3 operator+(Vec3 b)const{return{x+b.x,y+b.y,z+b.z};} Vec3 operator*(float f)const{return{x*f,y*f,z*f};} };
struct Pad { float x=0,y=0,rx=0,ry=0,lt=0,rt=0; unsigned bits=0; bool present=false; };
static Pad input;
static std::mutex lock;
static bool finite(float f){return std::isfinite(f);}
static float clamp(float x,float lo,float hi){return finite(x)?std::clamp(x,lo,hi):0.f;}
static Pad snapshot(){std::lock_guard<std::mutex> g(lock);return input;}
extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeMotion(JNIEnv*,jclass,jfloat x,jfloat y,jfloat rx,jfloat ry,jfloat lt,jfloat rt){
    std::lock_guard<std::mutex> g(lock);input.x=clamp(x,-1,1);input.y=clamp(y,-1,1);input.rx=clamp(rx,-1,1);input.ry=clamp(ry,-1,1);input.lt=clamp(lt,0,1);input.rt=clamp(rt,0,1);input.present=true;
}
extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeButtons(JNIEnv*,jclass,jint bits){
    std::lock_guard<std::mutex> g(lock);input.bits=bits;input.present=true;
}
extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeClear(JNIEnv*,jclass){
    std::lock_guard<std::mutex> g(lock);input=Pad{};
}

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
    void*(*thread_attach)(void*);
    void(*thread_detach)(void*);
} api{};
static void* playerClass=nullptr;
static void* sticksClass=nullptr;
static void* handsClass=nullptr;
static void* timeClass=nullptr;
static void* lampClass=nullptr;
static void* snapClass=nullptr;
static void* originalPlayerMethod=nullptr;
using Frame=void(*)(void*,const void*);
using Press=bool(*)(const void*);
static Frame origUpdate=nullptr,origSnap=nullptr;
static Press origPressed=nullptr;
static bool active=false,nativeMode=false,manualOff=false,sprint=false,crouch=false;
static bool origTrigger=false,origEnabled=false,colliderSaved=false;
static void* localPlayer=nullptr;
static unsigned previous=0;
static float pitch=0,bridgeTime=0;
static bool firstTick=true;
static std::unordered_map<std::string,void*> methods;

static void* klass(const char* ns,const char* name){
    size_t n=0; auto d=api.domain_get(); if(!d)return nullptr;
    auto as=api.domain_get_assemblies(d,&n);
    for(size_t i=0;as&&i<n;++i){auto c=api.class_from_name(api.assembly_get_image(as[i]),ns,name);if(c)return c;}return nullptr;
}
static void* method(void* c,const char* name,int argc){
    if(!c)return nullptr;
    std::string key=std::to_string(reinterpret_cast<uintptr_t>(c))+":"+name+":"+std::to_string(argc);
    auto it=methods.find(key);if(it!=methods.end())return it->second;
    for(void* p=c;p;p=api.class_get_parent(p)){auto m=api.class_get_method_from_name(p,name,argc);if(m){methods.emplace(key,m);return m;}}
    methods.emplace(key,nullptr);return nullptr;
}
static void* invoke(void* m,void* o,void** a=nullptr){
    if(!m)return nullptr;void* ex=nullptr;void* result=api.runtime_invoke(m,o,a,&ex);
    if(ex){static int reports=0;if(reports++<10)LOG("Managed call failed (exception); check logcat");return nullptr;}return result;
}
static void* call(void* o,const char* n,int count=0,void** args=nullptr){
    return o?invoke(method(api.object_get_class(o),n,count),o,args):nullptr;
}
template<typename T> static T unbox(void* o,T fallback=T{}){
    if(!o)return fallback;auto p=api.object_unbox(o);if(!p)return fallback;T t;std::memcpy(&t,p,sizeof(T));return t;
}
template<typename T> static T get(void* o,const char* n,T fallback=T{}){return unbox<T>(call(o,n),fallback);}
template<typename T> static void set(void* o,const char* n,T v){void* a[]={&v};call(o,n,1,a);}
template<typename T> static T field(void* o,const char* n,T fallback=T{}){
    if(!o)return fallback;auto f=api.class_get_field_from_name(api.object_get_class(o),n);if(!f)return fallback;
    T t{};api.field_get_value(o,f,&t);return t;
}
template<typename T> static void put(void* o,const char* n,T v){
    if(!o)return;auto f=api.class_get_field_from_name(api.object_get_class(o),n);if(f)api.field_set_value(o,f,&v);
}
static void* transform(void* o){return call(o,"get_transform");}
static float mag(Vec2 v){return std::sqrt(v.x*v.x+v.y*v.y);}
static Vec2 dead(Vec2 v,float dz=.16f){float m=mag(v);if(m<=dz||!finite(m))return{};float a=(std::min(m,1.f)-dz)/(1-dz);return{v.x*a/m,v.y*a/m};}
static Vec2 xr(int node){
    if(!sticksClass)return{};float dz=0;void* a[]={&node,&dz};
    return unbox<Vec2>(invoke(method(sticksClass,"Read",2),nullptr,a));
}
static void grip(int hand,bool down){void* a[]={&hand,&down};invoke(method(handsClass,"GripForTest",2),nullptr,a);}
static void stop(void* p){
    if(!active)return;
    auto body=field<void*>(p,"playerRigidBody");auto cap=field<void*>(p,"bodyCollider");
    if(body&&!get<bool>(body,"get_isKinematic",true)){auto v=get<Vec3>(body,"get_linearVelocity");v.x=v.z=0;set(body,"set_linearVelocity",v);}
    if(cap&&colliderSaved){set(cap,"set_isTrigger",origTrigger);set(cap,"set_enabled",origEnabled);}
    grip(0,false);grip(1,false);call(p,"InitializeValues");active=false;nativeMode=false;colliderSaved=false;bridgeTime=0;LOG("Original locomotion restored");
}
static bool ground(void* body){
    // Rigidbody.SweepTest(direction, out RaycastHit, maxDistance, QueryTriggerInteraction)
    // Large, aligned storage for the Unity 6 RaycastHit value type (no fixed field offsets).
    alignas(16) unsigned char hit[128]={};Vec3 down{0,-1,0};float distance=.14f;int ignore=1;
    void* a[]={&down,hit,&distance,&ignore};
    return unbox<bool>(call(body,"SweepTest",4,a));
}
static void hand(void* p,bool right,Vec3 h,Vec3 f,Vec3 side,float trigger){
    auto t=field<void*>(p,right?"rightHandTransform":"leftHandTransform");
    auto follower=field<void*>(p,right?"rightHandFollower":"leftHandFollower");
    if(!t||!follower)return;
    float reach=clamp(field<float>(p,"maxArmLength",1.1f)*.75f,.32f,1.05f);
    float d=.32f+(std::max(reach,.32f)-.32f)*clamp(trigger,0,1);
    Vec3 at=h+side*(right?.23f:-.23f)+Vec3{0,-.28f,0}+f*d;
    if(field<bool>(p,right?"rightHandDisabled":"leftHandDisabled"))at=h;
    set(t,"set_position",at);set(follower,"set_position",at);
}
static void updated(void* p,const void* info){
    if(firstTick){firstTick=false;LOG("Player.Update reached on Unity thread");}
    if(!p){origUpdate(p,info);return;}
    if(p!=localPlayer){localPlayer=p;active=false;nativeMode=false;colliderSaved=false;manualOff=false;previous=0;bridgeTime=0;sprint=crouch=false;}
    Pad in=snapshot();
    bool chord=(in.bits&768)==768,wasChord=(previous&768)==768;
    if(chord&&!wasChord){manualOff=!manualOff;if(manualOff)stop(p);}
    if(!in.present&&nativeMode)stop(p);
    float dt=clamp(unbox<float>(invoke(method(timeClass,"get_deltaTime",0),nullptr),.016f),0,.05f);
    Vec2 left=in.present?Vec2{in.x,in.y}:xr(4); // XRNode.LeftHand == 4
    Vec2 look=in.present?Vec2{in.rx,in.ry}:Vec2{};
    // XR-only bridge: engage after a deliberate sustained left-stick deflection.
    if(!in.present){if(mag(left)>.45f)bridgeTime+=dt;else bridgeTime=0;}
    auto body=field<void*>(p,"playerRigidBody");auto cap=field<void*>(p,"bodyCollider");
    auto head=transform(field<void*>(p,"headCollider"));
    if(field<bool>(p,"disableMovement")||!body||!cap||!head||get<bool>(body,"get_isKinematic",true)){
        stop(p);previous=in.bits;origUpdate(p,info);return;
    }
    if(!active&&!manualOff&&(in.present||bridgeTime>.35f)){
        if(!method(api.object_get_class(body),"set_linearVelocity",1)||!method(api.object_get_class(head),"get_forward",0)){origUpdate(p,info);return;}
        origEnabled=get<bool>(cap,"get_enabled");origTrigger=get<bool>(cap,"get_isTrigger");
        colliderSaved=true;set(cap,"set_enabled",true);set(cap,"set_isTrigger",false);
        pitch=get<Vec3>(head,"get_localEulerAngles").x;if(pitch>180)pitch-=360;
        active=true;nativeMode=in.present;sprint=crouch=false;
        LOG("Xbox mode: %s",nativeMode?"Android native input":"XR left stick");
    }
    if(!active||chord){previous=in.bits;origUpdate(p,info);return;}
    if(in.present)nativeMode=true;
    auto edge=[&](unsigned bit){return (in.bits&bit)&&!(previous&bit);};
    if(edge(64))sprint=!sprint;
    if(edge(128)){crouch=!crouch;if(crouch)sprint=false;}
    left=dead(left);look=dead(look);
    if(nativeMode){
        float turn=look.x*150.f*dt;void* a[]={&turn};call(p,"Turn",1,a);
        if(std::abs(look.y)>.001f){pitch=clamp(pitch-look.y*100.f*dt,-75,75);auto e=get<Vec3>(head,"get_localEulerAngles");e.x=pitch;set(head,"set_localEulerAngles",e);}
    }
    Vec3 f=get<Vec3>(head,"get_forward");f.y=0;float len=std::sqrt(f.x*f.x+f.z*f.z);
    if(len>.001f)f=f*(1/len);else f={0,0,1};Vec3 side{f.z,0,-f.x};
    auto v=get<Vec3>(body,"get_linearVelocity");
    float speed=crouch?2.2f:sprint?7.5f:4.5f;
    Vec3 wish=(f*left.y+side*left.x)*speed;
    float step=clamp(dt*35.f,0,1);v.x+=(wish.x-v.x)*step;v.z+=(wish.z-v.z)*step;
    if(edge(1)&&ground(body))v.y=6.26f;
    set(body,"set_linearVelocity",v);
    Vec3 h=get<Vec3>(head,"get_position");
    hand(p,false,h,f,side,in.lt);hand(p,true,h,f,side,in.rt);
    grip(0,(in.bits&16)!=0);grip(1,(in.bits&32)!=0);
    put(p,"wasLeftHandTouching",false);put(p,"wasRightHandTouching",false);
    previous=in.bits;
}
static void snapped(void* p,const void* info){if(!(active&&nativeMode))origSnap(p,info);}
static bool pressed(const void* info){if(active&&nativeMode)return(snapshot().bits&2)!=0;return origPressed(info);}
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
static void install(){
    for(int tries=0;tries<240;++tries){
        void* lib=dlopen("libil2cpp.so",RTLD_NOW|RTLD_NOLOAD);
        if(!lib){std::this_thread::sleep_for(std::chrono::milliseconds(500));continue;}
#define SYM(n) api.n=reinterpret_cast<decltype(api.n)>(dlsym(lib,"il2cpp_" #n));if(!api.n){LOG("Missing IL2CPP export " #n);return;}
        SYM(domain_get);SYM(domain_get_assemblies);SYM(assembly_get_image);SYM(class_from_name);
        SYM(class_get_method_from_name);SYM(class_get_field_from_name);SYM(class_get_parent);SYM(object_get_class);
        SYM(runtime_invoke);SYM(object_unbox);SYM(field_get_value);SYM(field_set_value);SYM(thread_attach);SYM(thread_detach);
#undef SYM
        auto domain=api.domain_get();if(!domain){dlclose(lib);std::this_thread::sleep_for(std::chrono::milliseconds(500));continue;}
        auto thread=api.thread_attach(domain);
        playerClass=klass("GorillaLocomotion","Player");sticksClass=klass("","GillaSticks");
        handsClass=klass("","GillaHands");timeClass=klass("UnityEngine","Time");
        lampClass=klass("","GillaHeadlamp");snapClass=klass("","SnapTurn");
        if(!playerClass||!timeClass){if(thread)api.thread_detach(thread);dlclose(lib);std::this_thread::sleep_for(std::chrono::milliseconds(500));continue;}
        bool ok=hook(playerClass,"Update",0,updated,&origUpdate);
        if(ok){hook(snapClass,"Update",0,snapped,&origSnap);hook(lampClass,"Pressed",0,pressed,&origPressed);}
        if(thread)api.thread_detach(thread);
        LOG("Native controller initialization %s",ok?"complete":"failed");return;
    }
    LOG("IL2CPP initialization timed out; original game untouched");
}
extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM*,void*){
    LOG("Native Xbox library loaded");int rc=shadowhook_init(SHADOWHOOK_MODE_UNIQUE,false);if(rc==0)std::thread(install).detach();else LOG("ShadowHook initialization error %d",rc);return JNI_VERSION_1_6;
}
