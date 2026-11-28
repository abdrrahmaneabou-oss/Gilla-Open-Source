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

#define LOG(...) __android_log_print(ANDROID_LOG_INFO,"GillaXbox",__VA_ARGS__)
struct Vec2 { float x=0,y=0; };
struct Vec3 { float x=0,y=0,z=0; Vec3 operator+(Vec3 b)const{return{x+b.x,y+b.y,z+b.z};} Vec3 operator*(float f)const{return{x*f,y*f,z*f};} };
struct Quat { float x=0,y=0,z=0,w=1; };
struct Pad { float x=0,y=0,rx=0,ry=0,lt=0,rt=0; unsigned bits=0; bool present=false; };
static Pad input;
static constexpr unsigned ShareBit=1024, UpBit=2048, DownBit=4096, LeftBit=8192, RightBit=16384;
static constexpr unsigned MenuBits=ShareBit|UpBit|DownBit|LeftBit|RightBit|3;
static unsigned pendingMenuEdges=0;
static JavaVM* vm=nullptr;
static jclass bridgeClass=nullptr;
static jmethodID hudMethod=nullptr;
static bool menuMode=false,menuBConsumed=false;
static float menuScanClock=0;
static int chosenId=0;

static std::mutex lock;
static unsigned takeMenuEdges(){std::lock_guard<std::mutex> g(lock);auto e=pendingMenuEdges;pendingMenuEdges=0;return e;}
static bool finite(float f){return std::isfinite(f);}
static float clamp(float x,float lo,float hi){return finite(x)?std::clamp(x,lo,hi):0.f;}
static Pad snapshot(){std::lock_guard<std::mutex> g(lock);return input;}
extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeMotion(JNIEnv*,jclass,jfloat x,jfloat y,jfloat rx,jfloat ry,jfloat lt,jfloat rt){
    std::lock_guard<std::mutex> g(lock);input.x=clamp(x,-1,1);input.y=clamp(y,-1,1);input.rx=clamp(rx,-1,1);input.ry=clamp(ry,-1,1);input.lt=clamp(lt,0,1);input.rt=clamp(rt,0,1);input.present=true;
}
extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeButtons(JNIEnv*,jclass,jint bits){
    std::lock_guard<std::mutex> g(lock);pendingMenuEdges|=(unsigned(bits)&~input.bits)&MenuBits;input.bits=bits;input.present=true;
}
extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeClear(JNIEnv*,jclass){
    std::lock_guard<std::mutex> g(lock);input=Pad{};pendingMenuEdges=0;
}

extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeUiInit(JNIEnv* env,jclass cls){
    if(!bridgeClass)bridgeClass=(jclass)env->NewGlobalRef(cls);
    if(bridgeClass)hudMethod=env->GetStaticMethodID(bridgeClass,"menuHud","(ZFFFF)V");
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
    const void*(*class_get_type)(void*);
    void*(*type_get_object)(const void*);
    void*(*class_get_methods)(void*,void**);
    const char*(*method_get_name)(const void*);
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
static void* xrTrackingClass=nullptr;
static void* xrDevicesClass=nullptr;
static void* cameraClass=nullptr;
static void* gameObjectClass=nullptr;
static void* objectClass=nullptr;
static void* physicsClass=nullptr;
static void* prefsClass=nullptr;
static void* freecamClass=nullptr;
static void* killcamClass=nullptr;
static void* thirdCam=nullptr;
static void* thirdObject=nullptr;
static void* baseCam=nullptr;
static int baseMask=0;
static bool maskSaved=false,thirdWanted=false,prefsLoaded=false,viewArmed=false;
static float viewBlend=0;
static constexpr float ViewDuration=.25f, ViewDistance=2.4f, ViewHeight=1.3f;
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
static void resetHands(){aims[0]=HandAim{};aims[1]=HandAim{};}
static void* lookRotation=nullptr;
static void* originalPlayerMethod=nullptr;
using Frame=void(*)(void*,const void*);
using Press=bool(*)(const void*);
static Frame origUpdate=nullptr,origSnap=nullptr,origPose=nullptr;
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
static void destroyThird(){
    if(maskSaved&&alive(baseCam))set(baseCam,"set_cullingMask",baseMask);
    if(alive(thirdCam))set(thirdCam,"set_enabled",false);
    if(alive(thirdObject)){
        void* a[]={thirdObject};invoke(method(objectClass,"Destroy",1),nullptr,a);
    }
    thirdCam=nullptr;thirdObject=nullptr;baseCam=nullptr;maskSaved=false;viewBlend=0;
}
static void loadView(){
    if(prefsLoaded)return;
    prefsLoaded=true;
    if(!prefsClass||!api.string_new)return;
    auto key=api.string_new("GillaXboxThirdPerson");
    int def=0;void* a[]={key,&def};
    thirdWanted=unbox<int>(invoke(method(prefsClass,"GetInt",2),nullptr,a))!=0;
}
static void saveView(){
    if(!prefsClass||!api.string_new)return;
    auto key=api.string_new("GillaXboxThirdPerson");
    int value=thirdWanted?1:0;void* a[]={key,&value};
    invoke(method(prefsClass,"SetInt",2),nullptr,a);
    invoke(method(prefsClass,"Save",0),nullptr);
}
static bool createThird(void* original){
    if(!alive(original)||!cameraClass||!gameObjectClass||!api.object_new||
       !api.class_get_type||!api.type_get_object||!api.string_new||!cameraCast)return false;
    auto add=exact(gameObjectClass,"AddComponent",{"System.Type"});
    auto ctor=exact(gameObjectClass,".ctor",{"System.String"});
    if(!add||!ctor||!method(cameraClass,"CopyFrom",1))return false;
    thirdObject=api.object_new(gameObjectClass);
    auto name=api.string_new("XboxThirdPersonCamera");
    void* ca[]={name};invoke(ctor,thirdObject,ca);
    if(!alive(thirdObject)){thirdObject=nullptr;return false;}
    auto type=api.type_get_object(api.class_get_type(cameraClass));
    void* aa[]={type};thirdCam=invoke(add,thirdObject,aa);
    if(!alive(thirdCam)){destroyThird();return false;}
    void* copy[]={original};invoke(method(cameraClass,"CopyFrom",1),thirdCam,copy);
    // Keep the original MainCamera tag and transform for gameplay and XR tracking.
    // Render through an untagged presentation-only camera, with no AudioListener.
    baseCam=original;baseMask=get<int>(original,"get_cullingMask");maskSaved=true;
    set(thirdCam,"set_depth",get<float>(original,"get_depth")+1.f);
    set(thirdCam,"set_nearClipPlane",.035f);
    set(thirdCam,"set_enabled",true);
    LOG("Third-person presentation camera created");
    return true;
}
static bool blocked(Vec3 from,Vec3 dir,float distance){
    // Match the original spectator's solid layer exclusions and ignore triggers.
    float radius=.12f;int mask=~0x1704,ignore=1;
    void* a[]={&from,&radius,&dir,&distance,&mask,&ignore};
    return unbox<bool>(invoke(cameraCast,nullptr,a));
}
static Vec3 safeOffset(Vec3 origin,Vec3 offset){
    float dist=length(offset);
    if(dist<.001f)return {};
    Vec3 dir=offset*(1.f/dist);
    if(!blocked(origin,dir,dist))return offset;
    float lo=0,hi=dist;
    for(int i=0;i<8;i++){
        float mid=(lo+hi)*.5f;
        if(blocked(origin,dir,mid))hi=mid;else lo=mid;
    }
    return dir*std::max(0.f,lo-.08f);
}
static void renderView(void* head,float dt,bool advance){
    if(!active||!head)return;
    loadView();
    // Never take ownership of the original death/free camera.
    void* kill=nullptr;
    if(killcamClass&&api.field_static_get_value){
        auto f=api.class_get_field_from_name(killcamClass,"Local");
        if(f)api.field_static_get_value(f,&kill);
    }
    if((alive(kill)&&get<bool>(kill,"get_Busy"))||
       unbox<bool>(invoke(method(freecamClass,"get_On",0),nullptr))){destroyThird();return;}
    auto original=invoke(method(cameraClass,"get_main",0),nullptr);
    if(!alive(original)){destroyThird();return;}
    if(thirdCam&&(!alive(thirdCam)||baseCam!=original))destroyThird();
    if(!thirdWanted&&viewBlend<=0.f){if(thirdCam)destroyThird();return;}
    if(!thirdCam&&!createThird(original))return;
    if(advance)viewBlend=clamp(viewBlend+(thirdWanted?1.f:-1.f)*dt/ViewDuration,0,1);
    if(!thirdWanted&&viewBlend<=0.f){destroyThird();return;}
    float t=viewBlend*viewBlend*(3.f-2.f*viewBlend);
    auto first=transform(original),out=transform(thirdCam);
    if(!first||!out){destroyThird();return;}
    Vec3 origin=get<Vec3>(first,"get_position");
    Vec3 forward=get<Vec3>(head,"get_forward"),up=get<Vec3>(head,"get_up");
    // Orbit with the existing yaw and pitch; never change the player's actual pose.
    Vec3 offset=(forward*(-ViewDistance)+up*ViewHeight)*t;
    Vec3 safe=safeOffset(origin,offset);
    set(out,"set_position",origin+safe);
    set(out,"set_rotation",get<Quat>(head,"get_rotation"));
    // Reveal the local mirror body, hide first-person-only meshes when pulled back.
    bool bodyVisible=length(safe)>.40f;
    int mask=bodyVisible?(baseMask|MirrorOnlyLayer)&~FirstPersonLayer:baseMask;
    set(thirdCam,"set_cullingMask",mask);
    set(baseCam,"set_cullingMask",0);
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
    auto cam=alive(thirdCam)?thirdCam:invoke(method(cameraClass,"get_main",0),nullptr);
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
static bool xrStickClick(int node){
    if(!xrTrackingClass||!xrDevicesClass||!api.string_new)return false;
    void* args[]={&node};
    auto id=unbox<uint64_t>(invoke(method(xrTrackingClass,"GetDeviceIdAtXRNode",1),nullptr,args),UINT64_MAX);
    if(id==UINT64_MAX)return false;
    auto usage=api.string_new("Primary2DAxisClick");
    bool down=false;
    void* feature[]={&id,usage,&down};
    return unbox<bool>(invoke(method(xrDevicesClass,"TryGetFeatureValue_bool",3),nullptr,feature))&&down;
}
static bool padButton(void* pad,const char* name){return get<bool>(call(pad,name),"get_isPressed");}
static float padTrigger(void* pad,const char* name){return clamp(unbox<float>(call(call(pad,name),"ReadValue")),0,1);}
static Vec2 strongest(Vec2 a,Vec2 b){return mag(a)>=mag(b)?a:b;}
static void applyPitch(void* head){
    if(!head)return;
    auto e=get<Vec3>(head,"get_localEulerAngles");
    e.x=pitch;
    set(head,"set_localEulerAngles",e);
}
static void grip(int hand,bool down){void* a[]={&hand,&down};invoke(method(handsClass,"GripForTest",2),nullptr,a);}
static void stop(void* p){
    destroyThird();viewArmed=false;resetHands();
    if(!active)return;
    auto body=field<void*>(p,"playerRigidBody");auto cap=field<void*>(p,"bodyCollider");
    if(body&&!get<bool>(body,"get_isKinematic",true)){auto v=get<Vec3>(body,"get_linearVelocity");v.x=v.z=0;set(body,"set_linearVelocity",v);}
    if(cap&&colliderSaved){set(cap,"set_isTrigger",origTrigger);set(cap,"set_enabled",origEnabled);}
    grip(0,false);grip(1,false);call(p,"InitializeValues");active=false;nativeMode=false;colliderSaved=false;bridgeTime=0;sprint=false;LOG("Original locomotion restored");
}
static bool ground(void* body){
    // Rigidbody.SweepTest(direction, out RaycastHit, maxDistance, QueryTriggerInteraction)
    // Large, aligned storage for the Unity 6 RaycastHit value type (no fixed field offsets).
    alignas(16) unsigned char hit[128]={};Vec3 down{0,-1,0};float distance=.14f;int ignore=1;
    void* a[]={&down,hit,&distance,&ignore};
    return unbox<bool>(call(body,"SweepTest",4,a));
}
// Remaining fraction of the stick input after the hand reaches a limit.
// The camera receives only the overflow, including a partial boundary frame.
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
static void hand(void* p,bool right,void* head){
    if(!p||!head)return;
    auto t=field<void*>(p,right?"rightHandTransform":"leftHandTransform");
    auto follower=field<void*>(p,right?"rightHandFollower":"leftHandFollower");
    if(!t||!follower)return;
    const auto& aim=aims[right?1:0];
    Vec3 h=get<Vec3>(head,"get_position");
    Vec3 f=normalized(get<Vec3>(head,"get_forward"));
    Vec3 side=normalized(get<Vec3>(head,"get_right"),{1,0,0});
    Vec3 up=normalized(get<Vec3>(head,"get_up"),{0,1,0});
    // Separate angular aim and analog radial extension; both hands retain
    // their individual aim while sticks are reassigned to walk/look.
    float y=aim.yaw*Rad, a=aim.pitch*Rad;
    Vec3 dir=normalized((f*std::cos(y)+side*std::sin(y))*std::cos(a)+up*std::sin(a));
    Vec3 shoulder=side*(right?.23f:-.23f)+Vec3{0,-.28f,0};
    float arm=field<float>(p,"maxArmLength",1.5f);
    if(!finite(arm)||arm<=0)arm=1.5f;
    // Never extend past the original game's maximum head-to-hand distance.
    // Solve |shoulder + dir*d| <= arm for the forward distance d.
    float b=dot(shoulder,dir);
    float maxD=std::max(0.f,-b+std::sqrt(std::max(0.f,b*b+arm*arm-dot(shoulder,shoulder))));
    float nearD=std::min(.18f,maxD);
    float d=nearD+(maxD-nearD)*clamp(aim.reach,0,1);
    Vec3 at=h+shoulder+dir*d;
    Vec3 delta=at+h*(-1);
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
    set(follower,"set_position",unbox<Vec3>(actual,at));
}
static void updated(void* p,const void* info){
    if(firstTick){firstTick=false;LOG("Player.Update reached on Unity thread");}
    if(!p){origUpdate(p,info);return;}
    if(p!=localPlayer){closeMenu();destroyThird();resetHands();viewArmed=false;localPlayer=p;active=false;nativeMode=false;colliderSaved=false;manualOff=false;previous=0;bridgeTime=0;sprint=crouch=false;}
    Pad in=snapshot();unsigned menuEdges=takeMenuEdges();
    // Native bridge first, with Unity Gamepad and XR stick clicks as fallback.
    void* gp=unityPad();
    if(padL3(gp)||(!in.present&&xrStickClick(4)))in.bits|=64;
    if(padButton(gp,"get_rightStickButton")||(!in.present&&xrStickClick(5)))in.bits|=128;
    if(padButton(gp,"get_rightShoulder"))in.bits|=32;
    if(padButton(gp,"get_leftShoulder"))in.bits|=16;
    in.lt=std::max(in.lt,padTrigger(gp,"get_leftTrigger"));
    in.rt=std::max(in.rt,padTrigger(gp,"get_rightTrigger"));
    if(get<bool>(call(gp,"get_selectButton"),"get_isPressed"))in.bits|=512;
    if(get<bool>(call(gp,"get_startButton"),"get_isPressed"))in.bits|=256;
    auto dpad=call(gp,"get_dpad");
    if(get<bool>(call(dpad,"get_up"),"get_isPressed"))in.bits|=UpBit;
    if(get<bool>(call(dpad,"get_down"),"get_isPressed"))in.bits|=DownBit;
    if(get<bool>(call(dpad,"get_left"),"get_isPressed"))in.bits|=LeftBit;
    if(get<bool>(call(dpad,"get_right"),"get_isPressed"))in.bits|=RightBit;
    if(get<bool>(call(gp,"get_buttonSouth"),"get_isPressed"))in.bits|=1;
    if(get<bool>(call(gp,"get_buttonEast"),"get_isPressed"))in.bits|=2;
    menuEdges|=(in.bits&~previous)&MenuBits;
    if(!in.present&&!gp)closeMenu();
    if(menuEdges&ShareBit){
        if(menuMode)closeMenu();
        else{menuMode=true;chosenId=0;hud(true);}
        menuEdges=0; // do not activate an option on the same frame as mode change
        LOG("Menu mode %s",menuMode?"on":"off");
    }
    if(!(in.bits&2))menuBConsumed=false;
    if(menuMode&&(in.bits&2))menuBConsumed=true;
    bool suppressActions=menuMode||bool((in.bits|previous|menuEdges)&ShareBit);
    bool chord=(in.bits&768)==768,wasChord=(previous&768)==768;
    if(chord&&!wasChord){closeMenu();viewArmed=false;manualOff=!manualOff;if(manualOff)stop(p);}
    if(in.bits&256)viewArmed=false;
    if(!in.present&&nativeMode)stop(p);
    float dt=clamp(unbox<float>(invoke(method(timeClass,"get_deltaTime",0),nullptr),.016f),0,.05f);
    Vec2 left=in.present?Vec2{in.x,in.y}:strongest(xr(4),padStick(gp,"get_leftStick"));
    Vec2 look=in.present?Vec2{in.rx,in.ry}:strongest(xr(5),padStick(gp,"get_rightStick"));
    // Engage the fallback with either stick, stick click or sprint button.
    if(!in.present){
        if(mag(left)>.45f||mag(look)>.45f)bridgeTime+=dt;else bridgeTime=0;
    }
    auto body=field<void*>(p,"playerRigidBody");auto cap=field<void*>(p,"bodyCollider");
    auto head=transform(field<void*>(p,"headCollider"));
    if(menuMode){
        menuScanClock+=dt;
        if(menuEdges||menuScanClock>=.10f){menuScanClock=0;menuFrame(head,menuEdges);}
    }
    if(field<bool>(p,"disableMovement")||!body||!cap||!head||get<bool>(body,"get_isKinematic",true)){
        stop(p);previous=in.bits;origUpdate(p,info);return;
    }
    if(!active&&!manualOff&&(in.present||bridgeTime>.35f||(in.bits&(64|128|32))||(in.bits&512))){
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
    // Toggle on release of a standalone View press so Menu+View never toggles perspective.
    loadView();
    if(edge(512)&&!(in.bits&256))viewArmed=true;
    if(!(in.bits&512)&&(previous&512)){
        if(viewArmed&&!(in.bits&256)){thirdWanted=!thirdWanted;saveView();LOG("View: %s",thirdWanted?"third person":"first person");}
        viewArmed=false;
    }
    // L3/R3 are held modifiers. Each stick controls its own hand while
    // pressed, then resumes movement/camera immediately when released.
    static bool sprintMoved=false;
    left=dead(left);look=dead(look);
    bool leftAim=(in.bits&64)!=0,rightAim=(in.bits&128)!=0;
    Vec2 walking=leftAim?Vec2{}:left;
    Vec2 camera=rightAim?Vec2{}:look;
    Vec2 overflowL=leftAim?aimHand(0,left,dt):Vec2{};
    Vec2 overflowR=rightAim?aimHand(1,look,dt):Vec2{};
    Vec2 overflow=combineEdge(overflowL,overflowR);
    // Explicit free-camera input takes priority per axis, otherwise use
    // the hand overflow. Never add two requests into a faster camera turn.
    if(std::abs(camera.x)<.001f)camera.x=overflow.x;
    if(std::abs(camera.y)<.001f)camera.y=overflow.y;
    aims[0].reach=clamp(in.lt,0,1);aims[1].reach=clamp(in.rt,0,1);
    // RB arms sprint; returning the movement stick to neutral after
    // actually moving disarms it. RB is no longer a grip button.
    if(edge(32)){sprint=true;sprintMoved=false;}
    if(sprint){
        if(mag(walking)>.001f)sprintMoved=true;
        else if(sprintMoved&&mag(left)<.001f){sprint=false;sprintMoved=false;}
    }else sprintMoved=false;
    if(std::abs(camera.x)>.001f){
        float turn=camera.x*YawRate*dt;
        void* a[]={&turn};call(p,"Turn",1,a);
    }
    pitch=clamp(pitch-camera.y*PitchRate*dt,-PitchLimit,PitchLimit);
    applyPitch(head);
    Vec3 f=get<Vec3>(head,"get_forward");f.y=0;float len=std::sqrt(f.x*f.x+f.z*f.z);
    if(len>.001f)f=f*(1/len);else f={0,0,1};Vec3 side{f.z,0,-f.x};
    auto v=get<Vec3>(body,"get_linearVelocity");
    float speed=sprint?7.5f:4.5f;
    Vec3 wish=(f*walking.y+side*walking.x)*speed;
    float step=clamp(dt*35.f,0,1);v.x+=(wish.x-v.x)*step;v.z+=(wish.z-v.z)*step;
    if(!suppressActions&&!menuMode&&edge(1)&&ground(body))v.y=6.26f;
    set(body,"set_linearVelocity",v);
    hand(p,false,head);hand(p,true,head);
    // Keep the previously provisional LB grip only; right grip awaits the
    // final binding decision. Do not make sprint grab or release objects.
    grip(0,(in.bits&16)!=0);grip(1,false);
    put(p,"wasLeftHandTouching",false);put(p,"wasRightHandTouching",false);
    renderView(head,dt,true);
    previous=in.bits;
}
static void snapped(void* p,const void* info){if(!active)origSnap(p,info);}
// TrackedPose also runs onBeforeRender. Do not let XR tracking overwrite
// the local controller-driven hand targets; unrelated objects and inactive
// VR retain the original behavior.
static void posed(void* p,const void* info){
    if(active&&p&&localPlayer){
        auto tr=transform(p);
        int node=field<int>(p,"node",-1);
        auto head=transform(field<void*>(localPlayer,"headCollider"));
        if((node==4||node==5)&&tr){
            bool right=node==5;
            auto target=field<void*>(localPlayer,right?"rightHandTransform":"leftHandTransform");
            auto follower=field<void*>(localPlayer,right?"rightHandFollower":"leftHandFollower");
            if(head&&(tr==target||tr==follower)){hand(localPlayer,right,head);return;}
        }
    }
    origPose(p,info);
    if(active&&p&&field<int>(p,"node",-1)==3){
        auto head=transform(p);
        applyPitch(head);
        auto ownHead=localPlayer?transform(field<void*>(localPlayer,"headCollider")):nullptr;
        if(ownHead){hand(localPlayer,false,ownHead);hand(localPlayer,true,ownHead);}
        if(thirdCam)renderView(head,0,false);
    }
}
static bool pressed(const void* info){
    // B remains suppressed until release when closing menu mode.
    bool down=(snapshot().bits&2)!=0;
    if(menuMode&&down)menuBConsumed=true;
    if(menuMode||menuBConsumed)return false;
    if(active&&nativeMode)return down;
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
        OPTIONAL(string_new,"string_new");OPTIONAL(object_new,"object_new");
        OPTIONAL(field_static_get_value,"field_static_get_value");
        OPTIONAL(class_get_type,"class_get_type");OPTIONAL(type_get_object,"type_get_object");
        OPTIONAL(class_get_methods,"class_get_methods");OPTIONAL(method_get_name,"method_get_name");
        OPTIONAL(method_get_param_count,"method_get_param_count");OPTIONAL(method_get_param,"method_get_param");
        OPTIONAL(type_get_name,"type_get_name");OPTIONAL(free_mem,"free");
        OPTIONAL(array_length,"array_length");OPTIONAL(string_length,"string_length");OPTIONAL(string_chars,"string_chars");
#undef OPTIONAL
        auto domain=api.domain_get();if(!domain){dlclose(lib);std::this_thread::sleep_for(std::chrono::milliseconds(500));continue;}
        auto thread=api.thread_attach(domain);
        playerClass=klass("GorillaLocomotion","Player");sticksClass=klass("","GillaSticks");
        handsClass=klass("","GillaHands");timeClass=klass("UnityEngine","Time");
        lampClass=klass("","GillaHeadlamp");snapClass=klass("","SnapTurn");
        poseClass=klass("","TrackedPose");
        gamepadClass=klass("UnityEngine.InputSystem","Gamepad");
        xrTrackingClass=klass("UnityEngine.XR","InputTracking");
        xrDevicesClass=klass("UnityEngine.XR","InputDevices");
        cameraClass=klass("UnityEngine","Camera");
        gameObjectClass=klass("UnityEngine","GameObject");
        objectClass=klass("UnityEngine","Object");
        physicsClass=klass("UnityEngine","Physics");
        prefsClass=klass("UnityEngine","PlayerPrefs");
        freecamClass=klass("","GillaFreecam");
        killcamClass=klass("","KillCam");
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
        cameraCast=exact(physicsClass,"SphereCast",{"UnityEngine.Vector3","System.Single","UnityEngine.Vector3","System.Single","System.Int32","UnityEngine.QueryTriggerInteraction"});
        if(!cameraCast)LOG("Third person unavailable: exact camera collision API missing");
        if(!playerClass||!timeClass){if(thread)api.thread_detach(thread);dlclose(lib);std::this_thread::sleep_for(std::chrono::milliseconds(500));continue;}
        bool ok=hook(playerClass,"Update",0,updated,&origUpdate);
        if(ok){
            if(!hook(snapClass,"Update",0,snapped,&origSnap))LOG("WARNING: smooth turn may conflict with original SnapTurn");
            if(!hook(poseClass,"Apply",0,posed,&origPose))LOG("WARNING: head tracking may override pitch");
            hook(lampClass,"Pressed",0,pressed,&origPressed);
        }
        if(thread)api.thread_detach(thread);
        LOG("Native controller initialization %s",ok?"complete":"failed");return;
    }
    LOG("IL2CPP initialization timed out; original game untouched");
}
extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* javaVm,void*){
    vm=javaVm;
    LOG("Native Xbox library loaded");int rc=shadowhook_init(SHADOWHOOK_MODE_UNIQUE,false);if(rc==0)std::thread(install).detach();else LOG("ShadowHook initialization error %d",rc);return JNI_VERSION_1_6;
}
