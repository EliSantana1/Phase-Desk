import sys, os, re, urllib.request, xml.etree.ElementTree as ET, py7zr, io, hashlib
base='https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/qt6_6120/qt6_6120_msvc2022_64/'
out=sys.argv[1]
want=('qtbase','qtdeclarative','qtsvg','qtimageformats','qttranslations','qtshadertools','qttools')
xml=urllib.request.urlopen(base+'Updates.xml').read()
root=ET.fromstring(xml)
n=0
for pkg in root.findall('PackageUpdate'):
    name=pkg.findtext('Name'); arch=pkg.findtext('DownloadableArchives') or ''
    if not name.endswith('.win64_msvc2022_64') or 'debug' in name: continue
    ver=pkg.findtext('Version')
    for a in [x.strip() for x in arch.split(',') if x.strip() and x.strip().split('-')[0] in want]:
        if os.path.exists(os.path.join(out, '.done-' + a)): continue
        url=f'{base}{name}/{ver}{a}'
        data=urllib.request.urlopen(url).read()
        sha=urllib.request.urlopen(url+'.sha1').read().decode().split()[0]
        assert hashlib.sha1(data).hexdigest()==sha, url
        with py7zr.SevenZipFile(io.BytesIO(data)) as z: z.extractall(out)
        open(os.path.join(out, '.done-' + a), 'w').close()
        n+=1; print('ok',name,a)
print('archives',n)
