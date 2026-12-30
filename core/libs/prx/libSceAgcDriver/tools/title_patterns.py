"""title_patterns.py <converted program, app.exe> <out: TitlePatterns.inc>

Writes the patterns by which the driver finds the baseball title's code and data in any of its versions. The addresses
below are those of content version 01.018.000. A pattern is a run of code around a place that names a value: how long it
is, which four-byte parts are left out because they differ from version to version (addresses, distances), and a
checksum of the rest. The output holds none of the title's code. Needs numpy and capstone."""
import bisect, random, re, struct, sys
import numpy as np
from capstone import Cs, CS_ARCH_X86, CS_MODE_64, CS_GRP_CALL, CS_GRP_JUMP
from capstone.x86 import X86_OP_MEM, X86_REG_RIP

# Values the code reaches by their distance: data and functions.
NEAR = {
    'Training': 0x3760bc8, 'Rosters': 0x3ea64a8, 'Settings': 0x3ea5608, 'Wind': 0x3ea4fd8, 'Equipment': 0x3e38688, 'EquipmentCount': 0x35e3114,
    'Match': 0x3ea4c20, 'MatchBefore': 0x3ea4c18, 'Looks': 0x3e3e008, 'LooksCount': 0x3e3dffc, 'SoundsName': 0x36362a8, 'SoundsState': 0x363632c,
    'FrameListeners': 0x3a87b90, 'ListenerLock': 0x3a87b98, 'FrameLock': 0x3a92b70, 'FramesSent': 0x3a92b98, 'FramesDone': 0x3a91988,
    'TakeLock': 0x69ac00, 'ThreadSelf': 0x2a6e7d0, 'WaitFrame': 0xb52da0, 'UnlockFrame': 0xb52b90,
    'Renderer': 0x3d956f0, 'SetScissor': 0xb6ead0, 'Camera': 0x35fc850, 'CameraCopy': 0x1a73b50, 'SwitchTree': 0x3774248, 'SwitchAsk': 0xb0a060,
    'PlayPhase': 0x35b9b08, 'MatchNow': 0x3cd6528, 'Options': 0x3ed34b8, 'OptionsUser': 0x3ed359e, 'Paused': 0x3da1e00}
# Values that stand in the code as they are. The tokens are a 16-bit number.
PLAIN = {'RatingsOffset': 0x1492c78, 'GearOffset': 0x1384760, 'CareerPlace': 0xd06, 'TokensOffset': 0x12c0}
# Code that is looked at whole or changed: address, length, whether its own jumps may differ.
SITES = {
    'FrameWait': (0xb6673b, 16, True), 'FrameSent': (0xb66b5e, 12, True), 'FrameDone': (0xb668ae, 37, True), 'FrameListening': (0xb66920, 40, True), 'ListenerUnlock': (0xb6696b, 36, True), 'FrameClock': (0xb566e0, 130, True), 'Exposure': (0x1bf086c, 19, True),
    'LightingReturn': (0x1bed277, 13, False), 'Lighting': (0x1bed284, 26, False), 'LightingFinish': (0x1bed428, 7, False), 'LightingStart': (0x1bed3a0, 10, False),
    'LightingPrepare': (0x1bed4a1, 39, False), 'LightingPrepareClock': (0x1bed588, 39, False),
    'Clouds': (0x1a85f80, 126, True), 'CloudsViewport': (0x1a84e36, 120, True), 'ScissorCode': (0xb6ead0, 159, True),
    'CameraCopyCode': (0x1a73b50, 112, True), 'CameraMatrix': (0x1c44400, 185, True), 'CameraLens': (0x1c44510, 96, True),
    'SwitchAskCode': (0xb0a060, 83, True),
    'MenuInput': (0xedf110, 71, True), 'MenuUpdate': (0xee7ad0, 121, True), 'MenuPlace': (0xddfe80, 179, True), 'MenuMatrix': (0x1a88110, 46, True),
    'MenuEvents': (0xdc6e20, 140, True), 'MenuActions': (0xeb5e70, 108, True), 'MenuFocus': (0xee6d40, 195, True),
    'MenuListRow': (0xf1a57b, 72, True), 'MenuListSlot': (0xe3b0a0, 145, True), 'MenuHorizontalSlot': (0xe23e80, 145, True), 'MenuState': (0xdc6ad0, 53, True),
    'MenuTableRows': (0xe69d94, 96, True), 'MenuTableMoved': (0xe6b56c, 60, True), 'MenuTableCurrent': (0xe7e5c4, 32, True)}
WANTED = 6      # patterns per value, each from another function
LONGEST, HOLES = 160, 8

data = open(sys.argv[1], 'rb').read()
pe = struct.unpack_from('<I', data, 60)[0]
sections, optional = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
base = struct.unpack_from('<Q', data, pe + 48)[0]
size, rva, raw_size, raw = struct.unpack_from('<IIII', data, pe + 24 + optional + 8)
START, text = base + rva, data[raw:raw + min(size, raw_size)]
bytes_ = np.frombuffer(text, dtype=np.uint8)
words = bytes_[:-3].astype(np.uint32) | bytes_[1:-2].astype(np.uint32) << 8 | bytes_[2:-1].astype(np.uint32) << 16 | bytes_[3:].astype(np.uint32) << 24
places = np.arange(len(words), dtype=np.int64) + START
near = places + 4 + words.astype(np.int32)
hashes = ((words * np.uint32(0x9e3779b1)) >> 16).astype(np.uint16)
often = np.bincount(hashes, minlength=65536)
calls = np.nonzero(bytes_[:-4] == 0xe8)[0]
targets = calls + 5 + words[calls + 1].astype(np.int32)
starts = [int(x) + START for x in np.unique(targets[(targets >= 0) & (targets < len(text)) & (targets % 16 == 0)])]
decoder = Cs(CS_ARCH_X86, CS_MODE_64); decoder.detail = True

def function(address):
    start = starts[bisect.bisect_right(starts, address) - 1]
    return start if address - start < 0x4000 else None

def number(at, signed=True): return int.from_bytes(text[at - START:at - START + 4], 'little', signed=signed)

def left_out(i, jumps=True, large=True):
    """Where in an instruction four bytes differ between versions."""
    e, out = i.encoding, []
    if e.disp_size == 4 and (any(o.type == X86_OP_MEM and o.mem.base == X86_REG_RIP for o in i.operands) or large and abs(number(i.address + e.disp_offset)) >= 0x10000): out.append(e.disp_offset)
    if e.imm_size == 4 and (i.group(CS_GRP_CALL) or i.group(CS_GRP_JUMP) and jumps or 0x400000 <= number(i.address + e.imm_offset) < 0x4400000): out.append(e.imm_offset)
    return out

def search(at, length, holes):
    code, out, k = text[at - START:at - START + length], b'', 0
    while k < length:
        if k in holes: out += b'.{4}'; k += 4
        else: out += re.escape(code[k:k + 1]); k += 1
    return re.compile(out, re.S)

def unique(at, length, holes):
    pattern = search(at, length, holes)
    first = pattern.search(text)
    return first is not None and first.start() == at - START and pattern.search(text, first.start() + 1) is None

def around(code, first, last, more=(), jumps=True, large=True, enough=20):
    """The run of whole instructions from `first` to `last`, made longer until it is found only once."""
    low, high, good = first, last, None
    ends = lambda i: i.mnemonic in ('int3', 'ret', 'ud2')
    for step in range(40):
        at, length = code[low].address, code[high].address + code[high].size - code[low].address
        holes = sorted({i.address + h - at for i in code[low:high + 1] for h in left_out(i, jumps, large)} | {m - at for m in more})
        if length > LONGEST or len(holes) > HOLES: return good
        if length - 4 * len(holes) >= 14 and unique(at, length, holes):
            good = at, length, holes
            if length - 4 * len(holes) >= enough: return good
        for down in ((True, False) if step % 2 else (False, True)):
            if not down and high + 1 < len(code) and not ends(code[high + 1]) and not ends(code[high]): high += 1; break
            if down and low > 0 and not ends(code[low - 1]): low -= 1; break
        else: return good
    return good

def listing(address, after):
    start = function(address)
    return [] if start is None else list(decoder.disasm(text[start - START:address - START + after], start))

def checksum(at, length, holes):
    total, k = 0xcbf29ce484222325, 0
    while k < length:
        if k in holes: k += 4; continue
        total = ((total ^ text[at - START + k]) * 0x100000001b3) & (1 << 64) - 1; k += 1
    return total

def write(name, at, length, holes, field, kind, tail=0):
    # Its rarest four bytes in a row are looked for first, by a short hash.
    fixed = [k for k in range(length - 3) if not any(h - 4 < k < h + 4 for h in holes)]
    quick = min(fixed, key=lambda k: often[hashes[at - START + k]], default=None)
    code = 0 if quick is None else int(hashes[at - START + quick])
    return f"    {{TitleValue::{name}, PatternField::{kind}, {length}, {field}, {tail}, {255 if quick is None else quick}, 0x{code:04x}, {{{', '.join(map(str, holes + [255] * (HOLES - len(holes))))}}}, 0x{at:x}, 0x{checksum(at, length, holes):016x}}},"

lines, chance = [], random.Random(1)
for name, value in {**NEAR, **PLAIN}.items():
    plain = name in PLAIN
    found = [int(p) for p in places[words == value]] if plain else [int(p) for k in (0, 1, 2, 4) for p in places[near + k == value]]
    chance.shuffle(found)
    seen, count = set(), 0
    for place in found[:400]:
        start = function(place)
        if start is None or start in seen or count == WANTED: continue
        code = listing(place, 120)
        index = next((n for n, i in enumerate(code) if i.address <= place < i.address + i.size), None)
        if index is None: continue
        i = code[index]; e = i.encoding; inside = place - i.address
        if not (e.disp_size == 4 and inside == e.disp_offset or e.imm_size == 4 and inside == e.imm_offset): continue
        tail = i.size - inside - 4
        if plain and (i.group(CS_GRP_CALL) or i.group(CS_GRP_JUMP)) or not plain and place + 4 + tail + number(place) != value: continue
        if name == 'TokensOffset' and not any(o.type == X86_OP_MEM and o.size == 2 for o in i.operands): continue
        run = around(code, index, index, [place])
        if run is None: continue
        at, length, holes = run
        lines.append(write(name, at, length, holes, place - at, 'Plain' if plain else 'Near', tail)); seen.add(start); count += 1
    print(f'{name:16} {count} patterns, {len(found)} places')
    if count == 0: raise SystemExit('no pattern for ' + name)
sites = []
for name, (address, length, jumps) in SITES.items():
    code = [i for i in decoder.disasm(text[address - START:address - START + length + 16], address) if i.address < address + length]
    holes = [h for h in (i.address + h - address for i in code for h in left_out(i, jumps, False)) if h + 4 <= length]
    sites.append(write(name, address, length, holes, 0, 'Place'))
    # The way to it, where the code alone is found more than once: with what is around it.
    whole = listing(address, length + 200)
    first = next((n for n, i in enumerate(whole) if i.address == address), None)
    last = next((n for n, i in enumerate(whole) if i.address + i.size >= address + length), None)
    run = None
    if unique(address, length, holes) and length - 4 * len(holes) >= 14: lines.append(write(name, address, length, holes, 0, 'Place')); run = True
    elif first is not None and last is not None and (run := around(whole, first, last, (), jumps, False)): lines.append(write(name, *run, address - run[0], 'Place'))
    print(f'{name:20} {"found by its code" if run else "found by others only"}')
with open(sys.argv[2], 'w', newline='\n') as out:
    out.write('// Made by tools/title_patterns.py: value, field, length, where the field is, bytes after it, where the quick part is, its hash,\n// parts left out, address in content version 01.018.000, checksum.\n')
    out.write('constexpr CodePattern titlePatterns[]{\n' + '\n'.join(lines) + '\n};\n\nconstexpr CodePattern titleSites[]{\n' + '\n'.join(sites) + '\n};\n')
print(len(lines), 'patterns')
