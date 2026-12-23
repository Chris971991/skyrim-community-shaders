"""Dovakarn (2026-12-23): builds a test and runs it, then plants faults in a copy of the header it tests. A fault counts as found only
when the test itself ran and said FAILED: a build that breaks finds nothing. --only <words>: just the faults with these words in their name."""
import os, pathlib, subprocess, sys, tempfile

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]

def vcvars():
    if os.environ.get('VCToolsInstallDir'):
        return ''
    where = pathlib.Path(os.environ['ProgramFiles(x86)']) / 'Microsoft Visual Studio/Installer/vswhere.exe'
    at = subprocess.run([str(where), '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip()
    return f'call "{at}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul 2>nul && '

def build_and_run(header, text, test, folder):
    at = folder / 'src' / header
    at.parent.mkdir(parents=True, exist_ok=True)
    at.write_text(text, encoding='utf-8')
    bat = folder / 'go.bat'
    bat.write_text(f'@echo off\r\n{vcvars()}cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /I "{folder / "src"}" /I "{ROOT / "src"}" /I "{ROOT / "include"}" "{HERE / test}" /Fe:t.exe >cl.txt || (type cl.txt & exit /b 9)\r\n.\\t.exe\r\n')
    return subprocess.run(['cmd', '/c', str(bat)], cwd=folder, capture_output=True, text=True)

def main(header, test, faults):
    text = (ROOT / 'src' / header).read_text(encoding='utf-8')
    missed = 0
    only = sys.argv[sys.argv.index('--only') + 1] if '--only' in sys.argv else ''
    with tempfile.TemporaryDirectory() as t:
        t = pathlib.Path(t)
        r = build_and_run(header, text, test, t / 'whole')
        print((r.stdout + r.stderr).strip(), flush=True)
        if r.returncode or ' checked, 0 failed' not in r.stdout:
            sys.exit('it does not pass as it is: no use in planting faults')
        for i, (name, (old, new)) in enumerate(faults.items()):
            assert text.count(old) == 1, f'{name}: its line stands {text.count(old)} times in {header}'
            if only not in name:
                continue
            r = build_and_run(header, text.replace(old, new), test, t / str(i))
            found = r.returncode == 1 and 'FAILED: ' in r.stdout and ' checked, ' in r.stdout
            missed += not found
            print(f"{'found' if found else 'NOT FOUND'}: {name}" + ('' if found else f' (exit {r.returncode}) {(r.stdout + r.stderr)[-400:]}'), flush=True)
    sys.exit(1 if missed else 0)
