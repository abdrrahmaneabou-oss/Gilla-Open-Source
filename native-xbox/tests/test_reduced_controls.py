#!/usr/bin/env python3
"""Compile and execute exact stage 1 math and input-buffer code on the host."""
from pathlib import Path
import subprocess
import tempfile

source = (Path(__file__).resolve().parents[1] / "xbox.cpp").read_text()
def definition(signature):
    start = source.index(signature)
    end = source.index("{", start)
    depth = 1
    i = end + 1
    while depth:
        depth += (source[i] == "{") - (source[i] == "}")
        i += 1
    return source[start:i] + (";" if signature.startswith("struct ") else "")

parts = ["#include <algorithm>\n#include <cmath>\n#include <cassert>\n#include <cstdio>\n#include <mutex>",
         *[definition(s) for s in ["struct V2 ", "struct V3 ", "static bool valid(",
             "static float bounded(", "static V2 stick(", "static V3 moveToward(",
             "static float signedAngle(", "struct Input "]],
         "using JNIEnv=void; using jclass=void*; using jfloat=float; using jboolean=bool;\n#define JNIEXPORT\n#define JNICALL\nstatic std::mutex inputLock; static Input input;",
         *[definition(s) for s in ["static Input takeInput(",
             'extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeState(',
             'extern "C" JNIEXPORT void JNICALL Java_com_gillaredux_xbox_PadBridge_nativeClear(']]]
parts.append(r"""
static bool near(float a,float b){return std::abs(a-b)<.00001f;}
static void send(float x,float y,float rx,float ry,bool b){
    Java_com_gillaredux_xbox_PadBridge_nativeState(nullptr,nullptr,x,y,rx,ry,b);
}
int main(){
    unsigned count=0;
    for(int x=-100;x<=100;x++)for(int y=-100;y<=100;y++){
        auto v=stick(x/100.f,y/100.f);
        assert(std::isfinite(v.x)&&std::isfinite(v.y));
        assert(std::hypot(v.x,v.y)<=1.00001f);
        if(std::hypot(x/100.f,y/100.f)<=.16f)assert(v.x==0&&v.y==0);
        ++count;
    }
    assert(near(stick(1,0).x,1));assert(near(stick(0,-1).y,-1));
    auto v=moveToward({0,7,0},{9,0,0},1);
    assert(near(v.x,1)&&near(v.y,7)&&near(v.z,0));
    v=moveToward({8.8f,-3,0},{9,0,0},1);
    assert(near(v.x,9)&&near(v.y,-3));
    assert(near(signedAngle(370),10)&&near(signedAngle(350),-10));
    send(1,0,0,1,false);
    auto sample=takeInput();assert(sample.connected&&near(sample.move.x,1)&&near(sample.look.y,1)&&!sample.jump);
    send(1,0,0,1,true);send(1,0,0,1,false);
    assert(takeInput().jump);assert(!takeInput().jump);
    send(1,0,0,1,true);assert(takeInput().jump);
    send(0,0,0,0,true);assert(!takeInput().jump);
    Java_com_gillaredux_xbox_PadBridge_nativeClear(nullptr,nullptr);
    sample=takeInput();assert(!sample.connected&&!sample.jump&&!sample.held&&sample.move.x==0&&sample.look.y==0);
    printf("Stage 1: %u stick combinations, movement, angles, jump edge and clear passed\n",count);
}
""")
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"test.cpp"; exe=Path(d)/"test"
    src.write_text("\n".join(parts))
    subprocess.run(["c++","-std=c++17","-pthread","-O2",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
