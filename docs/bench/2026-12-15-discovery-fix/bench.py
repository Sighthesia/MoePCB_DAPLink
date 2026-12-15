#!/usr/bin/env python3
import hashlib, os, select, struct, subprocess, time, sys, json
from pathlib import Path
from contextlib import ExitStack
root=Path(__file__).resolve().parent
ports={'3-2.2','3-2.3'}
clock=time.monotonic
def check(ok,msg):
    if not ok: raise RuntimeError(msg)
def field(d,key):
    try: return (d/key).read_text().strip()
    except FileNotFoundError: return ''
def devices(vid,pid):
    return {d.name:d for d in Path('/sys/bus/usb/devices').glob('*') if field(d,'idVendor')==vid and field(d,'idProduct')==pid}
def boot(): return devices('4348','55e0')
def runtime(): return devices('1a86','8019')
def wait_for(fn):
    end=clock()+15
    while clock()<end:
        value=fn()
        if value: return value
        time.sleep(.2)
    raise TimeoutError('USB enumeration timeout; do not repeat flash blindly')
def node(port):
    for h in Path('/sys/class/hidraw').glob('hidraw*'):
        n=Path('/dev')/h.name
        if port in h.resolve().parts and n.exists(): return n
def exchange(fd,data):
    check(os.write(fd,(b'\0'+data).ljust(65,b'\0'))==65,'short write')
    check(select.select([fd],[],[],1)[0],'HID timeout')
    r=os.read(fd,64)
    check(r and r[0]==data[0],'unexpected HID reply')
    return r[1:]
def read(fd,sub): return exchange(fd,bytes([128,sub]))
def version(fd):
    r=exchange(fd,b'\0\4')
    v=r[1:1+r[0]].rstrip(b'\0')
    print('firmware:',v)
    check(v==b'62ec421','wrong firmware')
def flash():
    bins=[('nearby','8e7c186fa248880e74e47f16d9d7914d7488989746cdb4203b8ee1fe0bd49a41')]*2
    for role,sha in bins:
        path=root/'nearby.bin'
        check(hashlib.sha256(path.read_bytes()).hexdigest()==sha,'bad image')
    check(set(boot())==ports and not runtime(),'expected both bootloaders on 3-2.1 and 3-2.4')
    for idx,(role,_) in enumerate(bins):
        old=set(boot())
        check(len(old)==2-idx and old|set(runtime())==ports,'unexpected USB inventory')
        for d in boot().values():
            dev=Path('/dev/bus/usb/%03d/%03d'%(int(field(d,'busnum')),int(field(d,'devnum'))))
            check(os.access(dev,os.R_OK|os.W_OK),'USB inaccessible: '+str(dev))
        print('flash',role,flush=True)
        subprocess.run(['wchisp','--usb','-d','0','flash',str(root/'nearby.bin')],check=True,timeout=90)
        new=wait_for(lambda:old & set(runtime()))
        check(len(new)==1,'unexpected enumeration')
        port=new.pop()
        print(role,port)
        with wait_for(lambda:node(port)).open('r+b',buffering=0) as f: version(f.fileno())
        wait_for(lambda:set(boot())==old-{port})
def sync(fd):
    r=read(fd,36)
    check(r[0]==102,'not a discovery image')
    return struct.unpack_from('<BBB6s5I',r,1)
def peer(fd):
    r=read(fd,30)
    check(r[0]==94,'peer magic')
    return struct.unpack_from('<15I',r,1)
def pixel(fd):
    r=read(fd,32)
    check(len(r)>=23 and r[18]==98,'pixel magic')
    n=struct.unpack_from('<I',r,19)[0]
    check(n!=0xffffffff,'no synced output')
    return n,r[:18]
def counters(fd): return struct.unpack_from('<III',read(fd,26))
def test():
    boards=runtime()
    check(set(boards)==ports,'expected both runtime boards')
    with ExitStack() as stack:
        names=[]
        ids=set()
        fds=[]
        for port,d in sorted(boards.items()):
            path=wait_for(lambda:node(port))
            fd=stack.enter_context(path.open('r+b',buffering=0)).fileno()
            version(fd)
            r=read(fd,34)
            uid=r[2:8].hex()
            check(r[:2]==b'\x64\x01' and len(uid)==12 and uid not in ids|{'0'*12,'f'*12} and uid==field(d,'serial').lower(),'identity mismatch')
            ids.add(uid)
            names.append(bytes.fromhex(uid))
            print(port,path,uid,'peer',peer(fd),'sync',sync(fd))
            fds.append(fd)
        a,b=fds
        before=list(map(counters,fds))
        start=clock()
        def ready():
            states=list(map(sync,fds))
            return (sorted(st[0] for st in states)==[1,2] and
                    all(st[1] and st[3]==names[1-i] and st[4] and st[5]
                        and peer(fds[i])[:2]==(0,0) for i,st in enumerate(states)))
        while not ready():
            print('waiting',list(map(sync,fds)),flush=True)
            check(clock()-start<30,'discovery timeout')
            time.sleep(.5)
        baseline=list(map(sync,fds))
        time.sleep(1)
        print('active',list(map(sync,fds)),'flash counters',before,flush=True)
        stable=matched=run=peak=0
        offsets=[]
        frames=[{},{}]
        start=clock()
        with (root/'samples.jsonl').open('w') as log:
            while clock()-start<30:
                t=clock()
                x,y,z=pixel(a),pixel(b),pixel(a)
                for i,(n,rgb) in ((0,x),(1,y),(0,z)): frames[i][n]=rgb
                print(json.dumps([t-start,*[(n,rgb.hex()) for n,rgb in (x,y,z)]]),file=log)
                if x==z:
                    stable+=1
                    offsets.append(y[0]-x[0])
                    if x[1]==y[1]:
                        matched+=1
                        run=0
                    else:
                        run+=1
                        peak=max(peak,run)
                time.sleep(max(0,t+.010-clock()))
        common=frames[0].keys() & frames[1].keys()
        equal=sum(frames[0][n]==frames[1][n] for n in common)
        after=list(map(counters,fds))
        delta=max(map(abs,offsets),default=999)
        print('stable',stable,'matched',matched,'rate',matched/max(stable,1),'longest mismatch',peak,'max frame delta',delta,'same-frame',equal,len(common),'flash counters',after)
        print('final peer',list(map(peer,fds)),'sync',list(map(sync,fds)))
        check(ready() and all(sync(f)[4] > st[4] and sync(f)[5] > st[5] for f,st in zip(fds,baseline)), 'discovery stalled')
        check(stable>=300 and matched>=.95*stable and peak<=1 and delta<=1 and before==after and common and equal==len(common),'sync acceptance failed')
        print('30s RGB PASS')
if __name__=='__main__':
    check(not any(field(p,'comm') in ('openocd','pyocd') for p in Path('/proc').glob('[0-9]*')),'stop other probe clients first')
    check(sys.argv[1:] in ([],['--flash']),'usage: bench.py [--flash]')
    if sys.argv[1:]: flash()
    test()
