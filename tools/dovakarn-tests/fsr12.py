"""Dovakarn (2026-12-23): builds and runs fsr12.cpp against a stand-in for AMD's DLLs (fsr12-fake.cpp), then plants faults in a copy of FsrDx12.cpp, each of
which it has to find.   python tools/dovakarn-tests/fsr12.py [--only <words>]     CARD=RTX (or Radeon): on that card of the PC instead of Windows' own"""
import os, pathlib, shutil, subprocess, tempfile
import planted

FAULTS = {
    'the shared depth is empty': ('context->Dispatch((a_picture.width + 7) / 8, (a_picture.height + 7) / 8, 1);', ''),
    'half the depth': ('context->Dispatch((a_picture.width + 7) / 8, (a_picture.height + 7) / 8, 1);', 'context->Dispatch((a_picture.width + 7) / 16, (a_picture.height + 7) / 8, 1);'),
    'the motion stays behind': ('context->CopySubresourceRegion(in.motion.on11.get(), 0, 0, 0, 0, a_picture.motion, 0, &box);', ''),
    'the mask stays behind': ('context->CopySubresourceRegion(in.flies.on11.get(), 0, 0, 0, 0, a_picture.flies, 0, &box);', '(void)0;'),
    'the mask is not told': ('desc.reactive = ffxApiGetResourceDX12(in.flies.on12.get(), FFX_API_RESOURCE_STATE_COMPUTE_READ);', '(void)0;'),
    'all of the texture goes over': ('context->CopySubresourceRegion(in.motion.on11.get(), 0, 0, 0, 0, a_picture.motion, 0, &box);', 'context->CopySubresourceRegion(in.motion.on11.get(), 0, 0, 0, 0, a_picture.motion, 0, nullptr);'),
    'nothing comes back': ('context->CopySubresourceRegion(a_picture.to, 0, 0, 0, 0, in.to.on11.get(), 0, nullptr);', ''),
    'the list never runs': ('in.queue->ExecuteCommandLists(1, lists);', '(void)lists;'),
    'the card is told the wrong size': ('desc.renderSize = { a_picture.width, a_picture.height };', 'desc.renderSize = { in.width, in.height };'),
    'the motion is scaled for the whole screen': ('desc.motionVectorScale = { float(a_picture.width), float(a_picture.height) };', 'desc.motionVectorScale = { float(in.width), float(in.height) };'),
    'it never forgets': ('desc.reset = a_picture.forget;', 'desc.reset = false;'),
    'it always forgets': ('desc.reset = a_picture.forget;', 'desc.reset = true;'),
    'the shift is turned round': ('desc.jitterOffset = { a_picture.shiftX, a_picture.shiftY };', 'desc.jitterOffset = { -a_picture.shiftX, a_picture.shiftY };'),
    'the picture is said to end at white': ('(a_aboveWhite ? FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE : 0)', '(a_aboveWhite ? 0 : 0)'),
    'AMD is not told what we were built for': ('backend.header.pNext = &builtFor.header;', ''),
    'it is asked again after it failed': ('\t\t\twhy = std::move(a_why);\n\t\t\tready = false;', '\t\t\twhy = std::move(a_why);'),
    'the folder is not found from the game\'s own': ('GetFullPathNameW(a_folder, DWORD(std::size(whole)), whole, nullptr)', '(wcscpy_s(whole, a_folder), 1)'),
    'more than was said is taken': ('a_picture.width > in.mostWidth || a_picture.height > in.mostHeight)', 'a_picture.width > in.width || a_picture.height > in.height)'),
    'a crash of AMD\'s is ours': ('Ask(in.ffx.Dispatch, &in.context, &desc.header)', 'in.ffx.Dispatch(&in.context, &desc.header)'),
    'what crashed is asked to clean up': ('in.context = nullptr;  // never', '// never'),
    'the context is lost': ('in.ffx.DestroyContext(&in.context, nullptr);', '(void)0;'),
    'any card is a Radeon': ('if (desc.VendorId == a_maker)', 'if (a_maker)'),
    'no card is a Radeon': ('if (desc.VendorId == a_maker)', 'if (!a_maker)'),
    'an old FSR goes the long way': ('std::atoi(in.what.c_str()) < 4', 'std::atoi(in.what.c_str()) < 1'),
    'a broken file is the card\'s fault': ('const bool card = in.notForThisCard;', 'const bool card = true;'),
    'the shader stays bound': ('context->CSSetShader(nullptr, nullptr, 0);', ''),
    'a kind of motion is taken for another': ('return a_shared.format == desc.Format || in.Share(a_shared, desc.Format);', 'return a_shared.on11 || in.Share(a_shared, desc.Format);'),
}

with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as t:  # (a DLL of it may still be held for a moment)
    fakes, none = pathlib.Path(t) / 'fakes', pathlib.Path(t) / 'none'
    fakes.mkdir(), none.mkdir()
    bat = fakes / 'go.bat'
    bat.write_text(f'@echo off\r\n{planted.vcvars()}cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /LD /I "{planted.ROOT / "include"}" "{planted.HERE / "fsr12-fake.cpp"}" /Fe:amd_fidelityfx_loader_dx12.dll >cl.txt || (type cl.txt & exit /b 9)\r\n')
    r = subprocess.run(['cmd', '/c', str(bat)], cwd=fakes, capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(r.stdout + r.stderr)
    shutil.copy(fakes / 'amd_fidelityfx_loader_dx12.dll', fakes / 'amd_fidelityfx_upscaler_dx12.dll')
    os.environ['FAKE_FSR'], os.environ['FAKE_NONE'] = str(fakes), str(none)
    planted.main('Dovakarn/FsrDx12.cpp', 'fsr12.cpp', FAULTS)
