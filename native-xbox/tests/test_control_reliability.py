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
methods=method("static float triggerValue(")+ "\n"+method("static int chooseAxisOwner(")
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
    check(triggerValue(0,true,true)==0);
    check(triggerValue(.7f,true,true)==.7f);
    check(triggerValue(0,false,true)==1);
    check(triggerValue(0,false,false)==0);
    int owner=7;
    for(int i=0;i<100000;i++){
        owner=chooseAxisOwner(owner,8,true,1,0);
        check(owner==7);
    }
    System.out.println("12 assertions and 100000 competing-neutral samples passed");
}
}"""
with tempfile.TemporaryDirectory() as d:
    path=Path(d)/"Test.java"; path.write_text(source)
    subprocess.run(["javac",str(path)],check=True)
    subprocess.run(["java","-cp",d,"Test"],check=True)
