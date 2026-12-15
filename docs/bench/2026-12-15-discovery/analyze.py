import sys,json,collections,pathlib
path=pathlib.Path(sys.argv[1] if len(sys.argv)>1 else 'samples.jsonl')
frames=[{},{}]
offsets=collections.Counter()
stable=matched=run=peak=0
segments=collections.defaultdict(collections.Counter)
for count,line in enumerate(path.open(),1):
    t,a,b,c=json.loads(line)
    for board,(frame,rgb) in ((0,a),(1,b),(0,c)):
        assert len(bytes.fromhex(rgb))==18 and frames[board].setdefault(frame,rgb)==rgb
    if a!=c: continue
    diff=b[0]-a[0]
    stable+=1
    offsets[diff]+=1
    segments[int(t//5)][diff]+=1
    if a[1]==b[1]:
        matched+=1
        run=0
    else:
        run+=1
        peak=max(peak,run)
common=frames[0].keys() & frames[1].keys()
equal=sum(frames[0][n]==frames[1][n] for n in common)
print('elapsed',t,'rows',count,'stable',stable,'matched',matched,'rate',matched/stable,'peak',peak)
print('sameID',equal,len(common),'central minus VCP',offsets)
for i,values in segments.items():print(i*5,values)
