#!/usr/bin/env python3
# rozOS — QEMU-তে systest (আর চাইলে rozbench) চালানো, ফল দেখে exit code (ধাপ ৩৭প)
#
#   python3 tools/qemu-test.py                 rozos-disk.img-এর ওপর (একটা qcow2 overlay — আসল ছবি বদলায় না)
#   python3 tools/qemu-test.py --bench         systest-এর পরে rozbench -q
#   python3 tools/qemu-test.py --smp 4 --kvm   ৪ কোর, KVM দিয়ে (WSL/Linux-এ /dev/kvm থাকলে)
#   python3 tools/qemu-test.py --cmd "uname -a" --cmd "ifconfig"    নিজের কমান্ডও
#
# serial লাইনে rozOS-এর shell ("root@rozos") আসা পর্যন্ত অপেক্ষা, তারপর কমান্ড পাঠায়। systest-এর শেষ লাইন
# "systest: N passed, M failed" — M > 0 হলে exit 1। পুরো লেখা tools/qemu-test.log-এ। দরকার: qemu-system-x86_64,
# qemu-img (Ubuntu/WSL: sudo apt install qemu-system-x86 qemu-utils)।
import argparse, os, re, select, subprocess, sys, time

ROOT = os.path.normpath(os.path.join(os.path.dirname(__file__), '..'))
ANSI = re.compile(rb'\x1b\[[0-9;]*[A-Za-z]')


def main():
    ap = argparse.ArgumentParser(description='run rozOS systest in QEMU')
    ap.add_argument('--img', default=os.path.join(ROOT, 'rozos-disk.img'))
    ap.add_argument('--smp', type=int, default=2)
    ap.add_argument('--mem', default='2G')
    ap.add_argument('--kvm', action='store_true')
    ap.add_argument('--virtio', action='store_true', help='virtio disk, network and screen instead of AHCI, e1000e and VGA')
    ap.add_argument('--bench', action='store_true', help='also run rozbench -q')
    ap.add_argument('--no-systest', action='store_true')
    ap.add_argument('--cmd', action='append', default=[], help='extra shell command (more than once is fine)')
    ap.add_argument('--timeout', type=int, default=600, help='seconds for everything')
    a = ap.parse_args()

    if not os.path.exists(a.img):
        sys.exit('no disk image %s - run: make CROSS= && make CROSS= disk-update' % a.img)
    ov = os.path.join(ROOT, 'build', 'qemu-test.qcow2')
    os.makedirs(os.path.dirname(ov), exist_ok=True)
    if os.path.exists(ov):
        os.unlink(ov)
    subprocess.run(['qemu-img', 'create', '-q', '-f', 'qcow2', '-b', os.path.abspath(a.img), '-F', 'raw', ov], check=True)
    qemu = ['qemu-system-x86_64', '-M', 'q35', '-m', a.mem, '-smp', str(a.smp),
            '-drive', 'file=%s,format=qcow2,%s,media=disk' % (ov, 'if=virtio' if a.virtio else 'index=0'),
            '-netdev', 'user,id=n0', '-device', '%s,netdev=n0' % ('virtio-net-pci' if a.virtio else 'e1000e'),
            '-boot', 'c', '-display', 'none', '-serial', 'stdio', '-monitor', 'none']
    if a.virtio:                                     # ধাপ ৪২aw
        qemu += ['-vga', 'none', '-device', 'virtio-vga']
    if a.kvm:
        qemu += ['-enable-kvm', '-cpu', 'host']
    log = open(os.path.join(ROOT, 'tools', 'qemu-test.log'), 'wb')
    p = subprocess.Popen(qemu, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    deadline = time.time() + a.timeout
    seen = b''

    def read_until(pat, secs):
        nonlocal seen
        end = min(deadline, time.time() + secs)
        rx = re.compile(pat)
        while time.time() < end:
            r, _, _ = select.select([p.stdout], [], [], 0.5)
            if r:
                d = os.read(p.stdout.fileno(), 65536)
                if not d:
                    return None
                log.write(d)
                log.flush()
                seen += ANSI.sub(b'', d)
                m = rx.search(seen)
                if m:
                    seen = seen[m.end():]
                    return m
        return None

    def send(line):
        for ch in (line + '\n').encode():
            p.stdin.write(bytes([ch]))
            p.stdin.flush()
            time.sleep(0.005)

    rc = 0
    try:
        print('booting rozOS in QEMU (%d cores%s)...' % (a.smp, ', KVM' if a.kvm else ''))
        if not read_until(rb'root@rozos[^\n]*\$ ?$|root@rozos', 240):
            print('FAILED: no shell prompt on the serial line (see tools/qemu-test.log)')
            return 2
        time.sleep(2)
        send('uname -a')
        m = read_until(rb'rozOS [^\r\n]*', 20)
        if m:
            print(m.group(0).decode(errors='replace'))
        if not a.no_systest:
            send('systest')
            m = read_until(rb'systest: (\d+) passed, (\d+) failed', 900)
            if not m:
                print('FAILED: systest did not finish')
                rc = 2
            else:
                ok, bad = int(m.group(1)), int(m.group(2))
                print('systest: %d passed, %d failed' % (ok, bad))
                if bad:
                    rc = 1
                    for l in open(os.path.join(ROOT, 'tools', 'qemu-test.log'), 'rb').read().splitlines():
                        if b'[FAIL' in l or b'[fail' in l:
                            print('  ' + ANSI.sub(b'', l).decode(errors='replace'))
        if a.bench:
            send('rozbench -q')
            m = read_until(rb'(rozbench - [\s\S]*?rozbench: done)', 300)
            print(m.group(1).decode(errors='replace') if m else 'rozbench did not finish')
        for c in a.cmd:
            send(c + '; echo __rozos_done__')
            m = read_until(rb'([\s\S]*?)__rozos_done__\s', 120)
            m = read_until(rb'([\s\S]*?)__rozos_done__', 120) or m
            print('$ ' + c)
            print(m.group(1).decode(errors='replace').strip() if m else '(no answer)')
    finally:
        p.kill()
        p.wait()
        log.close()
        if os.path.exists(ov):
            os.unlink(ov)
    return rc


if __name__ == '__main__':
    sys.exit(main())
