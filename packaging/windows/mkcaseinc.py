import os,re,sys
out=sys.argv[1]; dirs=sys.argv[2:]
index={}
for d in dirs:
    for root,_,files in os.walk(d):
        for f in files:
            rel=os.path.relpath(os.path.join(root,f),d)
            index.setdefault(rel.lower(),os.path.join(root,f))
inc=re.compile(r'#\s*include\s*[<"]([^>"]+)[>"]')
need=set()
for top in ['src','tools','tests','third-party/libdisplaydevice','third-party/libvirtualdisplay','third-party/ViGEmClient','third-party/tray','third-party/libvirtualgamepad','third-party/nvapi','third-party/nvapi-open-source-sdk']:
    for root,_,files in os.walk(top):
        for f in files:
            if f.endswith(('.c','.cpp','.h','.hpp','.cc')):
                need.update(inc.findall(open(os.path.join(root,f),errors='ignore').read()))
n=0
for h in need:
    if any(os.path.exists(os.path.join(d,h)) for d in dirs): continue
    tgt=index.get(h.lower())
    if not tgt: continue
    link=os.path.join(out,h)
    os.makedirs(os.path.dirname(link),exist_ok=True)
    if os.path.lexists(link): os.remove(link)
    os.symlink(tgt,link); n+=1
print(out,'links',n)
