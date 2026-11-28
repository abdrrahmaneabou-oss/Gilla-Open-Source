#!/usr/bin/env python3
"""Host-only tests of exact pure C++ input arbitration helpers, no APK build."""
from pathlib import Path
import subprocess, tempfile
s=(Path(__file__).resolve().parents[1]/"xbox.cpp").read_text()
def definition(signature):
    start=s.index(signature)
    end=s.index("{",start);depth=1;i=end+1
    while depth:
        depth+=(s[i]=="{")-(s[i]=="}");i+=1
    return s[start:i]+(";" if signature.startswith("struct ") else "")
parts=["#include <algorithm>\n#include <cmath>\n#include <cassert>\n#include <cstdio>\nstatic constexpr unsigned RemovedBits=4u|8u|128u;\nstatic constexpr float AimOn=.12f,AimOff=.08f;",
       *[definition(x) for x in ["static bool finite(","static float clamp(","static unsigned retainedButtons(","static unsigned mergedActionEdges(","static bool aimLatched(","static unsigned captureGripChannel(","static unsigned locomotionEdges(","struct PressureChannel","static float handReachResponse(")]]
parts.append(r"""
int main(){
    unsigned count=0;
    for(unsigned mask=0;mask<(1u<<17);++mask){
        for(bool buffered:{false,true}){
            auto out=locomotionEdges(mask,buffered);
            assert((out&RemovedBits)==0);
            assert((out&~(RemovedBits|64u))==(mask&~(RemovedBits|64u)));
            assert(bool(out&64u)==(bool(mask&64u)&&!(mask&2u)&&!buffered));
            ++count;
        }
    }
    // Unity sees the down first, then Android reports the same physical down.
    for(unsigned bit:{1u,2u,16u,32u,64u,1024u}){
        assert(mergedActionEdges(0,0,bit,0)==bit);
        assert(mergedActionEdges(bit,0,bit,bit)==0);
        assert(mergedActionEdges(bit,bit,bit,bit)==bit);
        assert(mergedActionEdges(bit,bit,0,0)==bit);
        assert(mergedActionEdges(0,bit,0,bit)==0);
    }
    bool left=false,right=false;
    assert(captureGripChannel(0,false,false,true,left,1)==5);
    assert(captureGripChannel(0,true,false,true,right,2)==10);
    assert(captureGripChannel(0,true,true,true,left,1)==4);
    assert(captureGripChannel(.2f,true,true,false,left,1)==5);
    assert(captureGripChannel(.10f,true,true,false,left,1)==5);
    assert(captureGripChannel(.07f,true,true,false,left,1)==4);
    assert(captureGripChannel(0,false,false,false,right,2)==0);
    PressureChannel p;
    assert(p.update(0,true,false,0,false,true)==1);
    assert(p.update(0,true,false,0,false,false)==0);
    assert(p.update(0,true,false,1,false,false)==1);
    assert(p.update(0,true,false,0,false,false)==0);
    assert(p.update(1,true,false,-1,false,false)==1);
    assert(p.update(0,true,false,-1,false,false)==0);
    assert(p.update(0,false,false,-1,false,true)==1);
    assert(p.update(0,false,false,-1,false,false)==0);
    assert(p.update(.5f,true,true,1,false,true)==.5f);
    for(int i=1000;i>=0;--i){
        float x=i/1000.f;
        assert(p.update(x,true,true,1,false,true)==x);
        assert(handReachResponse(x)>=0&&handReachResponse(x)<=1);
        if(i<1000)assert(handReachResponse(x)<=handReachResponse((i+1)/1000.f));
    }
    assert(handReachResponse(0)==0&&handReachResponse(1)==1);
    printf("%u button/buffer combinations and analog release sweep passed\n",count);
}
""")
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"check.cpp";exe=Path(d)/"check";src.write_text("\n".join(parts))
    subprocess.run(["c++","-std=c++17","-O2",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
