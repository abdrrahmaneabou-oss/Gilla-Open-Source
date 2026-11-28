#!/usr/bin/env python3
"""Patch the exact observed Unity GameActivity; fail rather than guessing."""
import pathlib,re,sys,zipfile
root=pathlib.Path(sys.argv[1])
p=root/'smali/com/unity3d/player/UnityPlayerGameActivity.smali'
s=p.read_text()
bridge='Lcom/gillaredux/xbox/PadBridge;'
def inject(sig,code):
    global s
    pat=r'(?m)(^\.method [^\n]*'+re.escape(sig)+r'\n[\s\S]*?^\s*\.(?:locals|registers)\s+\d+[^\n]*\n)'
    s,n=re.subn(pat,lambda m:m.group(1)+code+'\n',s,count=1)
    if n!=1:raise RuntimeError('missing '+sig)
inject('onCreate(Landroid/os/Bundle;)V','    invoke-static {p0}, '+bridge+'->init(Landroid/app/Activity;)V')
inject('onPause()V','    invoke-static {}, '+bridge+'->clear()V')
for name,arg in [('dispatchKeyEvent','KeyEvent'),('dispatchGenericMotionEvent','MotionEvent')]:
    sig=name+'(Landroid/view/'+arg+';)Z'
    if re.search(r'(?m)^\.method .*'+re.escape(sig)+r'$',s):raise RuntimeError('unexpected existing '+sig)
    helper='key' if arg=='KeyEvent' else 'motion'
    s+=f"""
.method public {sig}
    .locals 1
    invoke-static {{p1}}, {bridge}->{helper}(Landroid/view/{arg};)Z
    invoke-super {{p0, p1}}, Lcom/google/androidgamesdk/GameActivity;->{sig}
    move-result v0
    return v0
.end method
"""
p.write_text(s)
