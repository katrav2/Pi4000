#!/usr/bin/env python3
"""Pi4000 v1.85 (issue #60): Bluetooth LE against somebody else's Bluetooth.
The real bm_bt.c (host.c) talks to the controller chip and to a made-up Xbox
controller of Google's Bumble (pip install bumble). Run: ./run.sh
SPDX-License-Identifier: GPL-2.0-only"""
import asyncio, os, socket, sys, tempfile
from bumble import hci
from bumble.controller import Controller
from bumble.link import LocalLink
from bumble.host import Host
from bumble.device import Device
from bumble.core import AdvertisingData, UUID
from bumble.gatt import Service, Characteristic, CharacteristicValue, Descriptor
from bumble.pairing import PairingConfig, PairingDelegate
from bumble.keys import MemoryKeyStore
from bumble.transport.common import AsyncPipeSink, PacketParser
from bumble.hci import Address

# an Xbox Series controller's report map (model 1914)
MAP = bytes.fromhex(
 "05010905a101850109 01a10009300931150027ffff0000950275108102c0"
 "0901a100093209 35150027ffff0000950275108102c0"
 "050209c5150026ff039501750a81021500250075069501 8103"
 "050209c4150026ff039501750a81021500250075069501 8103"
 "05010939150125083500463b0166140075049501814275049501150025003500450065008103"
 "05091901290f15002501750195 0f8102150025007501950181 03"
 "050c0ab200150025019501750181021500250075079501 8103"
 "050f0921850 3a102099715002501750495019102150025007504950191030970150025647508950491020950660110550e150026ff0075089501910209a7150026ff007508950191026500550 0097c150026ff00750895019102c0"
 "c0".replace(" ", ""))
fails = 0
def check(ok, what):
    global fails
    print(("ok   " if ok else "!!   ") + what, flush=True)
    fails += not ok

class Link(LocalLink):
    """Bumble's takes every LE side to have a random address; the Pi has not"""
    def __init__(self): super().__init__(); self.names = {}
    def send_acl_data(self, sender, dest, transport, data):
        to = self.find_le_controller(dest)
        me = next((c.self_address for c in sender.le_connections.values() if c.peer_address == dest), None)
        if to and me: asyncio.get_running_loop().call_soon(lambda: to.on_link_acl_data(me, transport, data))

class Radio:
    """our side's chip: Bumble's, and the classic search it does not have"""
    def __init__(self, link):
        self.a, self.b = socket.socketpair()
        self.a.setblocking(False)
        self.chip = Controller('pi', host_sink=self, link=link, public_address='DC:A6:32:11:22:33')
        self.sent = []; self.told = set(); self.active = 0; self.names = {}
        self.chip.le_features = hci.LeFeatureMask(self.chip.le_features & ~hci.LeFeatureMask.LE_EXTENDED_ADVERTISING)      # as the Pi's: Bluetooth 4
    def on_packet(self, p):
        p = bytes(p)
        if p[:2] == b'\x04\x3e' and p[3] == 2:            # advertising: what Bumble leaves out - names in the answer only, each one once
            ev, a = p[5], p[7:13]
            if (ev, a) in self.told or (ev == 4 and not self.active): return
            self.told.add((ev, a))
            if ev == 4: n = self.names.get(a, b''); p = p[:13] + bytes([len(n)]) + n + p[-1:]; p = p[:2] + bytes([len(p) - 3]) + p[3:]
        if '-vv' in sys.argv: print('   <', bytes(p).hex())
        if p[0] == 2 and len(p) > 32:                       # over the air in pieces of 27 bytes
            d = p[5:]
            for o in range(0, len(d), 27):
                k = d[o:o+27]; self.a.send(bytes([2, p[1], p[2] & 15 | (0x10 if o else 0x20), len(k), 0]) + k)
            return
        try: self.a.send(bytes(p))
        except OSError: pass
    async def run(self):
        loop = asyncio.get_running_loop(); buf = b''
        while True:
            try: d = await loop.sock_recv(self.a, 4096)
            except OSError: return
            if not d: return
            buf += d
            while True:
                if len(buf) < 4: break
                n = 4 + buf[3] if buf[0] == 1 else 5 + buf[3] + 256 * buf[4] if len(buf) >= 5 else 9999
                if len(buf) < n: break
                p, buf = buf[:n], buf[n:]
                op = p[1] | p[2] << 8 if p[0] == 1 else 0
                self.sent.append((op, p))
                if '-vv' in sys.argv: print('   >', p.hex())
                if op == 0x200b: self.active = p[4]
                if op == 0x200c: self.told.clear()
                if op == 0x200e:
                    self.chip.pending_le_connection = None
                    self.on_packet(bytes([4, 0x0e, 4, 1, 0x0e, 0x20, 0])); self.on_packet(bytes([4, 0x3e, 19, 1, 2]) + bytes(17))
                elif op == 0x0401:
                    self.on_packet(bytes([4, 0x0f, 4, 0, 1, 1, 4])); loop.call_later(.3, self.on_packet, bytes([4, 1, 1, 0]))
                elif op in (0x0402, 0x0c45, 0x0c12, 0x0c6d, 0x080f):
                    self.on_packet(bytes([4, 0x0e, 4, 1, p[1], p[2], 0]))
                else:
                    self.chip.on_packet(p)

class Pad:
    pi = 'DC:A6:32:11:22:33'
    def __init__(self, link, addr, name, sc, hides=False, irk=None):
        self.hides, self.irk = hides, irk
        self.name, self.addr = name, addr
        self.chip = Controller('pad' + addr[-2:], link=link, public_address=addr.split('/')[0])
        self.chip.host = None
        self.dev = Device.with_hci(name, Address(addr), self.chip, self.chip) if False else None
        self.sc = sc; self.link = link
    async def start(self):
        host = Host(); host.controller = self.chip
        d = self.dev = Device(self.name, address=Address(self.addr), host=host)
        ref = lambda i, t: Descriptor(UUID.from_16_bits(0x2908), Descriptor.READABLE | Descriptor.READ_REQUIRES_ENCRYPTION, bytes([i, t]))
        C, P = Characteristic, Characteristic.Properties
        self.rep = C(UUID.from_16_bits(0x2a4d), P.READ | P.NOTIFY, C.READABLE | C.READ_REQUIRES_ENCRYPTION, CharacteristicValue(read=self.was_read), [ref(1, 1)])
        d.add_service(Service(UUID.from_16_bits(0x180f), [C(UUID.from_16_bits(0x2a19), P.READ | P.NOTIFY, C.READABLE, bytes([80]))]))
        d.add_service(Service(UUID.from_16_bits(0x1812), [
            C(UUID.from_16_bits(0x2a4a), P.READ, C.READABLE | C.READ_REQUIRES_ENCRYPTION, bytes([0x11, 1, 0, 3])),
            C(UUID.from_16_bits(0x2a4c), P.WRITE_WITHOUT_RESPONSE, C.WRITEABLE, bytes([0])),
            C(UUID.from_16_bits(0x2a4b), P.READ, C.READABLE | C.READ_REQUIRES_ENCRYPTION, MAP),
            self.rep,
            C(UUID.from_16_bits(0x2a4d), P.READ | P.WRITE, C.READABLE | C.WRITEABLE | C.READ_REQUIRES_ENCRYPTION, bytes(8), [ref(3, 2)])]))
        if self.irk: d.irk = self.irk
        self.keep = MemoryKeyStore()
        d.keystore = self.keep
        d.pairing_config_factory = lambda conn: PairingConfig(sc=self.sc, mitm=False, bonding=True, delegate=PairingDelegate())
        d.on('connection', self.on_conn)
        self.conn = None
        old = d.host.long_term_key_provider
        async def key(handle, rand, ediv):                # Bumble takes the other side's key here; the specification: the one with this number
            c = d.lookup_connection(handle)
            k = d.smp_manager.get_long_term_key(c, rand, ediv) if c else None
            if k is not None: return k
            for n, ks in await self.keep.get_all():
                for l in (ks.ltk_central, ks.ltk_peripheral):
                    if l and l.ediv == ediv and bytes(l.rand or b'') == bytes(rand): return l.value
                if ks.ltk and not ediv and not any(rand): return ks.ltk.value
            return None
        d.host.long_term_key_provider = key
        await d.power_on()
        d.keystore = self.keep
    def was_read(self, *_):
        self.awake = True
        return bytes(16)
    def on_conn(self, c):
        if getattr(self, 'quits', False): asyncio.get_running_loop().create_task(c.disconnect())
        self.conn = c; self.whole = None; self.said = 0; self.awake = False                 # as a real Xbox controller: no report by itself before one was read
        c.on('disconnection', lambda *_: setattr(self, 'conn', None))
    async def here(self, app=0x3c4):
        ad = [(AdvertisingData.FLAGS, bytes([6])), (AdvertisingData.INCOMPLETE_LIST_OF_16_BIT_SERVICE_CLASS_UUIDS, bytes([0x12, 0x18]))]
        if app: ad.append((AdvertisingData.APPEARANCE, app.to_bytes(2, 'little')))
        self.dev.advertising_data = bytes(AdvertisingData(ad))
        self.dev.scan_response_data = bytes(AdvertisingData([(AdvertisingData.COMPLETE_LOCAL_NAME, self.name.encode())]))
        self.link.names[bytes(self.dev.public_address if '/P' in self.addr else self.dev.random_address)] = self.dev.scan_response_data
        if self.hides:
            a = Address.generate_private_address(self.irk)
            self.dev.random_address = a; self.chip.random_address = a; self.dev.static_address = Address(self.addr)
            self.link.names[bytes(a)] = self.dev.scan_response_data
        await self.dev.start_advertising(auto_restart=False, own_address_type=0 if '/P' in self.addr else 1)
    async def report(self, **k):
        r = bytearray(16)
        for i, v in enumerate((k.get('x', 32768), k.get('y', 32768), 32768, 32768)): r[2*i:2*i+2] = v.to_bytes(2, 'little')
        r[8:10] = k.get('lt', 0).to_bytes(2, 'little'); r[12] = k.get('hat', 0); r[13:15] = k.get('b', 0).to_bytes(2, 'little'); r[15] = k.get('share', 0)
        if self.whole is None: self.whole = any(k.irk and self.pi in n for n, k in await self.keep.get_all())       # a pairing without our identity is half done
        if not self.whole and not self.said: self.said = 1; print('     the pad does not know who we are')
        if self.awake and self.whole: await self.dev.notify_subscriber(self.conn, self.rep, bytes(r))

class Pi:
    def __init__(self, exe, link, card):
        self.exe, self.link, self.card = exe, link, card; self.log = []; self.radio = Radio(link); self.radio.names = link.names
    async def start(self):
        r, self.w = os.pipe()
        self.p = await asyncio.create_subprocess_exec(self.exe, str(self.radio.b.fileno()), str(r), self.card, pass_fds=(self.radio.b.fileno(), r), stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.STDOUT)
        self.radio.b.close(); os.close(r)
        self.t = [asyncio.create_task(self.radio.run()), asyncio.create_task(self.read())]
        await asyncio.sleep(.5)
    async def read(self):
        while (l := await self.p.stdout.readline()):
            l = l.decode(errors='replace').rstrip(); self.log.append(l)
            if '-v' in sys.argv: print('       ' + l)
    def do(self, s): os.write(self.w, s.encode())
    async def wait(self, what, secs=8, since=0):
        for _ in range(int(secs * 50)):
            if any(what in l for l in self.log[since:]): return True
            await asyncio.sleep(.02)
        return False
    def last(self, what): return next((l for l in reversed(self.log) if l.startswith(what)), '')
    async def stop(self):
        self.do('q'); await self.p.wait()
        for t in self.t: t.cancel()

async def round_(exe, sc, addr, hides=False):
    if hides: print('--- one that changes its address each time')
    how = 'Secure Connections' if sc else 'the older way'
    card = tempfile.mktemp(); irk = os.urandom(16)
    link = Link(); pi = Pi(exe, link, card); pad = Pad(link, addr, 'Xbox Wireless Controller', sc, hides, irk)
    kb = Pad(link, 'F0:00:00:00:00:09', 'Some Keyboard', True)
    await pad.start(); await kb.start(); await pi.start()
    check(not any('error' in l for l in pi.log), how + ': the radio takes every command of the start')
    await kb.here(0x3c1); await pad.here()
    pi.do('s'); ok = await pi.wait('STATUS search done', 9); pi.do('l'); await pi.wait('LISTED')
    check(ok and 'FOUND 0 Xbox Wireless Controller' in pi.log and 'LISTED 1 ' in pi.last('LISTED'), 'found, with its name; the keyboard is not listed')
    pi.do('0'); ok = await pi.wait('LE: Xbox Wireless Controller: ready')
    check(ok, 'connected, paired, read'); await asyncio.sleep(.2)
    check(pi.last('STATUS') == 'STATUS connected: Xbox Wireless Contro', 'the menu shows its name')
    check(any('Secure Connections' in l for l in pi.log) == sc, 'it was ' + how)
    check(any('15 buttons, read as it says' in l for l in pi.log), 'the report map came whole')
    await tour(pi, pad)
    # off and on again
    n = len(pi.log); await pad.conn.disconnect(); await asyncio.sleep(.5); await pad.here()
    check(await pi.wait('is back', 5, n) and await pi.wait(': ready', 5, n), 'switched off and on: it is back by itself')
    check(not any('pairing with' in l for l in pi.log[n:]), 'with the key it had')
    await tour(pi, pad)
    # the Pi off and on: the key from the card
    await pi.stop(); await asyncio.sleep(.3)
    pi.radio.chip = None
    for c in list(pad.chip.le_connections.values()) if hasattr(pad.chip, 'le_connections') else []: pass
    pad2 = pad
    link2 = Link(); pi = Pi(exe, link2, card); keep = pad.keep
    pad = Pad(link2, addr, 'Xbox Wireless Controller', sc, hides, irk); await pad.start(); pad.dev.keystore = keep; pad.keep = keep
    await pi.start(); await pad.here()
    check(await pi.wait('is back', 5) and await pi.wait(': ready', 5), 'the Pi off and on: it comes back, with the key from the card')
    await tour(pi, pad)
    # v1.98: Bluetooth off and on in the menu: hung up, not let in, no search; then back by itself
    n = len(pi.log); pi.do('b'); ok = await pi.wait('disconnected', 4, n); await asyncio.sleep(.3); await pad.here(); pi.do('s'); await asyncio.sleep(3)
    pi.do('l'); await asyncio.sleep(.2)
    check(ok and pi.last('STATUS') == 'STATUS off' and not any('is back' in l or 'searching' in l for l in pi.log[n:]) and 'scanning 0 paired 1 pads 0 scan 0' in pi.last('LISTED'), 'Bluetooth off in the menu: hung up, not let in, no search')
    n = len(pi.log); pi.do('b')
    check(await pi.wait('is back', 6, n) and await pi.wait(': ready', 6, n), 'on again: it is back by itself')
    await tour(pi, pad)
    # off in the middle of a search, and on again
    n = len(pi.log); pi.do('s'); await asyncio.sleep(1); pi.do('b'); await pi.wait('disconnected', 4, n); await asyncio.sleep(.5); pi.do('l'); await asyncio.sleep(.2)
    check('LISTED 0 scanning 0' in pi.last('LISTED') and pi.last('STATUS') == 'STATUS off', 'off during a search: it stops')
    n = len(pi.log); pi.do('b'); await asyncio.sleep(.3); await pad.here()
    check(await pi.wait('is back', 6, n) and await pi.wait(': ready', 6, n), 'and on again: back')
    check(not any('error' in l and 'error 00' not in l for l in pi.log), 'the radio took every command')
    # it has lost the key and hangs up as soon as it is connected: after the second time the menu says so
    for i in range(2):
        n = len(pi.log); await pad.conn.disconnect() if pad.conn else None; await asyncio.sleep(.4)
        pad.quits = True; await pad.here(); await pi.wait('disconnected', 5, n + 1); await asyncio.sleep(.4)
    pad.quits = False
    for i in range(2):
        if pi.last('STATUS').startswith('STATUS pair it again'): break
        pad.quits = True; n = len(pi.log); await pad.here(); await pi.wait('disconnected', 5, n); await asyncio.sleep(.4); pad.quits = False
    check(pi.last('STATUS').startswith('STATUS pair it again'), 'it hangs up each time: "pair it again"')
    n = len(pi.log); await pad.here(); pi.do('s'); await pi.wait('STATUS search done', 9, n); pi.do('0'); check(await pi.wait(': ready', 8, n), 'paired again')
    await asyncio.sleep(.3); await tour(pi, pad)
    # removed in the menu
    n = len(pi.log); pi.do('f'); ok = await pi.wait('disconnected', 4, n); await asyncio.sleep(.3); await pad.here(); await asyncio.sleep(3)
    pi.do('l'); await asyncio.sleep(.2)
    check(ok and not any('is back' in l for l in pi.log[n:]) and 'paired 0 pads 0 scan 0' in pi.last('LISTED'), 'removed: hung up, and not let in again')
    # picked once more, and then it forgets us
    n = len(pi.log); pi.do('s'); await pi.wait('STATUS search done', 9, n); pi.do('0'); check(await pi.wait(': ready', 8, n), 'searched and picked once more')
    await pad.conn.disconnect(); await asyncio.sleep(.3); await pad.keep.delete_all() if hasattr(pad.keep, 'delete_all') else None
    n = len(pi.log); await pad.here(); ok = await pi.wait('old key refused', 5, n) or any('disconnected' in l for l in pi.log[n:]); await asyncio.sleep(.5); pi.do('l'); await asyncio.sleep(.2)
    check(ok and 'paired 0 pads 0' in pi.last('LISTED'), 'it has forgotten us: not taken from whoever it is being paired with')
    await asyncio.sleep(.2)
    n = len(pi.log); 
    try: await pad.here()
    except Exception: pass
    pi.do('s'); await pi.wait('STATUS search done', 9, n); pi.do('0'); check(await pi.wait(': ready', 8, n), 'and picked again')
    await pi.stop()

async def tour(pi, pad):
    ok = True
    async def one(want, **k):
        nonlocal ok
        await pad.report(**k); await asyncio.sleep(.12)
        if pi.last('PAD') != 'PAD ' + want: ok = False; print('     wanted', want, 'got', pi.last('PAD'))
    for b, w in ((1, 1), (2, 2), (8, 4), (16, 8), (64, 16), (128, 32), (1 << 10, 256), (1 << 11, 512), (1 << 12, 4096), (1 << 13, 1024), (1 << 14, 2048)): await one('%x 0000' % w, b=b)
    await one('0 0300', x=0); await one('0 0003', x=65535); await one('0 0100', y=0); await one('0 0001', y=65535)
    await one('0 0100', hat=1); await one('0 0003', hat=3); await one('40 0000', lt=1023); await one('0 0000')
    check(ok, 'every button, the stick, the D-pad and a trigger arrive')

async def main():
    exe = sys.argv[1]
    await round_(exe, True, '44:16:22:33:44:55/P')
    await round_(exe, True, 'C4:16:22:33:44:57', True)
    await round_(exe, False, '44:16:22:33:44:56/P')
    print('%d failed' % fails); sys.exit(fails > 0)
asyncio.run(main())
