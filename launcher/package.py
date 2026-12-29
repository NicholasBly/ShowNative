"""package.py <build folder> <GCC folder> <LLVM folder> [out folder]: makes the launcher package.

Compiles the launcher, packs the toolkit, compiles the ready-made graphics library with that toolkit (which also proves
that the toolkit works on its own), and adds the licences. Needs Rust. The runtime must be built already, see README.md."""
import glob, os, re, shutil, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__)); REPO = os.path.dirname(HERE)
build, gcc, llvm = map(os.path.abspath, sys.argv[1:4]); out = os.path.abspath(sys.argv[4] if len(sys.argv) > 4 else HERE + '/package')
def run(*a, **k): print('>', os.path.basename(a[0]), *a[1:3], flush=True); subprocess.run(a, check=True, **k)
os.makedirs(out + '/licences', exist_ok=True)
# The window, the file's properties and the release name one version.
version = re.search(r'^version = "([\d.]+)"', open(HERE + '/Cargo.toml').read(), re.M)[1]
if f'"{version}"' not in open(HERE + '/resources/launcher.rc').read() or version.encode('utf-16-le') not in open(HERE + '/resources/launcher.res', 'rb').read():
    raise SystemExit(f'resources/launcher.rc and launcher.res are not for version {version}: change the numbers and run windres -O res launcher.rc launcher.res')
home = os.path.expanduser('~')
remap = ' '.join(f'--remap-path-prefix={a}={b}' for a, b in ((os.environ.get('CARGO_HOME', home + '\\.cargo'), 'cargo'), (REPO, 'src'), (home, 'home')) if ' ' not in a)
run('cargo', 'build', '--release', '--locked', cwd=HERE, env={**os.environ, 'RUSTFLAGS': remap})
shutil.copy2(HERE + '/target/release/recomp-launcher.exe', out)
run(sys.executable, HERE + '/make_toolkit.py', out + '/toolkit', build, gcc, llvm)
run(out + '/recomp-launcher.exe', '--compile', 'x86-64-v3', out + '/toolkit/ready/libSceAgcDriver.prx')
shutil.rmtree(out + '/toolkit/work')
# Nothing in it may need more than the oldest processor it is for.
code = subprocess.run([gcc + '/bin/objdump.exe', '-d', '--no-show-raw-insn', out + '/toolkit/ready/libSceAgcDriver.prx'], capture_output=True, text=True, errors='replace').stdout
if n := sum(bool(re.search(r'%zmm|%k[1-7]\b', line)) and '(bad)' not in line for line in code.splitlines()): raise SystemExit(f'the ready-made library has {n} AVX-512 instructions')
shutil.copy2(REPO + '/LICENSE', out + '/licences/GPL-2.0.txt')
for folder in glob.glob(REPO + '/3rdparty/*/'):
    for f in os.listdir(folder):
        if re.match(r'(licen[sc]e|copying)', f, re.I) and os.path.isfile(folder + f) and not f.endswith('.cfg'):
            shutil.copy2(folder + f, f'{out}/licences/{os.path.basename(folder[:-1])}-{f}')
def git(*a): return subprocess.run(('git', '-C', REPO) + a, capture_output=True, text=True).stdout.strip()
where = os.environ.get('RECOMP_SOURCE_URL') or 'the repository this package was released from'
text = open(HERE + '/SOURCE.txt', encoding='utf8').read().replace('{WHERE}', where).replace('{COMMIT}', git('rev-parse', 'HEAD'))
open(out + '/licences/SOURCE.txt', 'w', encoding='utf8', newline='\r\n').write(text)
open(out + '/README.txt', 'w', encoding='utf8', newline='\r\n').write(open(HERE + '/README.txt', encoding='utf8').read())
size = sum(os.path.getsize(os.path.join(r, f)) for r, _, n in os.walk(out) for f in n)
print('package', round(size / 1e6), 'MB in', out)
