"""Drive direct MeshCore through the raw controller and a fake companion."""
import os
from pathlib import Path
from struct import pack
import subprocess
import tempfile
from uuid import UUID

APP = Path(__file__).resolve().parents[1]
FW = Path(os.environ.get('UV5R_FW', APP.parents[2] / 'Open-UV5R-Mini')).resolve()
SERVICE, TO, FROM = [UUID(x).bytes[::-1] for x in ('6e400001-b5a3-f393-e0a9-e50e24dcca9e', '6e400002-b5a3-f393-e0a9-e50e24dcca9e', '6e400003-b5a3-f393-e0a9-e50e24dcca9e')]
ADDR = bytes.fromhex('ac1234567890')

def run(exe, framing=None):
    proc = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                            env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0', UBSAN_OPTIONS='halt_on_error=1'))
    frames, raw = [], bytearray()
    def cmd(s):
        proc.stdin.write(s+'\n'); proc.stdin.flush(); lines = []
        for line in proc.stdout:
            line = line.strip()
            if line == '.': return lines
            if line.startswith('out '):
                _, handle, first, payload = line.split()
                assert handle == '1' and (first == '1') == (not raw)
                raw.extend(bytes.fromhex(payload))
                if len(raw) == 4 + int.from_bytes(raw[:2], 'little'):
                    assert raw[2:4] == b'\x04\0'; frames.append(bytes(raw[4:])); raw.clear()
            else: lines.append(line)
        raise AssertionError('host exited: '+s)
    def tick(n=2): cmd(f'T {n}')
    def key(k): cmd('K '+k); tick()
    def expect(b):
        assert frames and frames.pop(0) == b, (frames, b)
    def att(b):
        f = pack('<HH',len(b),4)+b
        for i in range(0,len(f),27): cmd(f'A 1 {int(i==0)} '+f[i:i+27].hex())
        tick()
    def notify(b): att(b'\x1b\x11\x00'+b)
    tick(); key('MENU')
    cmd('R '+ADDR.hex()+'00020106020a001107'+SERVICE.hex())
    cmd('R '+ADDR.hex()+'0411094d657368436f72652d54313030302d45'); tick()
    assert cmd('N') == ['scan 1 T1000-E']
    result = cmd('K MENU'); assert any('connect' in x for x in result), (result, cmd('Q'))
    pictures = os.environ.get('MESHCORE_SCREENS') if framing is None else None
    def handshake(suffix=0, reordered=False):
        cmd('E 3e13010001000001'+ADDR[::-1].hex()+'2400000090010000'); tick()
        assert not frames
        cmd('F 2'); tick()
        def lcd():
            return tuple(map(int, cmd("J")[0].split()[1:]))
        before = lcd()
        tick(100)
        assert lcd() == before, ("PIN redraws in one idle second", lcd()[0] - before[0])
        for digit in '001234': key(digit)
        assert lcd() == (before[0], before[1] + 6), ("only the masked PIN row should change", before, lcd())
        if pictures: cmd('W '+str(Path(pictures)/'pin.ppm'))
        key('MENU'); assert cmd('F 1') == ['mock 1 1235']
        assert lcd()[0] == before[0] + 1  # switch once to Pairing...
        assert cmd('Z') == ['pin 0 0 0']
        assert not frames
        cmd('F 3'); tick(); expect(bytes.fromhex('020502'))
        mtu = {'exact': 179, 'split': 179, 'contact_exact': 151, 'contact_split': 150}.get(framing, 247)
        att(pack('<BH',3,mtu)); expect(bytes.fromhex('060100ffff0028')+SERVICE)
        att(bytes.fromhex('070c001b00'))
        expect(pack('<BHHH',8,12,27,0x2803))
        att(pack('<BBHBH',9,21,13,8,14)+TO)
        expect(pack('<BHHH',8,14,27,0x2803))
        att(pack('<BBHBH',9,21,16,16,17)+FROM)
        expect(pack('<BHHH',8,17,27,0x2803))
        att(bytes.fromhex('010811000a'))
        expect(bytes.fromhex('0412001b00'))
        att(bytes.fromhex('050112000229'))
        expect(bytes.fromhex('1212000100')); att(b'\x13')
        expect(bytes.fromhex('120e00')+b'\x01'+bytes(7)+b'UV5R Mini')
        att(b'\x13'); notify(b'\x05'+bytes(3)+b'ABCDEF'+bytes(25)+bytes([suffix])+bytes(22)+b'T1000-E')
        expect(bytes.fromhex('120e0004')); att(b'\x13'); notify(b'\x02')
        contact = b'\x03'+bytes.fromhex('11223344abcd').ljust(32,b'\0')+b'\x01'+bytes(66)+b'Hill'.ljust(32,b'\0')+pack('<I',1725022800)+bytes(12)
        if reordered:
            notify(contact[:1] + bytes.fromhex('AABBCCDDEEFF') + contact[7:])
        if framing == 'contact_exact':
            # Two complete 148-byte contacts at the ATT limit, followed by end.
            notify(contact)
            assert cmd('Q')[0].startswith('direct 1 0 4 1 0 0')
            second = contact[:1] + bytes.fromhex('AABBCCDDEEFF') + contact[7:]
            notify(second)
            assert cmd('Q')[0].startswith('direct 1 0 4 2 0 0')
        elif framing == 'contact_split':
            # The trailing lastmod byte is binary data, not a waiting-message push.
            contact = contact[:-1] + b'\x83'
            notify(contact[:147]); assert cmd('Q')[0].startswith('direct 1 0 4 0 0 0')
            notify(contact[147:]); assert cmd('Q')[0].startswith('direct 1 0 4 1 0 0')
        else:
            notify(contact)
        notify(b'\x04')
        expect(bytes.fromhex('120e0005')); att(b'\x13'); notify(b'\x09'+pack('<I',1725022800))
        return mtu
    mtu = handshake()
    if framing in ('contact_exact', 'contact_split'):
        assert cmd('Q')[0].startswith('direct 2 0 0 ' + ('2' if framing == 'contact_exact' else '1'))
        assert not frames  # no inbox command before MENU
        key('MENU'); assert not frames and 'MTU TOO SMALL' in cmd('Q')[0]
        proc.stdin.close(); proc.wait(timeout=5); assert proc.returncode == 0
        return
    assert cmd('Q')[0].startswith('direct 2 0 0 1 0 0') and not frames
    if pictures: cmd('W '+str(Path(pictures)/'confirm.ppm'))
    tick(100); assert not frames # inbox must not be consumed before confirmation
    key('MENU'); expect(bytes.fromhex('120e000a')); att(b'\x13')
    notify(b'\x08'+bytes(7)+b'hello'); expect(bytes.fromhex('120e000a')); att(b'\x13'); notify(b'\x0a')
    assert cmd('?')[0].startswith('3 0 1 1 hello|')
    if framing == 'idle':
        tick(36000)
        assert not frames and cmd('Q')[0].startswith('direct 3 0 0 '), (frames, cmd('Q'))
        notify(bytes([0x83])); expect(bytes.fromhex('120e000a')); att(bytes([19]))
        tick(1600)
        assert not frames and cmd('Q')[0].startswith('direct 3 '), cmd('Q')
        notify(bytes([8])+bytes(7)+b'late')
        assert 'message late' in cmd('Y')
        expect(bytes.fromhex('120e000a')); att(bytes([19])); notify(bytes([10]))
        key('9'); expect(bytes.fromhex('120e000a')); att(bytes([19]))
        tick(1600)
        key('9'); expect(bytes.fromhex('120e000a')); att(bytes([19])); notify(bytes([10]))
        assert not frames and cmd('Q')[0].startswith('direct 3 0 0 '), cmd('Q')
        proc.stdin.close(); proc.wait(timeout=5); assert proc.returncode == 0
        return
    if framing in ('old_empty', 'old_message'):
        key('9'); expect(bytes.fromhex('120e000a')); att(bytes([19])); tick(1600)
        key('9'); expect(bytes.fromhex('120e000a')); att(bytes([19]))
        text = bytes([8])+bytes(7)+b'recovered'
        empty = bytes([10])
        if framing == 'old_empty':
            notify(empty); assert not frames
            notify(text)
        else:
            notify(text)
        expect(bytes.fromhex('120e000a')); att(bytes([19]))
        if framing == 'old_message':
            notify(empty)
            notify(bytes([8])+bytes(7)+b'another')
            expect(bytes.fromhex('120e000a')); att(bytes([19]))
            assert 'message another' in cmd('Y')
        notify(empty)
        assert cmd('Y').count('message recovered') == 1 and not frames
        proc.stdin.close(); proc.wait(timeout=5); assert proc.returncode == 0
        return
    if framing == 'write_timeout':
        key('9'); expect(bytes.fromhex('120e000a'))
        tick(1100)
        assert not frames and 'INBOX WRITE TIMEOUT' in cmd('Q')[0]
        proc.stdin.close(); proc.wait(timeout=5); assert proc.returncode == 0
        return
    if framing == 'loss':
        notify(bytes([0x83])); expect(bytes.fromhex('120e000a')); att(bytes([19]))
        notify(bytes.fromhex('0711223344abcd') + bytes(6) + b'secret')
        expect(bytes.fromhex('120e000a')); att(bytes([19])); notify(bytes([10]))
        assert 'message secret' in cmd('Y')
        cmd('E 050400010008'); cmd('F 0'); tick()
        assert 'LINK TIMEOUT' in cmd('Q')[0], cmd('Q')
        assert any('connect' in x for x in cmd('K MENU'))
        assert cmd('Z') == ['pin 0 0 0'] and not frames
        handshake(reordered=True)
        assert not frames and cmd('Q')[0].startswith('direct 2 0 0 2 2 0'), cmd('Q')
        key('MENU'); expect(bytes.fromhex('120e000a')); att(bytes([19])); notify(bytes([10]))
        assert cmd('?')[0].startswith('3 0 2 1 hello|')
        key('2'); key('DOWN'); key('MENU')
        assert cmd('?')[0].startswith('3 257 2 1 secret|'), cmd('?')
        cmd('E 050400010013'); cmd('F 0'); tick(); key('MENU')
        handshake(suffix=1)  # same prefix and address, different full node key
        assert not frames and not cmd('Y')
        proc.stdin.close(); proc.wait(timeout=5); assert proc.returncode == 0
        return
    if framing == 'pending':
        key('9'); expect(bytes.fromhex('120e000a')); att(bytes([19])); tick(1600)
    key('1'); key('HASH'); key('1'); key('2'); key('MENU')
    assert frames and frames[0][:6] == bytes.fromhex('120e00030000'); frames.pop(0)
    if framing == 'pending':
        att(bytes([19])); notify(bytes([8])+bytes(7)+b'delayed')
        assert 'message delayed' in cmd('Y')
        tick(1600)
        assert not frames and 'SEND UNKNOWN' in cmd('Q')[0]
        key('MENU'); handshake()
        assert not frames and cmd('Q')[0].startswith('direct 2 0 0 1 2 0'), cmd('Q')
        key('MENU'); expect(bytes.fromhex('120e000a')); att(bytes([19])); notify(bytes([10]))
        assert not frames
        proc.stdin.close(); proc.wait(timeout=5); assert proc.returncode == 0
        return
    att(b'\x13'); notify(b'\x00'); assert ' 1 2 0 NODE ACCEPTED' in cmd('Q')[0]
    expect(bytes.fromhex('120e000a')); att(b'\x13'); notify(b'\x0a')
    key('2'); key('MENU'); key('1'); key('HASH'); key('3'); key('4'); key('MENU')
    assert frames and frames[0][:6] == bytes.fromhex('120e00020000')
    assert frames.pop(0)[10:16] == bytes.fromhex('11223344abcd')
    att(b'\x13'); notify(b'\x06' + bytes(9))
    assert ' 1 3 0 NODE ACCEPTED' in cmd('Q')[0]
    expect(bytes.fromhex('120e000a')); att(b'\x13'); notify(b'\x0a')
    if framing:
        notify(b'\x83'); expect(bytes.fromhex('120e000a')); att(b'\x13')
        text_len = 192 if framing == 'split' else 168
        msg = b'\x08' + bytes(7) + b'A' * text_len
        cap = mtu - 3
        notify(msg[:cap]); assert not frames
        # A message-waiting push cannot consume the buffered first chunk.
        notify(b'\x83'); assert not frames
        if framing == 'exact':
            assert ' 1 3 0 ' in cmd('Q')[0]
            tick(25)
        else:
            notify(msg[cap:])
        assert ' 1 4 0 ' in cmd('Q')[0]
        assert 'message ' + 'A' * text_len in cmd('Y')
        expect(bytes.fromhex('120e000a'))
    else:
        cmd('F 4'); tick(); assert 'SECURITY LOST' in cmd('Q')[0]
    proc.stdin.close(); proc.wait(timeout=5); assert proc.returncode == 0

def failures(exe):
    for outcome in ('failed', 'timeout', 'cancel'):
        proc = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                                env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0', UBSAN_OPTIONS='halt_on_error=1'))
        def cmd(s):
            proc.stdin.write(s+'\n'); proc.stdin.flush(); lines = []
            for line in proc.stdout:
                line = line.strip()
                if line == '.': return lines
                lines.append(line)
            raise AssertionError('host exited: '+s)
        cmd('T 1'); cmd('K MENU'); cmd('R '+ADDR.hex()+'000201061107'+SERVICE.hex()); cmd('T 2')
        cmd('K MENU'); cmd('E 3e13010001000001'+ADDR[::-1].hex()+'2400000090010000'); cmd('T 2')
        cmd('F 2')
        if outcome != 'failed': cmd('K 0'); cmd('K 0'); cmd('K 1')
        if outcome == 'failed':
            for digit in '999999': cmd('K '+digit)
            cmd('K MENU'); cmd('F 4'); cmd('T 2')
        elif outcome == 'timeout': cmd('T 6005')
        else: cmd('K EXIT')
        assert cmd('Z') == ['pin 0 0 0']
        expected = {'failed': 'PAIR FAILED', 'timeout': 'PAIR TIMEOUT', 'cancel': 'PAIR CANCELLED'}[outcome]
        assert expected in cmd('Q')[0]
        proc.stdin.close(); proc.wait(timeout=5); assert proc.returncode == 0

if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as d:
        exe = Path(d)/'host'
        subprocess.run(['gcc','-std=c11','-g','-O1','-Wall','-Wextra','-Wno-attributes','-Wno-unused-variable','-DREMOTE_ENABLE=0','-DDIRECT_TEST','-DAPPFILE="direct_host.h"', '-I'+str(APP/'tests'),'-Itests','-Itests/stubs','-Isrc','-o',str(exe),'tests/bitchat_host.c','src/driver/crypt.c',*(str(Path('src/ui')/(x+'.c')) for x in ('helper','font','userfont','icons','status','textentry') if (FW/'src/ui'/(x+'.c')).exists()),'-fsanitize=address,undefined','-fno-omit-frame-pointer'],cwd=FW,check=True)
        run(exe, framing='idle')
        run(exe, framing='loss')
        run(exe, framing='old_empty')
        run(exe, framing='old_message')
        run(exe, framing='write_timeout')
        run(exe, framing='pending')
        run(exe)
        run(exe, framing='exact')
        run(exe, framing='split')
        run(exe, framing='contact_exact')
        run(exe, framing='contact_split')
        failures(exe)
    print('PASS: PIN redraws, discovery, confirmation, inbox alerts, late replies, sends, link loss and retry')
