#!/usr/bin/env python3
"""Compile the exact pure Java helpers extracted from the actual bridge."""
from pathlib import Path
import subprocess, tempfile
root = Path(__file__).resolve().parents[1]
java = (root / "java/com/gillaredux/xbox/PadBridge.java").read_text()
# Explicit declarations avoid accidentally extracting a similarly named method.
def method(signature):
    start=java.index(signature)
    end=java.index("{",start); depth=1; pos=end+1
    while depth:
        depth+=(java[pos]=="{")-(java[pos]=="}"); pos+=1
    return java[start:pos]
methods=method("static boolean fractionalTrigger(")+ "\n"+method("static float selectTriggerAxis(")+"\n"+method("static boolean acceptTriggerSource(")+"\n"+method("static int chooseAxisOwner(")
source="public class Test {\n"+methods+"""
static void check(boolean condition){if(!condition)throw new AssertionError();}
public static void main(String[] args){
    check(chooseAxisOwner(-1,7,true,0,0)==7);
    check(chooseAxisOwner(7,7,true,1,0)==7);
    check(chooseAxisOwner(7,8,true,1,0)==7);
    check(chooseAxisOwner(7,8,true,1,1)==7);
    check(chooseAxisOwner(7,8,true,0,1)==8);
    check(chooseAxisOwner(7,8,true,0,0)==7);
    check(chooseAxisOwner(7,7,false,1,0)==-1);
    check(chooseAxisOwner(7,8,false,1,0)==7);
    check(selectTriggerAxis(.25f,1f,1)==.25f);
    check(selectTriggerAxis(1f,.25f,2)==.25f);
    check(selectTriggerAxis(0f,1f,1)==0f);
    check(selectTriggerAxis(1f,0f,2)==0f);
    check(selectTriggerAxis(-1f,.4f,2)==.4f);
    check(selectTriggerAxis(-1f,-1f,0)==-1f);
    for(int i=0;i<=1000;i++){
        float v=i/1000f;
        check(selectTriggerAxis(v,1f,1)==v);
        check(selectTriggerAxis(1f,v,2)==v);
    }
    check(fractionalTrigger(.25f)&&!fractionalTrigger(0)&&!fractionalTrigger(1));
    check(acceptTriggerSource(7,0x1000010,0,7,0x1000010));
    check(!acceptTriggerSource(7,0x1000010,0,8,0x1000010));
    check(!acceptTriggerSource(7,0x1000010,0,7,0x401));
    check(!acceptTriggerSource(7,0x1000010,-1,7,0x1000010));
    int owner=7;
    for(int i=0;i<100000;i++){
        owner=chooseAxisOwner(owner,8,true,1,0);
        check(owner==7);
    }
    System.out.println("Trigger sweep assertions and 100000 competing-neutral samples passed");
}
}"""
with tempfile.TemporaryDirectory() as d:
    path=Path(d)/"Test.java"; path.write_text(source)
    subprocess.run(["javac",str(path)],check=True)
    subprocess.run(["java","-cp",d,"Test"],check=True)
