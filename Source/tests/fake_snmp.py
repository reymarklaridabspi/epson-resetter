"""Fake SNMP agents on 127.0.0.x for testing the range scan. Has its own small BER decoder/encoder (independent of native/snmp.c)."""
import socket, threading, time

def _len(n): return bytes([n]) if n < 128 else bytes([0x81, n]) if n < 256 else bytes([0x82, n >> 8, n & 255])
def tlv(tag, c): return bytes([tag]) + _len(len(c)) + c
def enc_int(v):
    b = v.to_bytes((v.bit_length() + 8) // 8, "big", signed=True); return tlv(2, b)
def read(b, i):
    tag = b[i]; l = b[i + 1]; i += 2
    if l == 0x81: l = b[i]; i += 1
    elif l == 0x82: l = b[i] << 8 | b[i + 1]; i += 2
    return tag, b[i:i + l], i + l
def parse_request(pkt):
    _, body, _ = read(pkt, 0)
    _, ver, i = read(body, 0); _, comm, i = read(body, i); tag, pdu, _ = read(body, i)
    assert tag == 0xA0
    _, rid, j = read(pdu, 0); _, _, j = read(pdu, j); _, _, j = read(pdu, j)
    _, vbl, _ = read(pdu, j); _, vb, _ = read(vbl, 0); _, oid, _ = read(vb, 0)
    return int.from_bytes(ver, "big"), comm.decode(), int.from_bytes(rid, "big", signed=True), oid
def oid_bytes(dotted):
    a = [int(x) for x in dotted.split(".")]; out = bytearray([a[0] * 40 + a[1]])
    for v in a[2:]:
        g = [v & 127]; v >>= 7
        while v: g.append(128 | (v & 127)); v >>= 7
        out += bytes(reversed(g))
    return bytes(out)
SYSDESCR = oid_bytes("1.3.6.1.2.1.1.1.0"); DEVDESCR = oid_bytes("1.3.6.1.2.1.25.3.2.1.3.1")
PAGES = oid_bytes("1.3.6.1.2.1.43.10.2.1.4.1.1"); SERIAL = oid_bytes("1.3.6.1.2.1.43.5.1.1.17.1")
def response(ver, comm, rid, oid, value=None, err=0):
    if isinstance(value, int): val = tlv(0x41, value.to_bytes((value.bit_length() + 8) // 8, "big"))      # Counter32
    elif value is not None: val = tlv(4, value.encode())
    else: val = b"\x05\x00"
    vb = tlv(0x30, tlv(6, oid) + val)
    pdu = tlv(0xA2, enc_int(rid) + enc_int(err) + enc_int(0) + tlv(0x30, vb))
    return tlv(0x30, enc_int(ver) + tlv(4, comm.encode()) + pdu)

class Agents:
    """kinds: epson, other, wrongcomm, dropfirst, garbage, wrongrid, spoof, noname"""
    def __init__(self, port, comm="public"):
        self.port, self.comm, self.socks, self.stop_flag, self.seen = port, comm, [], False, {}
        self.counters = {"127.0.0.5": 12345, "127.0.0.8": 777, "127.0.0.13": 50}     # lifetime page counters; .6 (not a printer) has none
        self.spec = {"127.0.0.5": ("epson", "EPSON Built-in 10/100 Print Server", "EPSON L5290 Series"),
                     "127.0.0.6": ("other", "RouterOS RB750Gr3", "RouterOS"),
                     "127.0.0.7": ("wrongcomm", "EPSON Built-in 10/100 Print Server", "EPSON L3250 Series"),
                     "127.0.0.8": ("dropfirst", "EPSON Linux 1.0", "EPSON XP-801 Series"),
                     "127.0.0.9": ("garbage", "", ""), "127.0.0.10": ("wrongrid", "EPSON x", "EPSON L1800 Series"),
                     "127.0.0.11": ("spoof", "EPSON spoof", "EPSON L9999 Series"),
                     "127.0.0.13": ("noname", "EPSON Q9999 Series", None)}
    def start(self):
        for ip in list(self.spec) + ["127.0.0.12"]:
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            s.bind((ip, self.port)); s.settimeout(0.2); self.socks.append((ip, s))
            if ip in self.spec: threading.Thread(target=self.serve, args=(ip, s), daemon=True).start()
        return self
    def serve(self, ip, s):
        kind, sysd, dev = self.spec[ip]; n = 0
        while not self.stop_flag:
            try: pkt, addr = s.recvfrom(2048)
            except socket.timeout: continue
            except OSError: return
            n += 1; self.seen[ip] = self.seen.get(ip, 0) + 1
            try: ver, comm, rid, oid = parse_request(pkt)
            except Exception: continue
            if kind == "wrongcomm" or comm != self.comm: continue
            if kind == "dropfirst" and n == 1: continue
            if kind == "garbage": s.sendto(b"\x00\x01garbage", addr); continue
            if oid == SYSDESCR: val = sysd
            elif oid == DEVDESCR: val = dev
            elif oid == PAGES: val = self.counters.get(ip)
            elif oid == SERIAL: val = "X8H%s" % ip.split(".")[-1] if kind in ("epson", "dropfirst") else None
            else: val = None
            if kind == "wrongrid": s.sendto(response(ver, comm, rid + 1, oid, val), addr); continue
            if kind == "spoof":
                for jp, js in self.socks:
                    if jp == "127.0.0.12": js.sendto(response(ver, comm, rid, oid, val), addr)
                continue
            if val is None: s.sendto(response(ver, comm, rid, oid, None, err=2), addr); continue
            s.sendto(response(ver, comm, rid, oid, val), addr)
    def close(self):
        self.stop_flag = True; time.sleep(0.3)
        for _, s in self.socks: s.close()
