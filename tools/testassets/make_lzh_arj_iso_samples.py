"""LZH, ARJ and ISO samples for tst_archives (the Archive Contents plugin).

Writes assets-test/archives/{lzh,arj,iso}/. No program writes these formats here, so this
script does it by hand: an LHA compressor (static Huffman blocks, -lh5-/-lh6-/-lh7-, also ARJ's
methods 1 to 3), ARJ's method 4, LZH headers of levels 0 to 2, ARJ headers, and ISO 9660 images
with Joliet or Rock Ridge. 7-Zip reads all of them (checked by hand: `7z t`). The oldest LHA
methods (-lh1- with its adaptive Huffman code, LArc's -lzs-/-lz5-) go into lzh/old-methods.lzh;
7-Zip does not read them, our decoders were checked against real archives (lhasa's tests).
UDF images with mapped partitions are written here too: udf250-metadata.iso (UDF 2.50, a
metadata partition; 7-Zip 23.01 reads it and unpacks the same bytes), udf250-split.iso (the
metadata file in two pieces, which 7-Zip does not read) and udf201-vat.iso (a virtual partition
as on CD-R/DVD-R). Plain UDF images come from Windows' own IMAPI2 (make_udf_samples.ps1, with
--udf; also udf250-imapi.iso). Run from the project folder:

    python -I tools/testassets/make_lzh_arj_iso_samples.py

The file contents are defined by content() below; tst_archives builds the same bytes.
"""
import heapq
import os
import struct
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets-test', 'archives')
DOS_STAMP = (2024, 5, 17, 13, 45, 30)
UNIX = 1700000000  # 2023-11-14 22:13:20 UTC


def write(folder, name, data):
    os.makedirs(os.path.join(OUT, folder), exist_ok=True)
    with open(os.path.join(OUT, folder, name), 'wb') as f:
        f.write(data)


def content(name, size):
    """'<name> 0 <name> 1 ...' cut to the size: easy to check, compresses well."""
    out = bytearray()
    i = 0
    while len(out) < size:
        out += b'%s %d ' % (name.encode('utf-8'), i)
        i += 1
    return bytes(out[:size])


def noise(size, seed):
    """Bytes that do not compress (a linear congruential generator)."""
    out = bytearray()
    x = seed
    while len(out) < size:
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        out.append((x >> 16) & 0xFF)
    return bytes(out)


def dos_time(stamp=DOS_STAMP):
    y, mo, d, h, mi, s = stamp
    return (s // 2) | (mi << 5) | (h << 11), d | (mo << 5) | ((y - 1980) << 9)


def crc16(data):
    c = 0
    for b in data:
        c ^= b
        for _ in range(8):
            c = (c >> 1) ^ 0xA001 if c & 1 else c >> 1
    return c


# ---------------------------------------------------------------- bits

class Bits:
    def __init__(self):
        self.out = bytearray()
        self.acc = 0
        self.n = 0

    def put(self, value, width):
        for i in range(width - 1, -1, -1):
            self.acc = (self.acc << 1) | ((value >> i) & 1)
            self.n += 1
            if self.n == 8:
                self.out.append(self.acc)
                self.acc = 0
                self.n = 0

    def done(self):
        if self.n:
            self.out.append(self.acc << (8 - self.n))
            self.acc = 0
            self.n = 0
        return bytes(self.out)


# ---------------------------------------------------------------- LZ77

def tokens(data, window, max_distance_value):
    """Greedy matches: (byte,) or (length, distance value) with distance value = gap - 1."""
    heads = {}
    out = []
    i = 0
    n = len(data)
    while i < n:
        best_len = 0
        best_dist = 0
        if i + 3 <= n:
            key = data[i:i + 3]
            for j in reversed(heads.get(key, [])[-64:]):
                dist = i - j - 1
                if dist > max_distance_value or i - j > window:
                    break
                k = 3
                while k < 256 and i + k < n and data[j + k] == data[i + k]:
                    k += 1
                if k > best_len:
                    best_len, best_dist = k, dist
                    if k == 256:
                        break
        step = best_len if best_len >= 3 else 1
        for k in range(step):
            if i + k + 3 <= n:
                heads.setdefault(data[i + k:i + k + 3], []).append(i + k)
        out.append((best_len, best_dist) if best_len >= 3 else (data[i],))
        i += step
    return out


# ---------------------------------------------------------------- Huffman

def huffman_lengths(freqs, limit=16):
    used = [(f, s) for s, f in enumerate(freqs) if f]
    lengths = [0] * len(freqs)
    if len(used) == 1:
        lengths[used[0][1]] = 1
        return lengths
    scale = 1
    while True:
        heap = [(max(1, f // scale), k, [s]) for k, (f, s) in enumerate(used)]
        heapq.heapify(heap)
        depth = {s: 0 for _, s in used}
        k = len(heap)
        while len(heap) > 1:
            f1, _, a = heapq.heappop(heap)
            f2, _, b = heapq.heappop(heap)
            for s in a + b:
                depth[s] += 1
            heapq.heappush(heap, (f1 + f2, k, a + b))
            k += 1
        if max(depth.values()) <= limit:
            for s, d in depth.items():
                lengths[s] = d
            return lengths
        scale *= 2


def canonical(lengths):
    codes = [0] * len(lengths)
    code = 0
    for length in range(1, 17):
        for s, l in enumerate(lengths):
            if l == length:
                codes[s] = code
                code += 1
        code <<= 1
    return codes


def write_pt(bits, lengths, count, width, special):
    used = [s for s, l in enumerate(lengths) if l]
    if len(used) <= 1:  # one symbol: no bits per code
        bits.put(0, width)
        bits.put(used[0] if used else 0, width)
        return
    n = max(used) + 1
    bits.put(n, width)
    i = 0
    while i < n:
        k = lengths[i]
        if k <= 6:
            bits.put(k, 3)
        else:
            bits.put(7, 3)
            for _ in range(k - 7):
                bits.put(1, 1)
            bits.put(0, 1)
        i += 1
        if i == special:
            z = 0
            while z < 3 and i + z < n and lengths[i + z] == 0:
                z += 1
            bits.put(z, 2)
            i += z


def lzh_block(bits, block, np_, pbit):
    NC, NT = 510, 19
    cf = [0] * NC
    pf = [0] * np_
    for t in block:
        if len(t) == 1:
            cf[t[0]] += 1
        else:
            cf[t[0] - 3 + 256] += 1
            pf[t[1].bit_length()] += 1
    c_len = huffman_lengths(cf)
    c_used = [s for s in range(NC) if c_len[s]]
    single_c = len(c_used) == 1
    # The character lengths as pt symbols (runs of zeros: 0, 1 + 4 bits, 2 + 9 bits).
    pt_syms = []
    if not single_c:
        n = max(c_used) + 1
        i = 0
        while i < n:
            if c_len[i]:
                pt_syms.append((c_len[i] + 2, 0, 0))
                i += 1
                continue
            z = 0
            while i + z < n and c_len[i + z] == 0:
                z += 1
            i += z
            while z:
                if z >= 20:
                    take = min(z, 20 + 511)
                    pt_syms.append((2, take - 20, 9))
                elif z >= 3:
                    take = min(z, 18)
                    pt_syms.append((1, take - 3, 4))
                else:
                    take = 1
                    pt_syms.append((0, 0, 0))
                z -= take
    tf = [0] * NT
    for s, _, _ in pt_syms:
        tf[s] += 1
    t_len = huffman_lengths(tf) if pt_syms else [0] * NT
    t_used = [s for s in range(NT) if t_len[s]]
    p_len = huffman_lengths(pf) if any(pf) else [0] * np_
    p_used = [s for s in range(np_) if p_len[s]]

    bits.put(len(block), 16)
    if single_c:
        write_pt(bits, [0] * NT, NT, 5, 3)
        bits.put(0, 9)
        bits.put(c_used[0], 9)
    else:
        write_pt(bits, t_len, NT, 5, 3)
        t_codes = canonical(t_len)
        bits.put(max(c_used) + 1, 9)
        for s, extra, width in pt_syms:
            if len(t_used) > 1:
                bits.put(t_codes[s], t_len[s])
            bits.put(extra, width)
    write_pt(bits, p_len, np_, pbit, -1)
    c_codes = canonical(c_len)
    p_codes = canonical(p_len)
    for t in block:
        if len(t) == 1:
            if not single_c:
                bits.put(c_codes[t[0]], c_len[t[0]])
            continue
        c = t[0] - 3 + 256
        if not single_c:
            bits.put(c_codes[c], c_len[c])
        p = t[1].bit_length()
        if len(p_used) > 1:
            bits.put(p_codes[p], p_len[p])
        if p > 1:
            bits.put(t[1] - (1 << (p - 1)), p - 1)


def lzh_compress(data, dictionary_bits, window=None):
    np_ = 14 if dictionary_bits <= 13 else dictionary_bits + 1
    pbit = 4 if np_ <= 14 else 5
    window = window or (1 << dictionary_bits)
    toks = tokens(data, window, min(window, 1 << (np_ - 1)) - 1)
    bits = Bits()
    for start in range(0, len(toks), 2000):
        lzh_block(bits, toks[start:start + 2000], np_, pbit)
    return bits.done()


def arj_fastest(data):
    def number(bits, v, start, stop):
        plus, power, width = 0, 1 << start, start
        while width < stop:
            if v < plus + power:
                bits.put(0, 1)
                break
            bits.put(1, 1)
            plus += power
            power <<= 1
            width += 1
        bits.put(v - plus, width)

    bits = Bits()
    for t in tokens(data, 15872, 15871):
        if len(t) == 1:
            bits.put(0, 1)
            bits.put(t[0], 8)
        else:
            number(bits, t[0] - 2, 0, 7)
            number(bits, t[1], 9, 13)
    return bits.done()


# ---------------------------------------------------------------- old LHA methods (-lh1-, -lzs-, -lz5-)

def lz5_initial():
    """The window of -lz5- at the start: runs of 13 of each byte, bytes up and down, zeros, spaces."""
    ring = bytearray()
    for i in range(256):
        ring += bytes([i]) * 13
    ring += bytes(range(256)) + bytes(range(255, -1, -1)) + b'\0' * 128 + b' ' * 110 + b'\0' * 18
    return bytes(ring)


def old_tokens(data, ring, start, min_len, max_len):
    """Greedy matches that may reach into the window's starting content `ring` (its next byte at
    `start`): (byte,) or (length, source) with source the data index, negative inside the ring."""
    size = len(ring)
    history = bytes(ring[(start + k) % size] for k in range(-size, 0))
    text = history + data
    heads = {}
    for k in range(len(history) - 2):
        heads.setdefault(text[k:k + 3], []).append(k)
    out = []
    i = len(history)
    while i < len(text):
        best_len, best_src = 0, 0
        for j in reversed(heads.get(text[i:i + 3], [])[-48:]):
            if i - j >= size:
                break
            k = 0
            while k < max_len and i + k < len(text) and text[j + k] == text[i + k]:
                k += 1
            if k > best_len:
                best_len, best_src = k, j - len(history)
        step = best_len if best_len >= min_len else 1
        for k in range(step):
            heads.setdefault(text[i + k:i + k + 3], []).append(i + k)
        out.append((best_len, best_src) if best_len >= min_len else (text[i],))
        i += step
    return out


class AdaptiveTree:
    """-lh1-'s adaptive Huffman code (LZHUF): 314 codes, the tree kept ordered by frequency."""
    N, T = 314, 627

    def __init__(self):
        N, T = self.N, self.T
        self.freq = [0] * (T + 1)
        self.son = [0] * T
        self.prnt = [0] * (T + N)
        for i in range(N):
            self.freq[i] = 1
            self.son[i] = i + T
            self.prnt[i + T] = i
        i, j = 0, N
        while j < T:
            self.freq[j] = self.freq[i] + self.freq[i + 1]
            self.son[j] = i
            self.prnt[i] = self.prnt[i + 1] = j
            i += 2
            j += 1
        self.freq[T] = 0xFFFF
        self.prnt[T - 1] = 0

    def encode(self, bits, code):
        path = []
        k = self.prnt[code + self.T]
        while k != self.T - 1:
            parent = self.prnt[k]
            path.append(k - self.son[parent])
            k = parent
        for bit in reversed(path):
            bits.put(bit, 1)
        self.update(code)

    def rebuild(self):
        N, T = self.N, self.T
        freq, son, prnt = self.freq, self.son, self.prnt
        j = 0
        for i in range(T):
            if son[i] >= T:
                freq[j] = (freq[i] + 1) // 2
                son[j] = son[i]
                j += 1
        i, n = 0, N
        while n < T:
            f = freq[i] + freq[i + 1]
            freq[n] = f
            k = n - 1
            while f < freq[k]:
                k -= 1
            k += 1
            freq[k + 1:n + 1] = freq[k:n]
            son[k + 1:n + 1] = son[k:n]
            freq[k] = f
            son[k] = i
            i += 2
            n += 1
        for i in range(T):
            k = son[i]
            if k >= T:
                prnt[k] = i
            else:
                prnt[k] = prnt[k + 1] = i

    def update(self, code):
        T = self.T
        freq, son, prnt = self.freq, self.son, self.prnt
        if freq[T - 1] == 0x8000:
            self.rebuild()
        c = prnt[code + T]
        while True:
            freq[c] += 1
            k = freq[c]
            l = c + 1
            if k > freq[l]:
                l += 1
                while k > freq[l]:
                    l += 1
                l -= 1
                freq[c] = freq[l]
                freq[l] = k
                i = son[c]
                prnt[i] = l
                if i < T:
                    prnt[i + 1] = l
                j = son[l]
                son[l] = i
                prnt[j] = c
                if j < T:
                    prnt[j + 1] = c
                son[c] = j
                c = l
            c = prnt[c]
            if c == 0:
                break


def lh1_compress(data):
    bits = Bits()
    tree = AdaptiveTree()
    upper_codes = []  # the canonical code of the distances' upper 6 bits: 1, 3, 8, 12, 24, 16 codes of 3 to 8 bits
    code = 0
    for length, count in zip(range(3, 9), (1, 3, 8, 12, 24, 16)):
        for _ in range(count):
            upper_codes.append((code, length))
            code += 1
        code <<= 1
    i = 0
    for t in old_tokens(data, b' ' * 4096, 4096 - 60, 3, 60):
        if len(t) == 1:
            tree.encode(bits, t[0])
            i += 1
            continue
        length, source = t
        tree.encode(bits, length + 253)
        distance = i - source - 1
        bits.put(*upper_codes[distance >> 6])
        bits.put(distance & 63, 6)
        i += length
    return bits.done()


def lzs_compress(data):
    bits = Bits()
    for t in old_tokens(data, b' ' * 2048, 2048 - 17, 3, 17):
        if len(t) == 1:
            bits.put(1, 1)
            bits.put(t[0], 8)
        else:
            bits.put(0, 1)
            bits.put((2048 - 17 + t[1]) % 2048, 11)
            bits.put(t[0] - 2, 4)
    return bits.done()


def lz5_compress(data):
    out = bytearray()
    items = old_tokens(data, lz5_initial(), 4096 - 18, 3, 18)
    for g in range(0, len(items), 8):
        flags = 0
        body = bytearray()
        for k, t in enumerate(items[g:g + 8]):
            if len(t) == 1:
                flags |= 1 << k
                body.append(t[0])
            else:
                pos = (4096 - 18 + t[1]) % 4096
                body += bytes([pos & 0xFF, ((pos >> 4) & 0xF0) | (t[0] - 3)])
        out.append(flags)
        out += body
    return bytes(out)


# ---------------------------------------------------------------- LZH

def lzh_method(method, data):
    if method in (b'-lh0-', b'-lhd-', b'-lz4-'):
        return data
    if method in (b'-lh1-', b'-lzs-', b'-lz5-'):
        return {b'-lh1-': lh1_compress, b'-lzs-': lzs_compress, b'-lz5-': lz5_compress}[method](data)
    return lzh_compress(data, {b'-lh4-': 12, b'-lh5-': 13, b'-lh6-': 15, b'-lh7-': 16}[method])


def lzh_level0(name, data, method):
    packed = lzh_method(method, data)
    t, d = dos_time()
    body = method + struct.pack('<IIHHBB', len(packed), len(data), t, d, 0x20, 0) + bytes([len(name)]) + name \
        + struct.pack('<H', crc16(data))
    return bytes([len(body), sum(body) & 0xFF]) + body + packed


def lzh_level1(name, folder, data, method):
    packed = lzh_method(method, data)
    ext = b''
    if folder:
        ext = bytes([0x02]) + folder.replace(b'/', b'\xff') + struct.pack('<H', 0)  # type, folder, next size
    t, d = dos_time()
    first_ext = len(ext)
    body = method + struct.pack('<IIHHBB', len(packed) + len(ext), len(data), t, d, 0x20, 1) + bytes([len(name)]) + name \
        + struct.pack('<H', crc16(data)) + b'M' + struct.pack('<H', first_ext)
    return bytes([len(body), sum(body) & 0xFF]) + body + ext + packed


def lzh_level2(name, folder, data, method, unix=UNIX):
    packed = lzh_method(method, data)
    exts = [bytes([0x01]) + name]
    if folder:
        exts.append(bytes([0x02]) + folder.replace(b'/', b'\xff'))
    if method == b'-lhd-':
        exts = [bytes([0x02]) + folder.replace(b'/', b'\xff')]
    # Windows times: created, modified, accessed (FILETIME), one second after UNIX
    ticks = (unix + 1 + 11644473600) * 10000000
    exts.append(bytes([0x41]) + struct.pack('<QQQ', ticks, ticks, ticks))
    blob = b''
    sizes = [len(e) + 2 for e in exts]
    for k, e in enumerate(exts):
        nxt = sizes[k + 1] if k + 1 < len(exts) else 0
        blob += e + struct.pack('<H', nxt)
    total = 26 + len(blob)
    head = struct.pack('<H', total) + method + struct.pack('<IIIBB', len(packed), len(data), unix, 0x20, 2) \
        + struct.pack('<H', crc16(data)) + b'U' + struct.pack('<H', sizes[0])
    return head + blob + packed


# ---------------------------------------------------------------- ARJ

def arj_block(basic, name, comment=b''):
    body = basic + name + b'\0' + comment + b'\0'
    return b'\x60\xea' + struct.pack('<H', len(body)) + body + struct.pack('<I', zlib.crc32(body)) + b'\0\0'


def arj_archive(entries):
    t, d = dos_time()
    stamp = t | (d << 16)
    main = bytes([30, 11, 1, 0, 0x10, 0, 2, 0]) + struct.pack('<IIIIHHH', stamp, stamp, 0, 0, 0, 0, 0)
    out = arj_block(main, b'SAMPLE.ARJ')
    for name, data, method in entries:
        if method == 'dir':
            packed, m, kind = b'', 0, 3
        elif method == 0:
            packed, m, kind = data, 0, 0
        elif method == 4:
            packed, m, kind = arj_fastest(data), 4, 0
        else:
            packed, m, kind = lzh_compress(data, 16, window=26624), method, 0
        basic = bytes([30, 11, 1, 0, 0x10, m, kind, 0]) + struct.pack('<IIIIHHBB', stamp, len(packed), len(data),
                                                                    zlib.crc32(data), 0, 0x20, 0, 0)
        out += arj_block(basic, name) + packed
    return out + b'\x60\xea\x00\x00'


# ---------------------------------------------------------------- ISO 9660

SECTOR = 2048


def both16(v): return struct.pack('<H', v) + struct.pack('>H', v)
def both32(v): return struct.pack('<I', v) + struct.pack('>I', v)


def iso_date(unix=UNIX):
    import time
    t = time.gmtime(unix)
    return bytes([t.tm_year - 1900, t.tm_mon, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec, 0])


def susp(sig, data):
    return sig + bytes([4 + len(data), 1]) + data


def record(name_bytes, extent, size, flags, system_use=b''):
    pad = b'\0' if len(name_bytes) % 2 == 0 else b''
    length = 33 + len(name_bytes) + len(pad) + len(system_use)
    if length % 2:
        system_use += b'\0'
        length += 1
    return bytes([length, 0]) + both32(extent) + both32(size) + iso_date() + bytes([flags, 0, 0]) + both16(1) \
        + bytes([len(name_bytes)]) + name_bytes + pad + system_use


class Node:
    def __init__(self, name, data=None, children=None, link=None, extents=None):
        self.name, self.data, self.children, self.link, self.extents = name, data, children, link, extents
        self.sector = 0


def iso_image(tree, joliet=False, rock_ridge=False):
    """tree: a Node folder. Lays out: 16 empty sectors, PVD (+SVD), terminator, path tables,
    folders (one sector each), file data."""
    vds = 3 if joliet else 2
    sector = 16 + vds
    path_table_sector = sector
    sector += 4  # L and M path tables (also for Joliet: 4 more)
    if joliet:
        sector += 4
    folders = []

    def collect(node, parent):
        node.parent = parent
        folders.append(node)
        for child in node.children:
            if child.children is not None:
                collect(child, node)
    collect(tree, None)
    for folder in folders:
        folder.sector = sector
        folder.joliet_sector = 0
        sector += 1
    if joliet:
        for folder in folders:
            folder.joliet_sector = sector
            sector += 1
    files = []

    def collect_files(node):
        for child in node.children:
            if child.children is not None:
                collect_files(child)
            elif child.link is None:
                files.append(child)
    collect_files(tree)
    for f in files:
        f.sector = sector
        sector += max(1, (len(f.data) + SECTOR - 1) // SECTOR)
    total = sector
    image = bytearray(total * SECTOR)

    def put(at_sector, data):
        image[at_sector * SECTOR:at_sector * SECTOR + len(data)] = data

    def short_name(node):
        if node.children is not None:
            return node.name.upper().encode('ascii', 'replace')[:31]
        base, _, ext = node.name.upper().rpartition('.')
        if not base:
            base, ext = ext, ''
        return (base.encode('ascii', 'replace')[:8].replace(b'?', b'_') + b'.' + ext.encode('ascii', 'replace')[:3] + b';1')

    def rr_fields(node, dot=False):
        if not rock_ridge:
            return b''
        out = b''
        if dot == 'root':
            out += susp(b'SP', b'\xbe\xef\x00')
            out += susp(b'ER', bytes([10, 0, 0, 1]) + b'RRIP_1991A')
            return out
        if dot:
            return b''
        out += susp(b'NM', b'\x00' + node.name.encode('utf-8'))
        out += susp(b'TF', bytes([0x02]) + iso_date(UNIX + 60))
        if node.link is not None:
            target = node.link.encode('utf-8')
            comps = b''
            for part in target.split(b'/'):
                comps += (bytes([4, 0]) if part == b'..' else bytes([0, len(part)]) + part)
            out += susp(b'SL', b'\x00' + comps)
        return out

    def folder_records(node, joliet_names):
        own = node.joliet_sector if joliet_names else node.sector
        parent = node.parent or node
        up = parent.joliet_sector if joliet_names else parent.sector
        recs = record(b'\0', own, SECTOR, 2, rr_fields(node, 'root' if node.parent is None else True))
        recs += record(b'\1', up, SECTOR, 2, rr_fields(node, True))
        for child in sorted(node.children, key=lambda c: c.name.upper()):
            name = child.name.encode('utf-16-be') if joliet_names else short_name(child)
            if child.children is not None:
                sec = child.joliet_sector if joliet_names else child.sector
                recs += record(name, sec, SECTOR, 2, b'' if joliet_names else rr_fields(child))
            elif child.link is not None:
                recs += record(name, 0, 0, 0, b'' if joliet_names else rr_fields(child))
            elif child.extents:  # one file in several extents (flag 0x80 on all but the last)
                at = child.sector
                for k, part in enumerate(child.extents):
                    last = k == len(child.extents) - 1
                    recs += record(name, at, part, 0 if last else 0x80, b'' if joliet_names else rr_fields(child))
                    at += part // SECTOR
            else:
                recs += record(name, child.sector, len(child.data), 0, b'' if joliet_names else rr_fields(child))
        assert len(recs) <= SECTOR
        return recs

    for folder in folders:
        put(folder.sector, folder_records(folder, False))
        if joliet:
            put(folder.joliet_sector, folder_records(folder, True))
    for f in files:
        put(f.sector, f.data)

    def descriptor(kind, joliet_names):
        d = bytearray(SECTOR)
        d[0] = kind
        d[1:6] = b'CD001'
        d[6] = 1
        ident = 'W PLUS SAMPLE'
        if joliet_names:
            d[8:40] = ' '.ljust(16).encode('utf-16-be')
            d[40:72] = ident.ljust(16).encode('utf-16-be')
            d[88:91] = b'%/E'
        else:
            d[8:40] = b' ' * 32
            d[40:72] = ident.ljust(32).encode('ascii')
        d[80:88] = both32(total)
        d[120:124] = both16(1)
        d[124:128] = both16(1)
        d[128:132] = both16(SECTOR)
        d[132:140] = both32(10)
        d[140:144] = struct.pack('<I', path_table_sector + (4 if joliet_names else 0))
        d[148:152] = struct.pack('>I', path_table_sector + 2 + (4 if joliet_names else 0))
        root_sector = tree.joliet_sector if joliet_names else tree.sector
        d[156:190] = record(b'\0', root_sector, SECTOR, 2)[:34]
        d[190:813] = b' ' * (813 - 190)
        d[881] = 1
        return bytes(d)

    put(16, descriptor(1, False))
    if joliet:
        put(17, descriptor(2, True))
    term = bytearray(SECTOR)
    term[0] = 255
    term[1:6] = b'CD001'
    term[6] = 1
    put(16 + vds - 1, bytes(term))
    # Path tables: only the root (readers walk the folders).
    root_entry = lambda sec, order: bytes([1, 0]) + struct.pack(order + 'I', sec) + struct.pack(order + 'H', 1) + b'\0\0'
    put(path_table_sector, root_entry(tree.sector, '<'))
    put(path_table_sector + 2, root_entry(tree.sector, '>'))
    if joliet:
        put(path_table_sector + 4, root_entry(tree.joliet_sector, '<'))
        put(path_table_sector + 6, root_entry(tree.joliet_sector, '>'))
    return bytes(image)


def sample_tree():
    big = content('big', 2 * SECTOR + 1000)
    return Node('', children=[
        Node('readme.txt', content('readme', 300)),
        Node('Größe ä.txt', content('umlaut', 50)),
        Node('empty.txt', b''),
        Node('docs', children=[
            Node('Long file name with spaces.markdown', content('long', 5000)),
            Node('sub', children=[Node('deep.bin', noise(3000, 7))]),
        ]),
        Node('big.bin', big, extents=[2 * SECTOR, 1000]),
    ])


def dos_stub():
    """A DOS program of 612 bytes (never run) whose code holds decoys: an ARJ mark and an LZH
    method id, which the search must skip because they lie inside the program's image."""
    image = 612
    header = struct.pack('<2sHHHHHHHHHHHHH', b'MZ', image % 512, (image + 511) // 512, 0, 2, 0, 0xFFFF,
                         0, 0xB8, 0, 0, 0, 0x1C, 0)
    code = header + b'\0' * (32 - len(header))
    code += b'\xB4\x4C\xCD\x21'  # mov ah, 4Ch; int 21h
    code += b'decoys: \x60\xEA\x30\x00 and xx-lh5- here'
    return code + b'\0' * (image - len(code))


def main():
    # LZH: every header level, stored and compressed, folders.
    lzh = b''
    lzh += lzh_level0(b'level0.txt', content('level0', 9000), b'-lh5-')
    lzh += lzh_level1(b'level1.txt', b'docs', content('level1', 20000), b'-lh6-')
    lzh += lzh_level2(b'stored.bin', b'', noise(1500, 3), b'-lh0-')
    lzh += lzh_level2(b'', b'docs/sub', b'', b'-lhd-')
    lzh += lzh_level2(b'lh7.txt', b'docs/sub', content('lh7', 70000), b'-lh7-')
    lzh += lzh_level2(b'noise.bin', b'', noise(5000, 11), b'-lh5-')
    lzh += lzh_level2(b'lh4.txt', b'', content('lh4', 3000), b'-lh4-')
    lzh += b'\0'
    write('lzh', 'sample.lzh', lzh)
    write('lzh', 'sfx.exe', dos_stub() + lzh)  # like LHA's self-extractors: a DOS program, then the archive
    # The oldest methods (LHarc 1.x, LArc): text that starts with what the window holds at the
    # start (spaces; for -lz5- runs and zeros), noise for -lh1-'s tree rebuilds (every 32768 codes).
    old = b''
    old += lzh_level0(b'lh1.txt', b' ' * 70 + content('lh1', 60000), b'-lh1-')
    old += lzh_level0(b'lh1-noise.bin', noise(80000, 21), b'-lh1-')
    old += lzh_level2(b'lh1-level2.txt', b'old', content('level2', 9000), b'-lh1-')
    old += lzh_level0(b'lzs.txt', b' ' * 40 + content('lzs', 30000), b'-lzs-')
    old += lzh_level0(b'lz5.txt', b'=' * 13 + b'\0' * 100 + bytes(range(40, 90)) + content('lz5', 30000), b'-lz5-')
    old += lzh_level0(b'lz5-noise.bin', noise(9000, 22), b'-lz5-')
    old += lzh_level0(b'lz4.txt', content('lz4', 500), b'-lz4-')
    old += b'\0'
    write('lzh', 'old-methods.lzh', old)
    # ARJ: stored, method 1 (LHA-like), method 4, a folder.
    arj = arj_archive([
        (b'docs', b'', 'dir'),
        (b'docs/stored.txt', content('stored', 700), 0),
        (b'docs/method1.txt', content('method1', 40000), 1),
        (b'method4.txt', content('method4', 30000), 4),
        (b'noise.bin', noise(4000, 5), 1),
    ])
    write('arj', 'sample.arj', arj)
    # A Windows program (make_archive_samples.py's plain.exe) with the archive after its sections.
    with open(os.path.join(OUT, 'plain.exe'), 'rb') as f:
        write('arj', 'sfx.exe', f.read() + arj)
    write('iso', 'joliet.iso', iso_image(sample_tree(), joliet=True))
    rr = sample_tree()
    rr.children.append(Node('link-to-readme', link='../readme.txt'))
    write('iso', 'rockridge.iso', iso_image(rr, rock_ridge=True))
    write('iso', 'plain.iso', iso_image(sample_tree()))
    write('iso', 'udf250-metadata.iso', udf_mapped_image(udf_mapped_files(), 'metadata'))
    write('iso', 'udf250-split.iso', udf_mapped_image(udf_mapped_files(), 'metadata', split=True))
    write('iso', 'udf201-vat.iso', udf_mapped_image(udf_mapped_files(), 'vat'))
    print('LZH, ARJ and ISO samples written to', OUT)


# ---------------------------------------------------------------- UDF with mapped partitions

def udf_crc(data):
    """CRC-CCITT of UDF's descriptor tags (polynomial 0x1021, from 0)."""
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def udf_tag(ident, body, location):
    """A descriptor: the 16-byte tag (version 3, serial 1) and its body (`body` without the tag)."""
    head = struct.pack('<HHBBHHHI', ident, 3, 0, 0, 1, udf_crc(body), len(body), location)
    head = head[:4] + bytes([sum(head[:4] + head[5:]) & 0xFF]) + head[5:]
    return head + body


def udf_entity(ident, suffix=b''):
    return b'\0' + ident.ljust(23, b'\0') + suffix.ljust(8, b'\0')


def udf_name(text):
    try:
        return b'\x08' + text.encode('latin-1')
    except UnicodeEncodeError:
        return b'\x10' + text.encode('utf-16-be')


def udf_dstring(text, size):
    raw = udf_name(text)
    return raw.ljust(size - 1, b'\0') + bytes([len(raw)])


def udf_time(unix=UNIX):
    import datetime
    t = datetime.datetime.fromtimestamp(unix, datetime.timezone.utc)
    return struct.pack('<HHBBBBBBBB', 0x1000, t.year, t.month, t.day, t.hour, t.minute, t.second, 0, 0, 0)


def long_ad(length, block, partition):
    return struct.pack('<IIH', length, block, partition) + b'\0' * 6


def udf_entry(location, file_type, size, ads, ad_type, unique, embedded=None):
    """An Extended File Entry (266): ICB tag, sizes, times, then allocation descriptors (or the
    bytes themselves, ad_type 3)."""
    icbtag = struct.pack('<IHHHBB', 0, 4, 0, 1, 0, file_type) + b'\0' * 6 + struct.pack('<H', ad_type)
    tail = embedded if ad_type == 3 else ads
    blocks = 0 if ad_type == 3 else (size + 2047) // 2048
    body = icbtag + struct.pack('<IIIHBBI', 0, 0, 0x14A5, 1, 0, 0, 0) + struct.pack('<QQQ', size, size, blocks) \
        + udf_time() * 4 + struct.pack('<II', 1, 0) + b'\0' * 16 + b'\0' * 16 \
        + udf_entity(b'*wplus tests') + struct.pack('<Q', unique) + struct.pack('<II', 0, len(tail)) + tail
    return udf_tag(266, body, location)


def udf_fid(location, characteristics, name, icb_block, icb_partition):
    raw = udf_name(name) if name else b''
    body = struct.pack('<HBB', 1, characteristics, len(raw)) + long_ad(2048, icb_block, icb_partition) \
        + struct.pack('<H', 0) + raw
    body += b'\0' * (-(16 + len(body)) % 4)
    return udf_tag(257, body, location)


def udf_mapped_image(files, kind, split=False):
    """A UDF image whose files are reached through a mapped partition: kind 'metadata' (UDF 2.50:
    the metadata file, `split` in two pieces with a gap (7-Zip reads only one piece), a mirror
    copy) or 'vat' (UDF 2.01: a virtual partition, its blocks scattered, the VAT in the image's
    last block). File data is in the physical partition."""
    P = 272  # where the physical partition starts (sectors)
    revision = 0x0250 if kind == 'metadata' else 0x0201
    # The tree: folders by path, files with their data.
    folders = {'': []}
    for path, data in files:
        parts = path.split('/')
        for k in range(1, len(parts)):
            folder = '/'.join(parts[:k])
            if folder not in folders:
                folders[folder] = []
                folders['/'.join(parts[:k - 1])].append((parts[k - 1], folder, None))
        folders['/'.join(parts[:-1])].append((parts[-1], None, data))
    # Logical blocks of the mapped partition: 0 the FSD, then per folder its entry and its FIDs'
    # blocks, per file its entry.
    logical_count = [1]
    entry_block = {}
    dir_blocks = {}

    def fid_bytes(folder):
        total = 40  # the parent's FID
        for name, _, _ in folders[folder]:
            raw = len(udf_name(name))
            total += (38 + raw + 3) & ~3
        return total

    def assign(folder):
        entry_block[('d', folder)] = logical_count[0]
        logical_count[0] += 1
        n = (fid_bytes(folder) + 2047) // 2048
        dir_blocks[folder] = logical_count[0]
        logical_count[0] += n
        for name, sub, data in folders[folder]:
            full = folder + '/' + name if folder else name
            if sub is not None:
                assign(sub)
            else:
                entry_block[('f', full)] = logical_count[0]
                logical_count[0] += 1
    assign('')
    # Physical blocks: 0 and 1 the metadata file's and its mirror's entries, then the mapped
    # partition's blocks (metadata: the file (and a gap), the mirror; vat: the virtual blocks),
    # then file data, then (vat) the VAT. 7-Zip finds an image's end from the file data.
    mapped = logical_count[0]
    data_block = 2 + (2 * mapped + (1 if split else 0) if kind == 'metadata' else mapped)
    file_data = []
    data_at = {}
    for path, data in files:
        if len(data) > 1024:
            data_at[path] = data_block + len(file_data)
            for k in range(0, len(data), 2048):
                file_data.append(data[k:k + 2048])
    logical = [b''] * logical_count[0]
    unique = [16]

    def build(folder, parent):
        me = entry_block[('d', folder)]
        fids = udf_fid(dir_blocks[folder], 0x0A, '', parent, 1)
        for name, sub, data in folders[folder]:
            full = folder + '/' + name if folder else name
            at = dir_blocks[folder] + len(fids) // 2048
            if sub is not None:
                fids += udf_fid(at, 0x02, name, entry_block[('d', sub)], 1)
                build(sub, me)
            else:
                block = entry_block[('f', full)]
                fids += udf_fid(at, 0x00, name, block, 1)
                unique[0] += 1
                if full in data_at:
                    ads = long_ad(len(data), data_at[full], 0)
                    logical[block] = udf_entry(block, 5, len(data), ads, 1, unique[0])
                else:
                    logical[block] = udf_entry(block, 5, len(data), b'', 3, unique[0], data)
        n = (len(fids) + 2047) // 2048
        for k in range(n):
            logical[dir_blocks[folder] + k] = fids[k * 2048:(k + 1) * 2048]
        ads = long_ad(len(fids), dir_blocks[folder], 1)
        logical[me] = udf_entry(me, 4, len(fids), ads, 1, 0 if folder == '' else unique[0] + 1000)
    build('', entry_block[('d', '')])
    root = entry_block[('d', '')]
    logical[0] = udf_tag(256, udf_time() + struct.pack('<HHIIII', 3, 3, 1, 1, 0, 0)
                         + b'\0' + b'OSTA Compressed Unicode'.ljust(63, b'\0') + udf_dstring('WPLUS UDF', 128)
                         + b'\0' + b'OSTA Compressed Unicode'.ljust(63, b'\0') + udf_dstring('WPLUS', 32)
                         + b'\0' * 64 + long_ad(2048, root, 1)
                         + udf_entity(b'*OSTA UDF Compliant', struct.pack('<HB', revision, 3)) + b'\0' * 64, 0)
    logical = [b.ljust(2048, b'\0') for b in logical]

    maps = struct.pack('<BBHH', 1, 6, 1, 0)
    physical = [b'', b'']
    if kind == 'metadata':
        # The metadata file in two pieces with a gap between them, then the mirror's copy.
        first = len(logical) // 2 + 1 if split else len(logical)
        a_at = len(physical)
        physical += logical[:first]
        if split:
            physical.append(b'')  # the gap
        b_at = len(physical)
        physical += logical[first:]
        m_at = len(physical)
        physical += logical
        size = len(logical) * 2048
        ads = struct.pack('<II', first * 2048, a_at)
        if split:
            ads += struct.pack('<II', (len(logical) - first) * 2048, b_at)
        physical[0] = udf_entry(0, 250, size, ads, 0, 0)
        physical[1] = udf_entry(1, 251, size, struct.pack('<II', size, m_at), 0, 0)
        assert len(physical) == data_block
        physical += file_data
        maps += struct.pack('<BBH', 2, 64, 0) + udf_entity(b'*UDF Metadata Partition', struct.pack('<H', revision)) \
            + struct.pack('<HHIIIIHB', 1, 0, 0, 1, 0xFFFFFFFF, 32, 1, 0) + b'\0' * 5
    else:
        # Virtual blocks in reverse order, then the data; the VAT (type 248) in the last block.
        start = len(physical)
        physical += list(reversed(logical))
        assert len(physical) == data_block
        physical += file_data
        table = [start + len(logical) - 1 - k for k in range(len(logical))]
        vat = struct.pack('<HH', 152, 0) + udf_dstring('WPLUS UDF', 128) \
            + struct.pack('<IIIHHHH', 0xFFFFFFFF, len(files), len(folders), revision, revision, revision, 0) \
            + b''.join(struct.pack('<I', t) for t in table)
        vat_block = len(physical)
        physical.append(udf_entry(vat_block, 248, len(vat), b'', 3, 0, vat))
        maps += struct.pack('<BBH', 2, 64, 0) + udf_entity(b'*UDF Virtual Partition', struct.pack('<H', revision)) \
            + struct.pack('<HH', 1, 0) + b'\0' * 24
    physical = [b.ljust(2048, b'\0') for b in physical]

    def descriptor(ident, body, sector):
        return udf_tag(ident, body, sector).ljust(2048, b'\0')
    sectors = [b'\0' * 2048] * P
    for k, ident in enumerate((b'BEA01', b'NSR03', b'TEA01')):
        sectors[16 + k] = (b'\0' + ident + b'\x01').ljust(2048, b'\0')
    charset = b'\0' + b'OSTA Compressed Unicode'.ljust(63, b'\0')
    pvd = struct.pack('<II', 0, 0) + udf_dstring('WPLUS UDF', 32) + struct.pack('<HHHHII', 1, 1, 2, 2, 1, 1) \
        + udf_dstring('WPLUS SET', 128) + charset + charset + b'\0' * 16 + udf_entity(b'*wplus tests') \
        + udf_time() + udf_entity(b'*wplus tests') + b'\0' * 64 + struct.pack('<IH', 0, 0) + b'\0' * 22
    pd = struct.pack('<IHH', 1, 1, 0) + udf_entity(b'+NSR03') + b'\0' * 128 \
        + struct.pack('<III', 1, P, len(physical)) + udf_entity(b'*wplus tests') + b'\0' * 128 + b'\0' * 156
    lvd = struct.pack('<I', 2) + charset + udf_dstring('WPLUS UDF', 128) + struct.pack('<I', 2048) \
        + udf_entity(b'*OSTA UDF Compliant', struct.pack('<HB', revision, 3)) + long_ad(2048, 0, 1) \
        + struct.pack('<II', len(maps), 2) + udf_entity(b'*wplus tests') + b'\0' * 128 \
        + struct.pack('<II', 2048, 64) + maps
    lvid = udf_time() + struct.pack('<I', 1) + b'\0' * 8 + b'\0' * 32 + struct.pack('<II', 1, 46) \
        + struct.pack('<II', 0, len(physical)) + udf_entity(b'*wplus tests') + struct.pack('<IIHHH', len(files), len(folders), revision, revision, revision)
    sectors[32] = descriptor(1, pvd, 32)
    sectors[33] = descriptor(5, pd, 33)
    sectors[34] = descriptor(6, lvd, 34)
    sectors[35] = descriptor(8, b'', 35)
    sectors[64] = descriptor(9, lvid, 64)
    sectors[65] = descriptor(8, b'', 65)
    sectors[256] = descriptor(2, struct.pack('<IIII', 16 * 2048, 32, 16 * 2048, 48), 256)
    for k in range(4):
        sectors[48 + k] = sectors[32 + k][:12] + struct.pack('<I', 48 + k) + sectors[32 + k][16:]
        # the reserve copy: same descriptors, their own location (checksum fixed below)
        head = bytearray(sectors[48 + k][:16])
        head[4] = sum(head[:4] + head[5:16]) & 0xFF
        sectors[48 + k] = bytes(head) + sectors[48 + k][16:]
    image = b''.join(sectors) + b''.join(physical)
    if kind == 'metadata':  # a closed disc: the anchor also in its last sector
        last = len(image) // 2048
        image += descriptor(2, struct.pack('<IIII', 16 * 2048, 32, 16 * 2048, 48), last)
    return image


def udf_mapped_files():
    many = [('many/file %02d.txt' % k, content('many%d' % k, 30 + k * 7)) for k in range(80)]
    return udf_files() + many


def udf_samples():
    """UDF images by Windows' IMAPI2 (make_udf_samples.ps1): the files of udf_files()."""
    import subprocess
    import sys
    import tempfile
    if sys.platform != 'win32':
        raise SystemExit('--udf needs Windows (IMAPI2)')
    script = os.path.join(ROOT, 'tools', 'testassets', 'make_udf_samples.ps1')
    with tempfile.TemporaryDirectory(prefix='wplus-udf-') as source:
        for path, data in udf_files():
            full = os.path.join(source, *path.split('/'))
            os.makedirs(os.path.dirname(full), exist_ok=True)
            with open(full, 'wb') as f:
                f.write(data)
            os.utime(full, (UNIX, UNIX))
        os.makedirs(os.path.join(OUT, 'iso'), exist_ok=True)
        for name, systems, revision in (('udf.iso', 7, 0), ('udf-only.iso', 4, 0), ('udf250-imapi.iso', 4, 0x250)):
            subprocess.run(['powershell', '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', script,
                            '-Source', source, '-Out', os.path.join(OUT, 'iso', name), '-FileSystems', str(systems),
                            '-UdfRevision', str(revision)], check=True, timeout=300)
    print('UDF samples written to', os.path.join(OUT, 'iso'))


def udf_files():
    return [
        ('readme.txt', content('readme', 300)),
        ('Größe ä.txt', content('umlaut', 50)),
        ('empty.txt', b''),
        ('sources/install.wim', content('wim', 300000)),
        ('sources/sub folder/deep.bin', noise(3000, 7)),
        ('boot/fonts/font.ttf', content('font', 10000)),
    ]


if __name__ == '__main__':
    import sys
    if '--udf' in sys.argv:
        udf_samples()
    else:
        main()
