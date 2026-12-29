import ftplib, io, socket, subprocess, sys
T = sys.argv[1]; H = '10.88.0.1'; bad = 0
big = open(T + '/srv/big.bin', 'rb').read()
def ok(c, w):
    global bad
    print('  ok    ' if c else '  FAILED', w); bad += not c
class F(ftplib.FTP):
    ext = 0
    def makeport(s):                               # PORT with our 10.0.2.15, or EPRT
        k = socket.socket(); k.bind((s.sock.getsockname()[0], 0)); k.listen(1); k.settimeout(40)
        h, p = s.sock.getsockname()[0], k.getsockname()[1]
        s.voidcmd(f'EPRT |1|{h}|{p}|' if s.ext else 'PORT ' + ','.join(h.split('.') + [str(p // 256), str(p % 256)]))
        return k
def login(ext=0, pasv=False):
    f = F(H, 'u', 'p', timeout=40); f.ext = ext; f.set_pasv(pasv); return f
try:
    f = login()
    n = 0
    for i in range(30):                            # one connection, many PORT lines: the numbers must stay right
        l = []; f.retrlines('NLST', l.append); n += len(l) == 42
        f.voidcmd('NOOP')
    ok(n == 30, f'30 lists on one connection ({n})')
    b = io.BytesIO(); f.retrbinary('RETR big.bin', b.write); ok(b.getvalue() == big, 'a file of 3 MB from the server')
    f.storbinary('STOR up/x.bin', io.BytesIO(big)); ok(open(T + '/srv/up/x.bin', 'rb').read() == big, 'and to it')
    f.quit(); ok(True, 'logged off cleanly')
    f = login(1); l = []; f.retrlines('NLST', l.append); f.retrlines('NLST', l.append); f.quit(); ok(len(l) == 84, 'EPRT')
    f = login(0, True); l = []; f.retrlines('NLST', l.append); b = io.BytesIO(); f.retrbinary('RETR big.bin', b.write); f.quit(); ok(len(l) == 42 and b.getvalue() == big, 'passive, as before')
    a, c = login(), login(); la, lc = [], []
    for i in range(5): a.retrlines('NLST', la.append); c.retrlines('NLST', lc.append)
    a.quit(); c.quit(); ok(len(la) == len(lc) == 210, 'two at once')
    r = subprocess.run(['curl', '-s', '-m', '60', '--ftp-port', '-', f'ftp://u:p@{H}/big.bin'], capture_output=True).stdout
    ok(r == big, 'curl, active')
except Exception as e:
    ok(False, f'{type(e).__name__}: {e}')
sys.exit(bad != 0)
