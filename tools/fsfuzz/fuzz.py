# rozOS fs fuzz (tools/fsfuzz/run.sh): images damaged at random, run through ./harness
import os, random, subprocess, sys, shutil
seed_fs = [('ext2','s_ext2_1024.img'),('ext2','s_ext2_4096.img'),('fat','s_fat16.img'),('fat','s_fat32.img'),('exfat','s_exfat.img'),('ntfs','s_ntfs.img'),
           ('iso9660','s_iso_rr.img'),('iso9660','s_iso_joliet.img')]
INTEREST = [0,1,2,0x7f,0x80,0xff,0xffff,0x7fffffff,0xffffffff,0x80000000,0x10000,4096,65536]
def mutate(b, rnd, skip=0):
    n = rnd.randint(1, 24); L = len(b)
    for _ in range(n):
        q = rnd.random(); off = skip + rnd.randrange(0, 8192) if q < 0.5 else (rnd.randrange(skip, min(L, 262144)) if q < 0.85 else rnd.randrange(0, L))
        k = rnd.random()
        if k < 0.35: b[off] ^= 1 << rnd.randrange(8)
        elif k < 0.6: b[off] = rnd.randrange(256)
        else:
            v = rnd.choice(INTEREST) if rnd.random() < 0.7 else rnd.getrandbits(32)
            w = rnd.choice([1,2,4])
            for i in range(w):
                if off + i < L: b[off+i] = (v >> (8*i)) & 0xff
def run(h, fs, path, mode):
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=0:abort_on_error=0', UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1', FZ_TIMEOUT='5')
    p = subprocess.run([h, fs, path, mode], capture_output=True, text=True, env=env, timeout=20)
    out = p.stdout + p.stderr
    if p.returncode == 3 or 'HANG' in out: return 'hang', out
    if 'ERROR: AddressSanitizer' in out or 'runtime error' in out or p.returncode not in (0,): return 'crash', out
    return ('mount_fail' if out.startswith('mount') else 'ok'), out
def main(idx, iters, harnesses):
    fs, seed = seed_fs[idx]; rnd = random.Random(int(os.environ.get("FZ_SEED", "1000")) + idx)
    base = open(seed,'rb').read(); stats = {h:{} for h in harnesses}
    os.makedirs('crash', exist_ok=True); os.makedirs('/tmp/fz', exist_ok=True)
    for it in range(iters):
        b = bytearray(base); mutate(b, rnd, 32768 if fs == 'iso9660' else 0)   # the first 32 KiB of an ISO are unused
        path = '/tmp/fz/w%d.img' % idx; open(path,'wb').write(b)
        mode = 'w' if fs not in ('ntfs', 'iso9660') and it % 2 else 'r'
        for h in harnesses:
            r, out = run(h, fs, path, mode)
            stats[h][r] = stats[h].get(r, 0) + 1
            if r in ('crash','hang') and h.endswith('harness'):
                tag = 'crash/%s_%d_%d' % (fs, idx, it)
                shutil.copy(path, tag + '.img'); open(tag + '.txt','w').write(mode + '\n' + out[-6000:])
    print(seed, stats, flush=True)
if __name__ == '__main__':
    main(int(sys.argv[1]), int(sys.argv[2]), sys.argv[3:])
