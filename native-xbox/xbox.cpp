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

#define LOG(...) __android_log_print(ANDROID_LOG_INFO,"GillaXbox",__VA_ARGS__)
struct Vec2 { float x=0,y=0; };
struct Vec3 { float x=0,y=0,z=0; Vec3 operator+(Vec3 b)const{return{x+b.x,y+b.y,z+b.z};} Vec3 operator*(float f)const{return{x*f,y*f,z*f};} };
struct Quat { float x=0,y=0,z=0,w=1; };
struct Pad { float x=0,y=0,rx=0,ry=0,lt=0,rt=0; unsigned bits=0,known=0,axes=0,rawSequence=0,rawBit=0; bool present=false; };
static Pad input;
static constexpr unsigned ShareBit=1024, UpBit=2048, DownBit=4096, LeftBit=8192, RightBit=16384;
static constexpr unsigned MenuBits=ShareBit|UpBit|DownBit|LeftBit|RightBit|3;
static constexpr unsigned QueuedBits=MenuBits|4|8|16|32|512;
static unsigned pendingReleased=0;
static unsigned pendingGripSelection=0;
static unsigned pendingMenuEdges=0;
static JavaVM* vm=nullptr;
static jclass bridgeClass=nullptr;
static jmethodID hudMethod=nullptr,inputHudMethod=nullptr;
static bool menuMode=false,menuBConsumed=false;
static float menuScanClock=0;
static int chosenId=0;

static std::mutex lock;
static Pad readFrame(unsigned& edges,unsigned& released,unsigned& selected){std::lock_guard<std::mutex> g(lock);edges=pendingMenuEdges;released=pendingReleased;selected=pendingGripSelection;pendingMenuEdges=pendingReleased=pendingGripSelection=0;return input;}
static bool finite(float f){return std::isfinite(f);}
static float clamp(float x,float lo,float hi){return finite(x)?std::clamp(x,lo,hi):0.f;}
static Pad snapshot(){std::lock_guard<std::mutex> g(lock);return input;}
extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeState(JNIEnv*,jclass,jfloat x,jfloat y,jfloat rx,jfloat ry,jfloat lt,jfloat rt,jint axes,jint bits,jint known,jint sequence,jint rawBit){
    std::lock_guard<std::mutex> g(lock);
    unsigned rising=unsigned(bits)&~input.bits;
    pendingMenuEdges|=rising&QueuedBits;
    pendingReleased|=(input.bits&~unsigned(bits))&QueuedBits;
    if(rising&16)pendingGripSelection=(unsigned(bits)&(64|128))>>6;
    input=Pad{clamp(x,-1,1),clamp(y,-1,1),clamp(rx,-1,1),clamp(ry,-1,1),clamp(lt,0,1),clamp(rt,0,1),unsigned(bits),unsigned(known),unsigned(axes),unsigned(sequence),unsigned(rawBit),bool(axes||known)};
}
extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeClear(JNIEnv*,jclass){
    std::lock_guard<std::mutex> g(lock);input=Pad{};pendingMenuEdges=0;pendingGripSelection=0;pendingReleased=0;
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
static void* xrBoolMethod=nullptr;
static void* xrFloatMethod=nullptr;
static void* xrIdMethod=nullptr;
static void* gameHudClass=nullptr;
static void* handPoserClass=nullptr;
static constexpr const char* BuildLabel="XBOX XR-DIAG 04";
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
static void* climbRay=nullptr;
static void* hitClass=nullptr;
static void* sweepMethod=nullptr;
struct ClimbState {
    bool on=false,gravity=true,mantle=false;
    void* body=nullptr;
    Vec3 normal{},top{},mantleStart{};
    float phase=0,timeout=0;
    Vec2 moving{};
};
static ClimbState climb;
static constexpr float ClimbSpeed=2.f,ClimbRange=1.05f,ClimbGap=.48f;
static void endClimb();
static void* originalPlayerMethod=nullptr;
using Frame=void(*)(void*,const void*);
using Press=bool(*)(const void*);
static Frame origUpdate=nullptr,origSnap=nullptr,origPose=nullptr,origHandsLate=nullptr,origGameHudUpdate=nullptr;
using HandRead=void(*)(void*,float*,float*,float*,const void*);
static HandRead origHandRead=nullptr;
using GripRead=bool(*)(int,bool,const void*);
static GripRead origGripRead=nullptr;
static Press origPressed=nullptr;
static bool active=false,nativeMode=false,manualOff=false,sprint=false,crouch=false;
static bool origTrigger=false,origEnabled=false,colliderSaved=false;
static unsigned closedHands=0;
static void* dynamiteClass=nullptr;
struct CrouchState {
    void* cap=nullptr;
    void* head=nullptr;
    float height=0,drop=0;
    Vec3 center{},baseHead{},lastHead{};
    bool applied=false;
};
static CrouchState duck;
static void restoreCrouch();
static void resetGrip();
static void* localPlayer=nullptr;
static unsigned previous=0;
static float pitch=0,bridgeTime=0;
static bool firstTick=true;
static std::unordered_map<std::string,void*> methods;
static std::mutex methodLock;

static void* klass(const char* ns,const char* name){
    size_t n=0; auto d=api.domain_get(); if(!d)return nullptr;
    auto as=api.domain_get_assemblies(d,&n);
    for(size_t i=0;as&&i<n;++i){auto c=api.class_from_name(api.assembly_get_image(as[i]),ns,name);if(c)return c;}return nullptr;
}
static void* method(void* c,const char* name,int argc){
    if(!c)return nullptr;
    std::lock_guard<std::mutex> guard(methodLock);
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
// Same InputDevices feature names used by original GillaSticks, HandPoser
// and GillaHeadlamp. Sample the device ID once per hand per gameplay frame.
struct XRHand {
    uint64_t id=UINT64_MAX;
    unsigned known=0,down=0;
    float trigger=0,grip=0;
    bool triggerValid=false,gripValid=false;
};
static constexpr const char* xrNames[]={"PrimaryButton","SecondaryButton","Primary2DAxisClick","Secondary2DAxisClick","MenuButton","TriggerButton","GripButton","Primary2DAxisTouch","Secondary2DAxisTouch"};
static XRHand readXR(int node){
    XRHand out;
    if(!xrIdMethod||!api.string_new)return out;
    void* args[]={&node};
    out.id=unbox<uint64_t>(invoke(xrIdMethod,nullptr,args),UINT64_MAX);
    if(out.id==UINT64_MAX)return out;
    if(xrBoolMethod){
        for(unsigned i=0;i<9;i++){
            bool b=false;auto name=api.string_new(xrNames[i]);
            void* a[]={&out.id,name,&b};
            if(unbox<bool>(invoke(xrBoolMethod,nullptr,a))){out.known|=1u<<i;if(b)out.down|=1u<<i;}
        }
    }
    if(xrFloatMethod){
        auto read=[&](const char* name,float& value)->bool{
            auto n=api.string_new(name);void* a[]={&out.id,n,&value};
            bool ok=unbox<bool>(invoke(xrFloatMethod,nullptr,a));value=ok?clamp(value,0,1):0;return ok;
        };
        out.triggerValid=read("Trigger",out.trigger);
        out.gripValid=read("Grip",out.grip);
    }
    return out;
}
// The original HandPoser.ReadInput is observed, not overridden. This also
// captures mouse/keyboard fallback, so the display does not label every
// observed finger motion as XR without proof.
struct FingerSample {float trigger=0,grip=0,thumb=0;bool seen=false;std::chrono::steady_clock::time_point at{};};
static FingerSample fingerSamples[2];
static void observedHandRead(void* self,float* trigger,float* grip,float* thumb,const void* info){
    origHandRead(self,trigger,grip,thumb,info);
    if(!self||field<bool>(self,"remote"))return;
    int node=field<int>(self,"node",-1);if(node!=4&&node!=5)return;
    auto& f=fingerSamples[node==5?1:0];
    f={trigger?clamp(*trigger,0,1):0,grip?clamp(*grip,0,1):0,thumb?clamp(*thumb,0,1):0,true,std::chrono::steady_clock::now()};
}
static bool freshFinger(const FingerSample& f){
    return f.seen&&std::chrono::steady_clock::now()-f.at<std::chrono::seconds(1);
}
static std::string hudTop=BuildLabel,hudBottom="Waiting for input";
static unsigned hudRevision=1;
static void hudNotice(const std::string& top,const std::string& bottom){
    if(hudTop!=top||hudBottom!=bottom){hudTop=top;hudBottom=bottom;++hudRevision;LOG("XR HUD: %s / %s",top.c_str(),bottom.c_str());}
}
// Reuse the game's own VR-visible HUD; no new scene objects, shaders, or
// networked entities. Only submit when its regular notification is idle.
static void observedGameHud(void* self,const void* info){
    origGameHudUpdate(self,info);
    if(!self||!gameHudClass||!api.string_new)return;
    static unsigned shown=0;static void* owner=nullptr;
    static void* show=nullptr;
    static auto last=std::chrono::steady_clock::time_point{};
    if(owner!=self){owner=self;shown=0;}
    auto now=std::chrono::steady_clock::now();
    if(now-last<std::chrono::milliseconds(850))return;
    if(firstTick){
        static unsigned lastFinger=0;
        unsigned f=(freshFinger(fingerSamples[0])&&fingerSamples[0].trigger>.5f?1u:0u)|
          (freshFinger(fingerSamples[1])&&fingerSamples[1].trigger>.5f?2u:0u)|
          (freshFinger(fingerSamples[0])&&fingerSamples[0].grip>.5f?4u:0u)|
          (freshFinger(fingerSamples[1])&&fingerSamples[1].grip>.5f?8u:0u);
        if(f&&f!=lastFinger){char b[80];std::snprintf(b,sizeof(b),"ORIGINAL FINGERS %X / PLAYER WAIT",f);hudNotice(BuildLabel,b);}
        lastFinger=f;
    }
    if(shown==hudRevision)return;
    auto showing=call(self,"get_Showing");
    if(showing&&api.string_length&&api.string_length(showing)>0)return;
    if(!show)show=exact(gameHudClass,"Show",{"System.String","System.String"});
    if(!show)return;
    auto top=api.string_new(hudTop.c_str()),bottom=api.string_new(hudBottom.c_str());
    if(!top||!bottom)return;
    void* a[]={top,bottom};invoke(show,self,a);shown=hudRevision;last=now;
}
static bool padButton(void* pad,const char* name){return get<bool>(call(pad,name),"get_isPressed");}
static float padTrigger(void* pad,const char* name){return clamp(unbox<float>(call(call(pad,name),"ReadValue")),0,1);}
static Vec2 strongest(Vec2 a,Vec2 b){return mag(a)>=mag(b)?a:b;}
// Only explicit semantic control names are assigned Xbox actions. Generic
// numbered buttons/trigger are not guessed, since layouts vary by vendor.
struct JoySample {unsigned bits=0,known=0;Vec2 left{},right{};float lt=0,rt=0;bool genericTrigger=false,available=false;};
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
    if(!joy)return out;out.available=true;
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
    if(lt&&method(api.object_get_class(lt),"get_isPressed",0))out.lt=clamp(unbox<float>(call(lt,"ReadValue")),0,1);
    if(rt&&method(api.object_get_class(rt),"get_isPressed",0))out.rt=clamp(unbox<float>(call(rt,"ReadValue")),0,1);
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
static void stop(void* p){
    endClimb();restoreCrouch();resetGrip();destroyThird();viewArmed=false;resetHands();
    if(!active)return;
    auto body=field<void*>(p,"playerRigidBody");auto cap=field<void*>(p,"bodyCollider");
    if(body&&!get<bool>(body,"get_isKinematic",true)){auto v=get<Vec3>(body,"get_linearVelocity");v.x=v.z=0;set(body,"set_linearVelocity",v);}
    if(cap&&colliderSaved){set(cap,"set_isTrigger",origTrigger);set(cap,"set_enabled",origEnabled);}
    call(p,"InitializeValues");active=false;nativeMode=false;colliderSaved=false;bridgeTime=0;sprint=false;LOG("Original locomotion restored");
}
static bool ground(void* body){
    // Rigidbody.SweepTest(direction, out RaycastHit, maxDistance, QueryTriggerInteraction)
    // Large, aligned storage for the Unity 6 RaycastHit value type (no fixed field offsets).
    alignas(16) unsigned char hit[128]={};Vec3 down{0,-1,0};float distance=.14f;int ignore=1;
    void* a[]={&down,hit,&distance,&ignore};
    return sweepMethod&&unbox<bool>(invoke(sweepMethod,body,a));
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
static void* localHands(){
    if(!handsClass||!api.field_static_get_value)return nullptr;
    void* you=nullptr;
    if(auto f=api.class_get_field_from_name(handsClass,"you"))api.field_static_get_value(f,&you);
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
static void removeHeadDrop(){
    if(!duck.applied||!alive(duck.head))return;
    Vec3 now=get<Vec3>(duck.head,"get_localPosition");
    if(length(now+duck.lastHead*(-1.f))<.001f)set(duck.head,"set_localPosition",duck.baseHead);
    duck.applied=false;
}
static void applyHeadDrop(){
    if(!crouch||!alive(duck.head))return;
    // Restore our own preceding offset only. A fresh tracked position is
    // treated as the new baseline, so successive callbacks cannot accumulate it.
    removeHeadDrop();
    Vec3 now=get<Vec3>(duck.head,"get_localPosition"),delta{0,-duck.drop,0};
    auto parent=call(duck.head,"get_parent");
    if(alive(parent)){
        void* a[]={&delta};
        auto converted=call(parent,"InverseTransformVector",1,a);
        if(converted)delta=unbox<Vec3>(converted,delta);
    }
    duck.baseHead=now;duck.lastHead=now+delta;
    set(duck.head,"set_localPosition",duck.lastHead);duck.applied=true;
}
static void restoreCrouch(){
    removeHeadDrop();
    if(alive(duck.cap)&&duck.height>0){
        set(duck.cap,"set_center",duck.center);set(duck.cap,"set_height",duck.height);
    }
    duck=CrouchState{};crouch=false;
}
static bool canStand(void* p){
    if(!crouch||!alive(duck.cap)||!alive(duck.head))return true;
    if(!cameraCast)return false;
    int mask=field<int>(p,"locomotionEnabledLayers",0)&~0x1F34,ignore=1;
    if(!mask)return false;
    Vec3 up{0,1,0},origin=get<Vec3>(duck.head,"get_position");
    auto hc=field<void*>(p,"headCollider");
    float radius=clamp(get<float>(hc,"get_radius",.13f),.06f,.35f);
    float distance=duck.drop+.04f;
    void* a[]={&origin,&radius,&up,&distance,&mask,&ignore};
    if(unbox<bool>(invoke(cameraCast,nullptr,a),true))return false;
    auto tr=transform(duck.cap);
    if(!tr)return false;
    Vec3 center=get<Vec3>(duck.cap,"get_center");
    void* ca[]={&center};
    auto world=call(tr,"TransformPoint",1,ca);
    if(!world)return false;
    center=unbox<Vec3>(world);
    Vec3 scale=get<Vec3>(tr,"get_lossyScale",{1,1,1});
    float sy=std::max(.01f,std::abs(scale.y));
    float rr=clamp(get<float>(duck.cap,"get_radius",.25f)*std::max(std::abs(scale.x),std::abs(scale.z)),.06f,1.f);
    float currentHeight=get<float>(duck.cap,"get_height")*sy;
    origin=center+up*std::max(0.f,currentHeight*.5f-rr);
    distance=std::max(0.f,duck.height*sy-currentHeight)+.025f;
    void* bodyArgs[]={&origin,&rr,&up,&distance,&mask,&ignore};
    return !unbox<bool>(invoke(cameraCast,nullptr,bodyArgs),true);
}
static bool setCrouch(void* p,void* cap,void* head,bool wanted){
    if(wanted==crouch)return true;
    if(!wanted){
        if(!canStand(p)){LOG("Stand refused: overhead obstruction");return false;}
        restoreCrouch();return true;
    }
    if(!alive(cap)||!alive(head)||get<int>(cap,"get_direction",-1)!=1||!cameraCast)return false;
    float h=get<float>(cap,"get_height"),r=get<float>(cap,"get_radius");
    Vec3 scale=get<Vec3>(transform(cap),"get_lossyScale",{1,1,1});
    float sy=std::max(.01f,std::abs(scale.y));
    if(h<=0||r<=0)return false;
    float reduction=std::min(.42f/sy,std::max(0.f,h-2*r-.025f));
    if(reduction<.03f)return false;
    duck.cap=cap;duck.head=head;duck.height=h;duck.center=get<Vec3>(cap,"get_center");
    duck.drop=reduction*sy;crouch=true;sprint=false;
    Vec3 center=duck.center;center.y-=reduction*.5f;
    set(cap,"set_height",h-reduction);set(cap,"set_center",center);
    applyHeadDrop();LOG("Crouch enabled, drop=%f",duck.drop);return true;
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
static void endClimb(){
    if(climb.on&&alive(climb.body)){
        set(climb.body,"set_useGravity",climb.gravity);
        if(!get<bool>(climb.body,"get_isKinematic",true))set(climb.body,"set_linearVelocity",Vec3{});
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
                if(stick.y<-.1f&&ground(body)){endClimb();return false;}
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
static void updated(void* p,const void* info){
    if(firstTick){firstTick=false;LOG("Player.Update reached on Unity thread");}
    if(!p){origUpdate(p,info);return;}
    if(p!=localPlayer){endClimb();restoreCrouch();resetGrip();closeMenu();destroyThird();resetHands();viewArmed=false;localPlayer=p;active=false;nativeMode=false;colliderSaved=false;manualOff=false;previous=0;bridgeTime=0;sprint=crouch=false;}
    unsigned gripSelection=0,menuEdges=0,released=0;
    Pad in=readFrame(menuEdges,released,gripSelection);
    const unsigned queuedNative=menuEdges;
    unsigned nativeBits=in.bits,unityBits=0,xrBits=0;
    auto joy=readJoystick();unsigned joystickBits=joy.bits;
    // Native bridge first, with Unity Gamepad and XR stick clicks as fallback.
    void* gp=unityPad();
    if(padL3(gp))unityBits|=64;
    if(padButton(gp,"get_rightStickButton"))unityBits|=128;
    if(padButton(gp,"get_rightShoulder"))unityBits|=32;
    if(padButton(gp,"get_leftShoulder"))unityBits|=16;
    if(!(in.axes&4))in.lt=gp?padTrigger(gp,"get_leftTrigger"):joy.lt;
    if(!(in.axes&8))in.rt=gp?padTrigger(gp,"get_rightTrigger"):joy.rt;
    if(get<bool>(call(gp,"get_selectButton"),"get_isPressed"))unityBits|=512;
    if(get<bool>(call(gp,"get_startButton"),"get_isPressed"))unityBits|=256;
    auto dpad=call(gp,"get_dpad");
    if(get<bool>(call(dpad,"get_up"),"get_isPressed"))unityBits|=UpBit;
    if(get<bool>(call(dpad,"get_down"),"get_isPressed"))unityBits|=DownBit;
    if(get<bool>(call(dpad,"get_left"),"get_isPressed"))unityBits|=LeftBit;
    if(get<bool>(call(dpad,"get_right"),"get_isPressed"))unityBits|=RightBit;
    if(get<bool>(call(gp,"get_buttonSouth"),"get_isPressed"))unityBits|=1;
    if(get<bool>(call(gp,"get_buttonEast"),"get_isPressed"))unityBits|=2;
    if(padButton(gp,"get_buttonNorth"))unityBits|=8;
    if(padButton(gp,"get_buttonWest"))unityBits|=4;
    // Sample original XR independently even if Gamepad.current exists.
    auto xl=readXR(4),xrHand=readXR(5);
    if(xl.down&4)xrBits|=64;
    if(xrHand.down&4)xrBits|=128;
    if(xrHand.down&1)xrBits|=1;
    if(xrHand.down&2)xrBits|=2;
    if(xl.down&1)xrBits|=4;
    if(xl.down&2)xrBits|=8;
    if(xl.down&16)xrBits|=256;
    // Use distinct analog XR trigger only for reach, never infer RB/LB
    // from that same trigger or from finger motion.
    if(!(in.axes&4)&&in.lt<=.001f&&xl.triggerValid)in.lt=xl.trigger;
    if(!(in.axes&8)&&in.rt<=.001f&&xrHand.triggerValid)in.rt=xrHand.trigger;
    joystickBits&=~in.known;
    // A Gamepad is authoritative when present; Joystick contributes only
    // when no Gamepad is exposed, with XR used for unknown controls.
    if(gp)joystickBits=0;
    else xrBits&=~joy.known;
    // Explicit Android observations still win; XR supplements a silent
    // Unity Gamepad for known VR controls. No shoulder/trigger guessing.
    in.bits=nativeBits|((unityBits|joystickBits|xrBits)&~in.known);
    unsigned actionEdges=menuEdges|(in.bits&~previous);
    menuEdges=actionEdges&MenuBits;
    if(!in.present&&!gp&&!joy.available&&xl.id==UINT64_MAX&&xrHand.id==UINT64_MAX)closeMenu();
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
    bool chord=(in.bits&768)==768,wasChord=(previous&768)==768;
    if(chord&&!wasChord){closeMenu();viewArmed=false;manualOff=!manualOff;if(manualOff)stop(p);}
    if(in.bits&256)viewArmed=false;
    if(!in.present&&nativeMode)stop(p);
    float dt=clamp(unbox<float>(invoke(method(timeClass,"get_deltaTime",0),nullptr),.016f),0,.05f);
    Vec2 left=(in.axes&1)?Vec2{in.x,in.y}:strongest(xr(4),gp?padStick(gp,"get_leftStick"):joy.left);
    Vec2 look=(in.axes&2)?Vec2{in.rx,in.ry}:strongest(xr(5),gp?padStick(gp,"get_rightStick"):joy.right);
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
    if(debugEdges&32768)result(32768,"LEFT REACH input > 50%");
    if(debugEdges&65536)result(65536,"RIGHT REACH input > 50%");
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
        if(!debugEdges&&std::chrono::duration<float>(now-reportAt).count()<.25f)return;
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
        line+="\n";line+=tail;
        char raw[320];
        std::snprintf(raw,sizeof(raw),"\n%s\nXR L %03X/%03X T%.2f G%.2f R %03X/%03X T%.2f G%.2f\nOriginal fingers L %s %.2f/%.2f R %s %.2f/%.2f",
            BuildLabel,xl.down,xl.known,xl.trigger,xl.grip,xrHand.down,xrHand.known,xrHand.trigger,xrHand.grip,
            freshFinger(fingerSamples[0])?"OK":"--",fingerSamples[0].trigger,fingerSamples[0].grip,
            freshFinger(fingerSamples[1])?"OK":"--",fingerSamples[1].trigger,fingerSamples[1].grip);
        line+=raw;diagnostic(debug.seq,line.c_str());
        // Log and publish only meaningful changes, not all stick frames.
        static unsigned lastRawXR=~0u,lastFingers=~0u;
        unsigned rawXR=xl.down|(xrHand.down<<9);
        unsigned fingersMask=(freshFinger(fingerSamples[0])&&fingerSamples[0].trigger>.5f?1u:0u)|
          (freshFinger(fingerSamples[1])&&fingerSamples[1].trigger>.5f?2u:0u)|
          (freshFinger(fingerSamples[0])&&fingerSamples[0].grip>.5f?4u:0u)|
          (freshFinger(fingerSamples[1])&&fingerSamples[1].grip>.5f?8u:0u);
        if(rawXR!=lastRawXR||fingersMask!=lastFingers||debugEdges){
            lastRawXR=rawXR;lastFingers=fingersMask;
            if(debugEdges){
                std::string names;for(unsigned i=0;i<17;i++)if(debugEdges&(1u<<i)){if(!names.empty())names+="+";names+=labels[i];}
                char bottom[96];std::snprintf(bottom,sizeof(bottom),"%s XR %03X/%03X F %X",names.c_str(),xl.down,xrHand.down,fingersMask);
                hudNotice(BuildLabel,bottom);
            }else if(rawXR||fingersMask){
                char bottom[96];std::snprintf(bottom,sizeof(bottom),"XR L%03X R%03X F%X",xl.down,xrHand.down,fingersMask);
                hudNotice(BuildLabel,bottom);
            }
        }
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
    auto body=field<void*>(p,"playerRigidBody");auto cap=field<void*>(p,"bodyCollider");
    auto head=transform(field<void*>(p,"headCollider"));
    if(menuMode){
        endClimb();
        menuScanClock+=dt;
        if(menuEdges||menuScanClock>=.10f){menuScanClock=0;menuFrame(head,menuEdges);
            if(menuEdges&1)result(1,"MENU confirm requested");
            if(menuEdges&2)result(2,"MENU cancel requested");
            for(unsigned bit:{UpBit,DownBit,LeftBit,RightBit})if(menuEdges&bit)result(bit,"MENU navigation requested");
        }
    }
    if(field<bool>(p,"disableMovement")||!body||!cap||!head||get<bool>(body,"get_isKinematic",true)){
        for(unsigned bit:{1u,2u,4u,8u,16u,32u,64u,128u,512u})if(debugEdges&bit)result(bit,"BLOCKED / PLAYER NOT READY");
        stop(p);previous=in.bits;origUpdate(p,info);return;
    }
    if(!active&&!manualOff&&(in.present||bridgeTime>.35f||(in.bits&(64|128|32|8))||(actionEdges&(2|4|8|16))||(in.bits&512))){
        if(!method(api.object_get_class(body),"set_linearVelocity",1)||!method(api.object_get_class(head),"get_forward",0)){origUpdate(p,info);return;}
        origEnabled=get<bool>(cap,"get_enabled");origTrigger=get<bool>(cap,"get_isTrigger");
        colliderSaved=true;set(cap,"set_enabled",true);set(cap,"set_isTrigger",false);
        pitch=get<Vec3>(head,"get_localEulerAngles").x;if(pitch>180)pitch-=360;
        active=true;nativeMode=in.present;sprint=crouch=false;
        LOG("Xbox mode: %s",nativeMode?"Android native input":"XR left stick");
    }
    if(!active||chord){for(unsigned bit:{1u,2u,4u,8u,16u,32u,64u,128u,512u})if(debugEdges&bit)result(bit,"BLOCKED / XBOX MODE OFF");previous=in.bits;origUpdate(p,info);return;}
    if(in.present)nativeMode=true;
    // Toggle on release of a standalone View press so Menu+View never toggles perspective.
    loadView();
    if((actionEdges&512)&&!(in.bits&256)){viewArmed=true;result(512,"WAITING FOR RELEASE");}
    if(!(in.bits&512)&&((previous|released)&512)){
        if(viewArmed&&!(in.bits&256)){thirdWanted=!thirdWanted;saveView();result(512,thirdWanted?"THIRD PERSON requested":"FIRST PERSON requested");LOG("View: %s",thirdWanted?"third person":"first person");}
        viewArmed=false;
    }
    // L3/R3 are held modifiers. Each stick controls its own hand while
    // pressed, then resumes movement/camera immediately when released.
    static bool sprintMoved=false;static float neutralTime=0;
    left=dead(left);look=dead(look);
    bool leftAim=(in.bits&64)!=0,rightAim=(in.bits&128)!=0;
    if(debugEdges&64)result(64,leftAim?"LEFT HAND AIM active":"LEFT HAND press released");
    if(debugEdges&128)result(128,rightAim?"RIGHT HAND AIM active":"RIGHT HAND press released");
    if(!suppressActions){
        if(actionEdges&2){
            if(climb.on)result(2,"BLOCKED / CLIMBING");
            else if(setCrouch(p,cap,head,!crouch))result(2,crouch?"CROUCH state ON":"CROUCH state OFF");
            else result(2,"CROUCH / STAND refused");
        }
        if(actionEdges&4){bool ok=toggleLamp();result(4,ok?"LAMP state changed":"LAMP refused / unavailable");}
        if((actionEdges&16)&&!climb.on){
            unsigned selected=gripSelection?gripSelection:((in.bits&(64|128))>>6);
            toggleGrip(selected);result(16,selected==0?"SELECT L3 OR R3":!localHands()?"GRIP state set / hands unavailable":selected==3?"BOTH grip state set":selected==1?"LEFT grip state set":"RIGHT grip state set");
        }else if(actionEdges&16)result(16,"BLOCKED / CLIMBING");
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
    aims[0].reach=clamp(in.lt,0,1);aims[1].reach=clamp(in.rt,0,1);
    // RB arms sprint; returning the movement stick to neutral after
    // actually moving disarms it. RB is no longer a grip button.
    if((actionEdges&32)&&!suppressActions){if(!climb.on&&(!crouch||setCrouch(p,cap,head,false))){sprint=true;sprintMoved=false;neutralTime=0;result(32,"SPRINT armed");}else result(32,"SPRINT refused");}
    if(sprint){
        if(mag(walking)>.001f){sprintMoved=true;neutralTime=0;}
        else if(sprintMoved&&mag(left)<.001f){neutralTime+=dt;if(neutralTime>=.12f){sprint=false;sprintMoved=false;neutralTime=0;}}
    }else{sprintMoved=false;neutralTime=0;}
    if(std::abs(camera.x)>.001f){
        float turn=camera.x*YawRate*dt;
        void* a[]={&turn};call(p,"Turn",1,a);
    }
    pitch=clamp(pitch-camera.y*PitchRate*dt,-PitchLimit,PitchLimit);
    applyPitch(head);
    Vec3 f=get<Vec3>(head,"get_forward");f.y=0;float len=std::sqrt(f.x*f.x+f.z*f.z);
    if(len>.001f)f=f*(1/len);else f={0,0,1};Vec3 side{f.z,0,-f.x};
    auto v=get<Vec3>(body,"get_linearVelocity");
    float speed=crouch?2.2f:sprint?7.5f:4.5f;
    bool jumped=false;
    if(!suppressActions&&!menuMode&&(actionEdges&8)){
        if(climb.on){endClimb();result(8,"CLIMB released");}
        else if((!crouch||setCrouch(p,cap,head,false))&&beginClimb(p,body,head,f))result(8,"CLIMB attached");
        else{result(8,"CLIMB refused / wall or API");LOG("Climb refused: no eligible nearby wall or physics API");}
    }
    if(climb.on&&!suppressActions&&(actionEdges&1)){
        Vec3 away=climb.normal;endClimb();v=away*3.2f+Vec3{0,4.5f,0};jumped=true;result(1,"WALL JUMP requested");
    }
    if(climb.on){
        // Keep both hands on the wall; manual hand offsets are retained for
        // resuming ordinary gameplay. L3 means no left-stick climb movement.
        if(!climb.mantle)climb.timeout+=dt;
        Vec3 climbingVelocity{};
        if(climbVelocity(p,body,cap,head,walking,dt,climbingVelocity)){
            set(body,"set_linearVelocity",climbingVelocity);
            hand(p,false,head);hand(p,true,head);
            put(p,"wasLeftHandTouching",false);put(p,"wasRightHandTouching",false);
            renderView(head,dt,true);previous=in.bits;return;
        }
        v=get<Vec3>(body,"get_linearVelocity");
    }
    Vec3 wish=(f*walking.y+side*walking.x)*speed;
    float step=1.f-std::exp(-dt*(sprint?12.f:22.f));
    if(!jumped){v.x+=(wish.x-v.x)*step;v.z+=(wish.z-v.z)*step;}
    if(!jumped&&!suppressActions&&!menuMode&&(actionEdges&1)){
        if(!sweepMethod)result(1,"JUMP refused / physics API");
        else if(!ground(body))result(1,"JUMP refused / not grounded");
        else if(crouch&&!setCrouch(p,cap,head,false))result(1,"JUMP refused / overhead");
        else{v.y=6.26f;result(1,"JUMP velocity requested");}
    }
    set(body,"set_linearVelocity",v);
    hand(p,false,head);hand(p,true,head);
    // The latched grips were applied before locomotion, including climbing frames.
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
        if(thirdCam&&localHead&&head==localHead)renderView(head,0,false);
    }
}
static bool pressed(const void* info){
    // Active Xbox input toggles the lamp once from X via the original Set().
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
        xrIdMethod=exact(xrTrackingClass,"GetDeviceIdAtXRNode",{"UnityEngine.XR.XRNode"});
        xrBoolMethod=exact(xrDevicesClass,"TryGetFeatureValue_bool",{"System.UInt64","System.String","System.Boolean&"});
        xrFloatMethod=exact(xrDevicesClass,"TryGetFeatureValue_float",{"System.UInt64","System.String","System.Single&"});
        // GetDeviceIdAtXRNode may use the same enum with a generated internal
        // declaration; fall back to the previously used single-argument API.
        if(!xrIdMethod)xrIdMethod=method(xrTrackingClass,"GetDeviceIdAtXRNode",1);
        LOG("XR APIs id=%d bool=%d float=%d",xrIdMethod!=nullptr,xrBoolMethod!=nullptr,xrFloatMethod!=nullptr);
        gameHudClass=klass("","GillaHud");handPoserClass=klass("","HandPoser");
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
        hitClass=klass("UnityEngine","RaycastHit");
        climbRay=exact(physicsClass,"Raycast",{"UnityEngine.Vector3","UnityEngine.Vector3","UnityEngine.RaycastHit&","System.Single","System.Int32","UnityEngine.QueryTriggerInteraction"});
        sweepMethod=exact(klass("UnityEngine","Rigidbody"),"SweepTest",{"UnityEngine.Vector3","UnityEngine.RaycastHit&","System.Single","UnityEngine.QueryTriggerInteraction"});
        if(!climbRay||!sweepMethod||!hitClass||!api.value_box)LOG("Climb unavailable: exact physics API missing");
        cameraCast=exact(physicsClass,"SphereCast",{"UnityEngine.Vector3","System.Single","UnityEngine.Vector3","System.Single","System.Int32","UnityEngine.QueryTriggerInteraction"});
        if(!cameraCast)LOG("Third person unavailable: exact camera collision API missing");
        if(!playerClass||!timeClass){if(thread)api.thread_detach(thread);dlclose(lib);std::this_thread::sleep_for(std::chrono::milliseconds(500));continue;}
        // Install observation independently of locomotion; the version
        // banner may still appear if the movement hook does not install.
        if(!hook(gameHudClass,"Update",0,observedGameHud,&origGameHudUpdate))LOG("Original VR HUD unavailable");
        if(!hook(handPoserClass,"ReadInput",3,observedHandRead,&origHandRead))LOG("Original finger input observation unavailable");
        bool ok=hook(playerClass,"Update",0,updated,&origUpdate);
        if(ok){
            if(!hook(snapClass,"Update",0,snapped,&origSnap))LOG("WARNING: smooth turn may conflict with original SnapTurn");
            if(!hook(poseClass,"Apply",0,posed,&origPose))LOG("WARNING: head tracking may override pitch");
            hook(lampClass,"Pressed",0,pressed,&origPressed);
            if(!hook(handsClass,"Grip",2,controllerGrip,&origGripRead))LOG("WARNING: original XR grip may still affect Xbox grip");
            if(!hook(handsClass,"LateUpdate",0,handsLate,&origHandsLate))LOG("WARNING: empty hand finger animation may be unavailable");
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
