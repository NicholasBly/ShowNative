"""make_toolkit.py <out folder> <build folder> <GCC folder> <LLVM folder>: packs everything the launcher needs to build on another PC: the compiler, the exact
sources and headers of the GPU part, what it is linked with, the other libraries ready made, and the converter."""
import collections, concurrent.futures as cf, os, posixpath, re, shlex, shutil, subprocess, sys
OUT, BUILD, GCC, LLVM = (os.path.abspath(a).replace('\\', '/') for a in sys.argv[1:5])
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__))).replace('\\', '/')
KY = BUILD + '/core/kyty'
NINJA, STRIP = GCC + '/bin/ninja.exe', GCC + '/bin/strip.exe'
def run(*a, **k): return subprocess.run(a, capture_output=True, text=True, encoding='utf8', errors='replace', **k)
def put(src, dst):
    dst = OUT + '/' + dst; os.makedirs(os.path.dirname(dst), exist_ok=True)
    if not os.path.exists(dst) or os.path.getmtime(dst) < os.path.getmtime(src) or os.path.getsize(dst) != os.path.getsize(src): shutil.copy2(src, dst)
    return dst
def norm(p): return os.path.normpath(p).replace('\\', '/')
# Where a file of this PC goes in the toolkit.
def place(p):
    p = norm(p if re.match(r'^[A-Za-z]:', p) else KY + '/' + p)
    for root, to in ((KY + '/', 'src/gen/'), (BUILD + '/', 'src/gen2/'), (REPO + '/', 'src/'), (GCC + '/', 'gcc/'), (LLVM + '/', 'llvm/')):
        if p.lower().startswith(root.lower()): return to + p[len(root):]
    raise SystemExit('unexpected file ' + p)
# 1. compile commands of everything built for the user's own CPU
libs = {'kyty_gpu': 'libkyty_gpu.a', 'zarchive': 'libzarchive.a', 'fmt': '3rdparty/fmt/libfmt.a', 'xxhash': '3rdparty/xxHash/libxxhash.a', 'tracy': '3rdparty/tracy/libTracyClient.a', 'zstd': '3rdparty/zstd/lib/libzstd.a'}
groups, files, objects = {}, [], []
for lib, target in libs.items():
    marker = {'kyty_gpu': 'CMakeFiles/kyty_gpu.dir', 'zarchive': 'CMakeFiles/zarchive.dir'}.get(lib, os.path.dirname(target) + '/CMakeFiles')
    for line in run(NINJA, '-t', 'commands', target, cwd=KY).stdout.splitlines():
        m = re.search(r' -o (\S+) -c (\S+)\s*$', line)
        if not m or marker not in m[1] or 'clang' not in line: continue
        args = line.split()
        if 'ccache' in args[0].lower(): del args[0]
        tool = 'clang++' if args[0].lower().endswith('clang++.exe') else 'clang'
        # One compiler file serves both languages.
        out, i = ['--driver-mode=g++'] if tool == 'clang++' else [], 1
        while i < len(args):
            a = args[i]
            if a in ('-MT', '-MF', '-o', '-c'): i += 2; continue
            i += 1
            if a in ('-MD', '-g'): continue
            if a.startswith('-march='): a = '{MARCH}'
            elif a == '-isystem': a = '-isystem\n{T}/' + place(args[i]); i += 1
            elif a.startswith('-I'): a = '-I{T}/' + place(a[2:])
            elif a.startswith('--sysroot='): a = '--sysroot={T}/gcc'
            elif a.startswith('-fprofile-use='): put(a[14:], 'src/gpu.profdata'); a = '-fprofile-use={T}/src/gpu.profdata'
            elif re.search(r'[A-Za-z]:[/\\]', a): raise SystemExit('path in ' + a)
            out.append(a)
        key = (tool, '\n'.join(out)); g = groups.setdefault(key, len(groups))
        files.append((lib, g, place(m[2]))); objects.append(m[1]); put(m[2] if re.match(r'^[A-Za-z]:', m[2]) else KY + '/' + m[2], place(m[2]))
print(len(files), 'sources in', len(groups), 'groups', collections.Counter(f[0] for f in files))
# 2. their headers
deps, cur, wanted = set(), None, set(objects)
for line in run(NINJA, '-t', 'deps', cwd=KY).stdout.splitlines():
    if line and line[0] != ' ': cur = line.split(':')[0]
    elif line.strip() and cur in wanted: deps.add(line.strip())
n = 0
for d in deps:
    src = norm(d if re.match(r'^[A-Za-z]:', d) else KY + '/' + d)
    put(src, place(src)); n += 1
print(n, 'headers')
os.makedirs(OUT + '/compile', exist_ok=True)
for (tool, args), g in groups.items(): open(f'{OUT}/compile/group{g}.txt', 'w', newline='\n').write('clang\n' + args + '\n')
open(OUT + '/compile/files.txt', 'w', newline='\n').write(''.join(f'{l}\t{g}\t{p}\n' for l, g, p in files))
# 3. compiler
for f in ('clang.exe', 'llvm-ar.exe'): put(f'{LLVM}/bin/{f}', 'llvm/bin/' + f)
def imports(p): return re.findall(r'DLL Name: (\S+)', run(GCC + '/bin/objdump.exe', '-p', p).stdout)
def with_dlls(names, src, dst):
    todo, seen = list(names), set()
    while todo:
        f = todo.pop()
        if f.lower() in seen or not os.path.exists(f'{src}/{f}'): continue
        seen.add(f.lower()); put(f'{src}/{f}', f'{dst}/{f}'); todo += imports(f'{src}/{f}')
with_dlls(['g++.exe', 'ld.exe', 'objcopy.exe'], GCC + '/bin', 'gcc/bin')
ver = os.listdir(GCC + '/libexec/gcc/x86_64-w64-mingw32')[0]
with_dlls(['collect2.exe', 'lto-wrapper.exe', 'liblto_plugin.dll'], f'{GCC}/libexec/gcc/x86_64-w64-mingw32/{ver}', f'gcc/libexec/gcc/x86_64-w64-mingw32/{ver}')
for root in (f'{GCC}/lib/gcc/x86_64-w64-mingw32/{ver}', f'{GCC}/x86_64-w64-mingw32/lib', GCC + '/lib'):
    for f in os.listdir(root):
        if os.path.isfile(root + '/' + f) and re.search(r'\.(a|o)$', f): 
            if root == GCC + '/lib' and not re.match(r'lib(stdc\+\+|winpthread|pthread|gcc|supc|mingw|m)', f): continue
            put(root + '/' + f, place(root + '/' + f))
# 4. what the GPU library is linked with
s = open(BUILD + '/build.ninja', encoding='utf8').read()
i = s.index('build core/libs/libs/unpatched/libSceAgcDriver.prx'); b = s[i:s.index('\n\n', i)]
objs = [x for x in re.search(r': \S+ (.*?)( \| |\n)', b)[1].split() if x.endswith(('.obj', '.o'))]
own = {norm(KY + '/' + t).lower(): l for l, t in libs.items()}
rsp, count = [], 0
shutil.rmtree(OUT + '/link', ignore_errors=True) # the numbers move when a source file is added
def pack(p, name):
    dst = OUT + '/link/' + name; os.makedirs(os.path.dirname(dst), exist_ok=True)
    if not os.path.exists(dst) or os.path.getmtime(dst) < os.path.getmtime(p):
        shutil.copyfile(p, dst); r = run(STRIP, '--strip-debug', '--enable-deterministic-archives', dst)
        if r.returncode: raise SystemExit(r.stderr)
for x in objs: name = f'o{count:03}.obj'; count += 1; pack(BUILD + '/' + x, name); rsp.append('{T}/link/' + name)
for x in re.search(r'LINK_LIBRARIES = (.*)', b)[1].split():
    p = norm(BUILD + '/' + x)
    if x.startswith('-'): rsp.append(x)
    elif p.lower() in own: rsp.append('{W}/lib' + own[p.lower()] + '.a')
    else: pack(p, os.path.basename(p)); rsp.append('{T}/link/' + os.path.basename(p))
flags = run(NINJA, '-t', 'commands', 'core/libs/libs/libSceAgcDriver.prx', cwd=BUILD).stdout
line = next(l for l in flags.splitlines() if 'g++.exe' in l and '-o core\\libs\\libs\\unpatched\\libSceAgcDriver.prx' in l)
head = [a for a in line[line.rindex('g++.exe', 0, line.index('@CMakeFiles')) + 7:line.index('@CMakeFiles')].split()]
k = head.index('-o'); del head[k:k + 2]
head = [a for a in head if '--out-implib' not in a]
# The compiler driver cannot work in folders with letters outside the PC's code page. The linker can, given relative
# paths, so the driver is asked here what it would tell the linker.
K = OUT.replace('\\', '/')
os.makedirs(OUT + '/work', exist_ok=True)
told = [a.replace('{T}', '.').replace('{W}', 'work') for a in head + ['-Wl,--strip-debug'] + rsp]
r = subprocess.run([OUT + '/gcc/bin/g++.exe', '-###', '-o', 'work/libSceAgcDriver.prx', *told], cwd=OUT, capture_output=True, text=True, env={'SystemRoot': os.environ['SystemRoot'], 'PATH': os.path.abspath(OUT + '/gcc/bin'), 'TMP': os.path.abspath(OUT + '/work')})
line = next(l for l in r.stderr.splitlines() if 'collect2.exe' in l)
args, ask, skip = [a.replace('\\', '/') for a in shlex.split(line)[1:]], [], False
for a in args:
    if skip: skip = False; continue
    if a == '-plugin': skip = True; continue
    if a.startswith('-plugin-opt'): continue
    i = a.lower().find(K.lower())
    if i >= 0: a = a[:i] + '{T}' + a[i + len(K):]
    if '{T}' in a: head_, tail = a.split('{T}/', 1); a = head_ + '{T}/' + posixpath.normpath(tail)
    a = re.sub(r'^\./', '{T}/', a)
    ask.append(a if not a.startswith('work/') else '{W}/' + a[5:])
assert not any(':/' in a or a.startswith('@') for a in ask) and len(ask) > len(rsp), ask
open(OUT + '/link/link.txt', 'w', newline='\n').write('\n'.join(ask) + '\n')
shutil.rmtree(OUT + '/work')
# The linker needs a few of the hundreds of import libraries, and nothing needs the driver any more.
kept = {posixpath.normpath(a.split('{T}/', 1)[1]).lower() for a in ask if '{T}/gcc/' in a}
names = {f'lib{a[2:]}{end}'.lower() for a in ask if a.startswith('-l') for end in ('.a', '.dll.a')}
for root, _, files_ in os.walk(OUT + '/gcc'):
    if '/gcc/bin' in root.replace('\\', '/'): continue
    for f in files_:
        path = os.path.relpath(root + '/' + f, OUT).replace('\\', '/').lower()
        if f.endswith(('.a', '.o')) and path not in kept and f.lower() not in names: os.remove(root + '/' + f)
shutil.rmtree(OUT + '/gcc/libexec'); os.remove(OUT + '/gcc/bin/g++.exe')
put(BUILD + '/core/libs/nid_patcher.exe', 'tools/nid_patcher.exe'); put(BUILD + '/core/libs/libc.exports', 'tools/libc.exports')
put(BUILD + '/core/relinker/relinker.exe', 'tools/relinker.exe')
with_dlls([d for t in ('core/libs/nid_patcher.exe', 'core/relinker/relinker.exe') for d in imports(f'{BUILD}/{t}')], GCC + '/bin', 'tools')
# 5. the other libraries, without their debug information
L = BUILD + '/core/libs/libs'
patch = {}
for l in run(NINJA, '-t', 'commands', 'libs', cwd=BUILD).stdout.splitlines():
    m = re.search(r'-E copy (\S+/unpatched/\S+) (\S+) && \S*nid_patcher\.exe (.*?)"?$', l)
    if m: patch[os.path.basename(m[2])] = (m[1], m[3].split(), m[2])
print(len(patch), 'patched libraries')
def library(f):
    dst = f'{OUT}/libs/{f}'
    if os.path.exists(dst) and os.path.getmtime(dst) >= os.path.getmtime(f'{L}/{f}'): return
    if f not in patch: shutil.copy2(f'{L}/{f}', dst); return 'as is ' + f
    src, args, old = patch[f]; shutil.copyfile(src, dst + '.tmp')
    r = run(STRIP, '--strip-debug', dst + '.tmp')
    if r.returncode: raise SystemExit(f + r.stderr)
    os.replace(dst + '.tmp', dst)
    r = run(BUILD + '/core/libs/nid_patcher.exe', *[dst if norm(a).lower() == norm(old).lower() else a for a in args])
    if r.returncode: raise SystemExit(f + r.stdout + r.stderr)
os.makedirs(OUT + '/libs', exist_ok=True)
with cf.ThreadPoolExecutor(4) as pool:
    for r in pool.map(library, [f for f in os.listdir(L) if f.endswith(('.prx', '.dll')) and f != 'libSceAgcDriver.prx']):
        if r: print(r)
for f in ('libgcc_s_seh-1.dll', 'libstdc++-6.dll', 'libwinpthread-1.dll'): put(f'{GCC}/bin/{f}', 'libs/' + f)
put(REPO + '/LICENSE', 'src/LICENSE')
total = 0
for root, _, names in os.walk(OUT): total += sum(os.path.getsize(root + '/' + f) for f in names)
print('toolkit', round(total / 1e6), 'MB')
