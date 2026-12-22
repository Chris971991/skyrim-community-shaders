# Dovakarn: builds and runs tools/wind/depth-match.cpp: the leaves' depth pass and lit pass with the wind on must agree to the
# last bit, or the game draws no colour there (white holes where the bushes were, 2026-12-23). The switches each depth shader
# is compiled with are the plugin's own: GetUtilityShaderDefines is cut out of src/ShaderCache.cpp, its descriptor bits out of
# src/ShaderCache.h and the rule for the wind out of src/Features/Wind.cpp. Runs on the graphics card and again on Windows'
# software renderer; opens no window. Needs Visual Studio's C++ tools.
#   python tools/wind/depth-match.py [--warp-only] [--from <commit whose ShaderCache.cpp picks the switches>]
import pathlib, re, subprocess, sys, tempfile

root = pathlib.Path(__file__).resolve().parents[2]
source = (root / "tools/wind/compile.py").read_text()
start, end = source.index("def gather("), source.index("def compile(")
scope = {}
exec("import pathlib, shutil\n" + source[start:end], scope)

def braces(text, at):  # from `at` to the end of the block that opens after it
    depth, i = 0, text.index("{", at)
    while True:
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        i += 1
        if depth == 0:
            return text[at:i]

was = sys.argv[sys.argv.index("--from") + 1] if "--from" in sys.argv else None
cache = subprocess.run(["git", "-C", str(root), "show", f"{was}:src/ShaderCache.cpp"], capture_output=True, check=True).stdout.decode("utf-8") if was else \
    (root / "src/ShaderCache.cpp").read_text(encoding="utf-8")
header = (root / "src/ShaderCache.h").read_text(encoding="utf-8")
wind = (root / "src/Features/Wind.cpp").read_text(encoding="utf-8")
flags = braces(header, header.index("enum class UtilityShaderFlags"))
defines = braces(cache, cache.index("static void GetUtilityShaderDefines"))
rule = braces(wind, wind.index("bool Wind::ChangesShader"))
utility = re.search(r"case RE::BSShader::Type::Utility:\s*return ([^;]+);", rule).group(1)

inc = f"""
struct ShaderCache {{ {flags}; }};
namespace SIE {{ using ::ShaderCache; }}
namespace RE {{ struct BSShader {{ enum class Type {{ Utility }}; }}; }}
static bool windOn = false;
struct Rule {{ bool ChangesShader(RE::BSShader::Type, bool a_vertex, std::uint32_t a_descriptor) const {{ return windOn && a_vertex && ({utility}); }} }};
namespace globals::features {{ static Rule wind; }}
{defines}
"""

vswhere = r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
vs = subprocess.run([vswhere, "-latest", "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()

with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    shaders = scope["gather"](root, tmp / "Shaders")
    (tmp / "defines.inc").write_text(inc, encoding="utf-8")
    build = tmp / "build.cmd"
    build.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n@cl /nologo /utf-8 /std:c++20 /O2 /EHsc /W4 /DNOMINMAX /I"{tmp}" '
                     f'"{root}\\tools\\wind\\depth-match.cpp" /Fe:"{tmp}\\depth-match.exe" /Fo:"{tmp}\\\\" d3d11.lib d3dcompiler.lib dxguid.lib\r\n')
    r = subprocess.run(["cmd", "/c", str(build)], capture_output=True, text=True)
    if r.returncode:
        sys.exit(r.stdout + r.stderr)
    code = 0
    for how in ([] if "--warp-only" in sys.argv else [[]]) + [["warp"]]:
        code |= subprocess.run([str(tmp / "depth-match.exe"), str(shaders), *how]).returncode
    sys.exit(code)
