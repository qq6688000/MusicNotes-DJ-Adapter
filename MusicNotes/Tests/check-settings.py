#!/usr/bin/env python3
"""Test actual UIKit settings in an isolated Simulator. No real phone is used.
Creates/deletes its own QA device unless --device supplies a dedicated simulator.
"""
from pathlib import Path
import argparse,json,platform,plistlib,shutil,subprocess,tempfile,time
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--device',help='Existing dedicated QA Simulator UUID')
parser.add_argument('--output',type=Path,required=True)
args=parser.parse_args()
root=Path(__file__).resolve().parents[2]
def run(*cmd):return subprocess.check_output([str(x) for x in cmd],text=True).strip()
device=args.device;owned=not bool(device)
try:
    if owned:
        runtimes=json.loads(run('xcrun','simctl','list','runtimes','-j'))['runtimes']
        runtime=next(x['identifier'] for x in reversed(runtimes) if x['isAvailable'] and 'iOS' in x['name'])
        device=run('xcrun','simctl','create','MusicNotes Settings QA','com.apple.CoreSimulator.SimDeviceType.iPhone-16e',runtime)
        run('xcrun','simctl','boot',device);run('xcrun','simctl','bootstatus',device,'-b')
    with tempfile.TemporaryDirectory(prefix='musicnotes-settings-') as tmp:
        app=Path(tmp)/'SettingsQA.app';app.mkdir()
        sdk=run('xcrun','--sdk','iphonesimulator','--show-sdk-path')
        arch='arm64' if platform.machine()=='arm64' else 'x86_64'
        run('xcrun','clang','-target',arch+'-apple-ios16.0-simulator','-isysroot',sdk,'-fobjc-arc','-DMN_PREFS_STANDALONE','-Wall','-Wextra','-Werror','-Wno-deprecated-declarations','-framework','UIKit','-framework','Foundation','-framework','CoreFoundation','-framework','CoreGraphics',root/'MusicNotes/Tests/SettingsHarness/main.m',root/'MusicNotes/MusicNotesPrefs/MusicNotesRootListController.m','-o',app/'SettingsQA')
        (app/'Info.plist').write_bytes(plistlib.dumps({'CFBundleIdentifier':'local.musicnotes.settingsqa','CFBundleExecutable':'SettingsQA','CFBundleName':'MusicNotes QA','CFBundleVersion':'1','CFBundleShortVersionString':'1','CFBundlePackageType':'APPL','LSRequiresIPhoneOS':True,'UILaunchScreen':{},'UIDeviceFamily':[1],'UISupportedInterfaceOrientations':['UIInterfaceOrientationPortrait']}))
        run('codesign','--force','--sign','-',app)
        subprocess.run(['xcrun','simctl','terminate',device,'local.musicnotes.settingsqa'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        run('xcrun','simctl','install',device,app)
        container=Path(run('xcrun','simctl','get_app_container',device,'local.musicnotes.settingsqa','data'))
        qa=container/'Documents/QA'
        if qa.exists():shutil.rmtree(qa)
        run('xcrun','simctl','launch',device,'local.musicnotes.settingsqa')
        deadline=time.monotonic()+60
        while not (qa/'report.json').exists():
            if time.monotonic()>deadline:raise RuntimeError('UIKit QA did not finish in 60 seconds')
            time.sleep(.25)
        report=json.loads((qa/'report.json').read_text());args.output.mkdir(parents=True,exist_ok=True)
        shutil.copytree(qa,args.output,dirs_exist_ok=True)
        if report['failures']:raise AssertionError(report['failures'])
        print('PASS: UIKit settings compact-width targets, slider steps, choices, persistence; '+str(report['assertions'])+' assertions')
finally:
    if owned and device:
        subprocess.run(['xcrun','simctl','shutdown',device],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        subprocess.run(['xcrun','simctl','delete',device],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
