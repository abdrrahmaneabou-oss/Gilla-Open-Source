#!/usr/bin/env python3
import pathlib,sys,zipfile,re
base,rebuilt,extra,lib,shadow,out=map(pathlib.Path,sys.argv[1:])
def sig(name):
    return bool(re.fullmatch(r'META-INF/(MANIFEST\.MF|[^/]+\.(SF|RSA|DSA|EC))',name,re.I))
with zipfile.ZipFile(base) as old,zipfile.ZipFile(rebuilt) as new,zipfile.ZipFile(out,'w',allowZip64=True) as dst:
    assert 'classes2.dex' not in old.namelist()
    for f in old.infolist():
        if sig(f.filename):continue
        if f.filename=='classes.dex':
            dst.writestr(f,new.read(f.filename))
        else:
            with old.open(f) as src,dst.open(f,'w') as target:
                import shutil
                shutil.copyfileobj(src,target,1024*1024)
    dst.write(extra,'classes2.dex',compress_type=zipfile.ZIP_DEFLATED)
    dst.write(lib,'lib/arm64-v8a/libXboxControl.so',compress_type=zipfile.ZIP_STORED)
    for dep in sorted(shadow.glob('libshadowhook*.so')):
        dst.write(dep,'lib/arm64-v8a/'+dep.name,compress_type=zipfile.ZIP_STORED)
with zipfile.ZipFile(base) as old,zipfile.ZipFile(out) as new:
    for f in old.infolist():
        if sig(f.filename) or f.filename=='classes.dex':continue
        g=new.getinfo(f.filename)
        assert (f.CRC,f.file_size)==(g.CRC,g.file_size),f.filename
    assert new.testzip() is None
print('Original assets, manifest and native libraries verified unchanged')
