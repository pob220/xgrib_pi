"""Reproduce an actual catalogue update on an empty, disposable Windows runner."""
import os, sys, time, ctypes, json, hashlib, re, shutil, subprocess, tarfile, traceback
from pathlib import Path
import xml.etree.ElementTree as ET
assert sys.platform == 'win32' and (os.environ.get('CIRCLECI') == 'true' or os.environ.get('GITHUB_ACTIONS') == 'true')
assert not os.environ.get('OCPN_KEEP_PLUGINS')
import win32gui as gui, win32process, win32con as C
from pywinauto.controls.common_controls import ListViewWrapper
from pywinauto.controls.hwndwrapper import HwndWrapper
from pywinauto import handleprops
from pywinauto.keyboard import send_keys
ctypes.windll.kernel32.SetErrorMode(3)
mode=sys.argv[1]
root=Path(__file__).resolve().parent
out=Path('reports').resolve()
out.mkdir()
host=Path('test-host').resolve()
profile=Path(os.environ['PROGRAMDATA'])/'opencpn'
log=profile/'opencpn.log'
cfg=profile/'opencpn.ini'
store=profile/'plugins/install_data'
cache=profile/'plugins/cache/tarballs'
assert not host.exists() and not cfg.exists() and not store.exists()
profile.mkdir(exist_ok=True)
report=dict(mode=mode)
proc=None
def record(k,v):
    report[k]=v
    (out/'evidence.json').write_text(json.dumps(report,indent=2))
    print(k,v,flush=True)
def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def fetch(url,dst,expected):
    subprocess.run(['curl.exe','-fsSL','--retry','3','--max-time','150',url,'-o',str(dst)],check=True)
    assert sha(dst)==expected, (url,sha(dst))
def package(name,expected):
    xml=ET.parse(root/(name+'.xml')).getroot()
    url=xml.findtext('tarball-url').strip()
    arc=Path(url.split('/')[-1]).resolve()
    fetch(url,arc,expected)
    with tarfile.open(arc) as t:
        dll,=[x for x in t if x.name.endswith('/xgrib_pi.dll')]
        checksum=hashlib.sha256(t.extractfile(dll).read()).hexdigest()
        assert t.extractfile('metadata.xml').read()==(root/(name+'.xml')).read_bytes()
    record(name,dict(url=url,archive=expected,dll=checksum))
    return arc,checksum
def catalogue(name):
    doc=ET.fromstring('<plugins><version>0.0.0</version><date>2026-12-29 14:41</date></plugins>')
    doc.append(ET.parse(root/(name+'.xml')).getroot())
    ET.ElementTree(doc).write(profile/'ocpn-plugins.xml',encoding='utf-8',xml_declaration=True)
def cmd(*args):
    r=subprocess.run([host/'opencpn-cmd.exe',*args],cwd=host,capture_output=True,timeout=360)
    print(args,r.returncode,(r.stdout+r.stderr).decode(errors='replace')[-900:])
    r.check_returncode()
def text(h):
    try:return handleprops.text(h).strip().replace('&','')
    except Exception:return ''
def windows(h=None,visible=True):
    a=[]
    def add(w,_):
        if win32process.GetWindowThreadProcessId(w)[1]==proc.pid and (not visible or gui.IsWindowVisible(w)): a.append(w)
        return True
    if h:gui.EnumChildWindows(h,add,None)
    else:gui.EnumWindows(add,None)
    return a
def describe():
    lines=[]
    for w in windows():
        for h in [w]+windows(w):
            lines.append(str((h,gui.GetParent(h),gui.GetClassName(h),text(h)[:130],gui.IsWindowEnabled(h),gui.GetWindowRect(h))))
    return '\n'.join(lines)
def wait(f,limit=15):
    until=time.monotonic()+limit
    while time.monotonic()<until:
        val=f()
        if val:return val
        if proc and proc.poll() is not None: raise RuntimeError('host exited '+str(proc.returncode))
        time.sleep(.25)
    raise RuntimeError('Timeout: '+str(f))
def named(pattern,parent=None,kind=None):
    return next((h for h in windows(parent) if (not kind or gui.GetClassName(h).lower()==kind.lower()) and re.search(pattern,text(h),re.I)),None)
def click(h):
    print('press',text(h)[:80],flush=True)
    assert gui.IsWindowEnabled(h)
    if gui.GetClassName(h).lower()=='button':gui.PostMessage(h,C.BM_CLICK,0,0)
    else:
        gui.PostMessage(h,C.WM_LBUTTONDOWN,1,0x00050005)
        gui.PostMessage(h,C.WM_LBUTTONUP,0,0x00050005)
    time.sleep(.6)
def inspect_disk(label):
    v=store/'xgrib.version'
    files=store/'xgrib.files'
    paths=[Path(os.environ['LOCALAPPDATA'])/'opencpn/plugins/xgrib_pi.dll']+list(profile.rglob('xgrib_pi.dll'))+list(host.rglob('xgrib_pi.dll'))
    if files.exists():
        paths += [Path(s.strip()) for s in files.read_text(errors='replace').splitlines() if s.strip().lower().endswith('xgrib_pi.dll')]
        print(label,'manifest SHA256',sha(files))
    state=dict(version=v.read_text().strip() if v.exists() else None,manifest=files.exists(),
               dlls={str(p):sha(p) for p in set(paths) if p.is_file()},
               imported=(store/'imports/xgrib.xml').exists(),cached=[p.name for p in cache.glob('*xgrib*')])
    record(label,state)
    return state
def logs():return log.read_text(errors='replace') if log.exists() else ''
def start(label):
    global proc
    if log.exists():log.unlink()
    proc=subprocess.Popen([host/'opencpn.exe','--no_opengl'],cwd=host,stdout=subprocess.DEVNULL,stderr=subprocess.STDOUT)
    def ready():
        for w in windows():
            if gui.GetClassName(w)!='#32770':continue
            title=gui.GetWindowText(w)
            msg=' '.join(text(h) for h in windows(w) if gui.GetClassName(h)=='Static')
            print('startup notice',title,msg[:240])
            if title=='Safe Restart':
                b=named('^Normal start$',w,'Button')
            elif title=='OpenCPN Info' or 'plugin' in msg.lower() or 'xgrib' in msg.lower():
                b=named('^OK$|^Close$',w,'Button')
            else:continue
            if b:click(b)
        return 'Finalize Canvases' in logs()
    wait(ready,60)
    time.sleep(1.7)
    ready()
    lines=[l for l in logs().splitlines() if 'xgrib' in l.lower() or 'wxWidgets version' in l]
    print(label,*lines[-10:],sep='\n')
    record(label+'-started',bool(re.search(r'Calling LateInit PlugIn:.*xgrib_pi\.dll',logs(),re.I)))
def stop(label):
    subprocess.run([host/'opencpn.exe','--remote','--quit'],cwd=host,timeout=20,check=True)
    code=proc.wait(timeout=30)
    shutil.copyfile(log,out/(label+'.log'))
    record(label+'-exit',code)
    assert code==0
def menu_cmd(menu):
    for i in range(gui.GetMenuItemCount(menu)):
        s=ctypes.create_unicode_buffer(256)
        ctypes.windll.user32.GetMenuStringW(menu,i,s,256,C.MF_BYPOSITION)
        child=ctypes.windll.user32.GetSubMenu(menu,i)
        if child:
            found=menu_cmd(child)
            if found:return found
        elif s.value.replace('&','').lower().startswith('options'):
            return ctypes.windll.user32.GetMenuItemID(menu,i)
def options():
    main=wait(lambda:next((w for w in windows() if gui.GetMenu(w)),None))
    action=menu_cmd(gui.GetMenu(main))
    print('options command',action)
    if action:gui.PostMessage(main,C.WM_COMMAND,action,0)
    else:
        HwndWrapper(main).set_focus()
        send_keys('^,')
    dlg=wait(lambda:named('Options'))
    time.sleep(.8)
    if named('^Import plugin',dlg,'Button'):return dlg
    for ctl in windows(dlg):
        if gui.GetClassName(ctl)!='SysListView32':continue
        view=ListViewWrapper(ctl)
        labels=[view.get_item(i).text() for i in range(view.item_count())]
        print('tabs',labels)
        if 'Plugins' in labels or len(labels)==6:
            ix=labels.index('Plugins') if 'Plugins' in labels else 5
            view.get_item(ix).select()
            time.sleep(.7)
            if not named('^Import plugin',dlg,'Button'):
                box=view.get_item_rect(ix)
                gui.PostMessage(ctl,C.WM_LBUTTONDOWN,1,((box.top+12)<<16)+box.left+10)
                gui.PostMessage(ctl,C.WM_LBUTTONUP,0,((box.top+12)<<16)+box.left+10)
            break
    time.sleep(1)
    return dlg

plugins = {
    'weather_routing_pi.dll': ('https://output.circle-artifacts.com/output/job/3e03fb55-0fa9-48c1-b1be-75e57c917bbe/artifacts/0/reviewed-publication/weather_routing_pi-1.52.7-msvc-64-x86_64-10.0-MSVC-x64-wx340.tar.gz',
        'f70746182c6aaf7279f4174cdf0e8e7b87ec2f6c03d5dc5ee7fff8d3f4841346'),
    'celestial_navigation_pi.dll': ('https://output.circle-artifacts.com/output/job/3881d972-4ee1-4052-8bfa-3d87bbb19c63/artifacts/0/qualification/celestial_navigation_pi-2.9.20.0-msvc-64-x86_64-10-MSVC-x64.tar.gz',
        'd795d8f62fba9f29b28e11fecee672d0d5879806b034cbe3af04b8b4b51a55fc')}
dlls=Path(os.environ['LOCALAPPDATA'])/'opencpn/plugins'
def cycle(label):
    start(label)
    stop(label)
    assert report[label+'-started']
    assert 'wxWidgets version: wxWidgets 3.4.' in logs()
    for dll in [*plugins,'xgrib_pi.dll']:
        for action in ('Loading','Deactivating'):
            assert action+' PlugIn: '+str(dlls/dll) in logs(), (label,action,dll)
    record(label+'-all-three-active',True)

def test():
    if mode=='stock':
        fetch('https://dl.cloudsmith.io/public/david-register/opencpn-unstable/raw/files/opencpn_5.15.0-0+319.ac7918b_setup_x64.exe',Path('stock.exe'),'e7248fcedc7745fd347f4a65d26e852ce9fadb27ebf91eb92ba42e1acfa5e382')
    record('host',sha(Path('stock.exe')))
    subprocess.run(['7z','x','-y','-o'+str(host),'stock.exe'],stdout=subprocess.DEVNULL,check=True)
    assert (host/'wxmsw34u_core_vc14x_x64.dll').exists()
    new,newsha=package('offered','c15a22d25198bc0fb702068bf42199b8786e4161bac6eca267f8f049ff0eb718')
    binary=(host/'opencpn.exe').read_bytes()
    version=max(re.findall(rb'5\.\d+\.\d+(?:-[A-Za-z0-9._]+)?(?:\+[A-Za-z0-9._]+)?\x00',binary),key=len)[:-1].decode()
    date=max(re.findall(rb'20\d{2}-\d{2}-\d{2}\x00',binary))[:-1].decode()
    cfg.write_text('[Settings]\nConfigVersionString=Version '+version+' Build '+date+'\nNavMessageShown=1\nOpenGL=0\nDisableOpenGL=1\nShowMenuBar=1\nDataConnections=\n[PlugIns/xgrib_pi.dll]\nbEnabled=1\n'+''.join('[PlugIns/'+p+']\nbEnabled=1\n' for p in plugins)+''.join('[PlugIns/'+p.name+']\nbEnabled=0\n' for p in (host/'plugins').glob('*.dll')))

    catalogue('offered')
    cmd('install-plugin','xGRIB')
    assert sha(dlls/'xgrib_pi.dll')==newsha
    installers=[]
    for dll,(url,expected) in plugins.items():
        arc=Path(url.split('/')[-1]).resolve()
        fetch(url,arc,expected)
        with tarfile.open(arc) as t:
            obj,=[x for x in t if x.name.endswith('/'+dll)]
            digest=hashlib.sha256(t.extractfile(obj).read()).hexdigest()
        cmd('import-plugin',arc)
        assert sha(dlls/dll)==digest
        record(dll,dict(url=url,archive=expected,dll=digest))
        installers.append(arc)
    cycle('baseline')
    if mode!='stock':exercise(new,newsha)
    for arc in installers:cmd('import-plugin',arc)
    cycle('restart')
    for dll in plugins:assert sha(dlls/dll)==report[dll]['dll']
    assert sha(dlls/'xgrib_pi.dll')==newsha
    record('result','pass')
try:test()
except BaseException:
    traceback.print_exc()
    if proc and proc.poll() is None:
        try:
            dump=describe()
            (out/'failure.txt').write_text(dump)
            print(dump[:3300],dump[-1400:])
        finally:proc.kill()
    if log.exists():shutil.copyfile(log,out/'failure.log')
    raise
