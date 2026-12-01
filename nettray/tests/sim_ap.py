#!/usr/bin/env python3
"""
sim_ap.py - simulated WPA2-PSK access point (authenticator) used to test the
supplicant in nettray/src/wpa.c. Written independently of the C code:
PBKDF2/PRF/MIC via Python's hashlib/hmac, AES key wrap via `openssl enc`.

usage: sim_ap.py path/to/test_wpa
"""
import hashlib
import hmac
import os
import struct
import subprocess
import sys

EXE = sys.argv[1]
SSID = "TestNet-98"
PASS = "correct horse battery staple"
AA = bytes.fromhex("020000a1b2c3")
SPA = bytes.fromhex("00265ef21234")
RSN_IE = bytes.fromhex("30140100000fac040100000fac040100000fac020000")

fails = 0


def check(name, cond):
    global fails
    print(("ok   " if cond else "FAIL ") + name)
    if not cond:
        fails += 1


def aes_ecb(key, block):
    out = subprocess.run(["openssl", "enc", "-aes-128-ecb", "-nopad", "-nosalt", "-K", key.hex()],
                         input=block, capture_output=True, check=True).stdout
    return out[:16]


def aes_wrap(kek, plain):
    n = len(plain) // 8
    a = b"\xa6" * 8
    r = [plain[8 * i:8 * i + 8] for i in range(n)]
    for j in range(6):
        for i in range(n):
            b = aes_ecb(kek, a + r[i])
            t = n * j + i + 1
            a = (int.from_bytes(b[:8], "big") ^ t).to_bytes(8, "big")
            r[i] = b[8:]
    return a + b"".join(r)


def prf(key, label, data, n):
    out, i = b"", 0
    while len(out) < n:
        out += hmac.new(key, label + b"\0" + data + bytes([i]), hashlib.sha1).digest()
        i += 1
    return out[:n]


def eapol_key(info, replay, nonce=b"\0" * 32, rsc=b"\0" * 8, data=b"", ver=2):
    body = struct.pack(">BHH", 2, info, 16) + struct.pack(">Q", replay) + nonce + b"\0" * 16 + rsc \
        + b"\0" * 8 + b"\0" * 16 + struct.pack(">H", len(data)) + data
    return bytes([ver, 3]) + struct.pack(">H", len(body)) + body


def with_mic(kck, frame):
    mic = hmac.new(kck, frame, hashlib.sha1).digest()[:16]
    return frame[:81] + mic + frame[97:]


def mic_ok(kck, frame):
    zeroed = frame[:81] + b"\0" * 16 + frame[97:]
    return hmac.new(kck, zeroed, hashlib.sha1).digest()[:16] == frame[81:97]


class Supplicant:
    def __init__(self, passphrase):
        self.p = subprocess.Popen([EXE, passphrase, SSID, SPA.hex(), RSN_IE.hex()],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def feed(self, frame):
        self.p.stdin.write(AA.hex() + " " + frame.hex() + "\n")
        self.p.stdin.flush()
        out = []
        while True:
            line = self.p.stdout.readline().strip()
            if line == "end":
                return out
            out.append(line)

    def close(self):
        self.p.stdin.close()
        self.p.wait()


def get(lines, tag):
    return [l[len(tag) + 1:] for l in lines if l.startswith(tag + " ") or l == tag]


pmk = hashlib.pbkdf2_hmac("sha1", PASS.encode(), SSID.encode(), 4096, 32)
anonce = os.urandom(32)
gtk = os.urandom(16)
gtk_kde = bytes([0xdd, 22]) + bytes.fromhex("000fac01") + bytes([0x01, 0x00]) + gtk   # key id 1

# ---------------------------------------------------------------- happy path
s = Supplicant(PASS)
out = s.feed(eapol_key(0x008a, 1, anonce))          # msg1: ver2|pairwise|ack
msg2 = bytes.fromhex(get(out, "send")[0])
snonce = msg2[17:49]
ptk = prf(pmk, b"Pairwise key expansion",
          min(AA, SPA) + max(AA, SPA) + min(anonce, snonce) + max(anonce, snonce), 48)
kck, kek, tk = ptk[:16], ptk[16:32], ptk[32:]
info2 = struct.unpack(">H", msg2[5:7])[0]
check("msg2 key info = ver2|pairwise|MIC (0x010a)", info2 == 0x010a)
check("msg2 replay counter echoes msg1", msg2[9:17] == struct.pack(">Q", 1))
check("msg2 MIC valid (PTK derivation + MIC match)", mic_ok(kck, msg2))
check("msg2 key data = our RSN IE", msg2[99:] == RSN_IE)

kd = RSN_IE + gtk_kde
kd += b"\xdd" + b"\0" * ((8 - len(kd) % 8) % 8 - 1) if len(kd) % 8 else b""
msg3 = with_mic(kck, eapol_key(0x13ca, 2, anonce, rsc=bytes.fromhex("0500000000000000"),
                               data=aes_wrap(kek, kd)))
out = s.feed(msg3)
check("msg3 accepted (no error)", not get(out, "err"))
msg4 = bytes.fromhex(get(out, "send")[0]) if get(out, "send") else b""
check("msg4 sent", len(msg4) == 99)
check("msg4 key info = ver2|pairwise|MIC|secure (0x030a)", msg4 and struct.unpack(">H", msg4[5:7])[0] == 0x030a)
check("msg4 MIC valid", msg4 and mic_ok(kck, msg4))
check("pairwise TK installed correctly", get(out, "ptk") == [tk.hex()])
g = get(out, "gtk")
check("GTK installed with key id 1, correct key and RSC",
      g == ["1  " + gtk.hex() + "  " + "0500000000000000"] or
      (g and g[0].split() == ["1", gtk.hex(), "0500000000000000"]))
check("handshake reported done", "done" in out)

# group key renewal
gtk2 = os.urandom(16)
kde2 = bytes([0xdd, 22]) + bytes.fromhex("000fac01") + bytes([0x02, 0x00]) + gtk2
kde2 += b"\xdd" + b"\0" * ((8 - len(kde2) % 8) % 8 - 1) if len(kde2) % 8 else b""
gm1 = with_mic(kck, eapol_key(0x1382, 3, data=aes_wrap(kek, kde2)))   # ver2|ack|MIC|secure|encr
out = s.feed(gm1)
gm2 = bytes.fromhex(get(out, "send")[0]) if get(out, "send") else b""
check("group msg2 sent with key info 0x0302", gm2 and struct.unpack(">H", gm2[5:7])[0] == 0x0302)
check("group msg2 MIC valid", gm2 and mic_ok(kck, gm2))
check("new GTK (key id 2) installed", get(out, "gtk") and get(out, "gtk")[0].split()[:2] == ["2", gtk2.hex()])
out = s.feed(gm1)
check("replayed group message rejected", get(out, "err") and not get(out, "gtk"))
s.close()

# ---------------------------------------------------------------- wrong password
s = Supplicant("wrong password!!")
out = s.feed(eapol_key(0x008a, 1, anonce))
m2 = bytes.fromhex(get(out, "send")[0])
check("AP detects wrong password (msg2 MIC mismatch)", not mic_ok(kck, m2))
s.close()

# ---------------------------------------------------------------- tampered msg3
s = Supplicant(PASS)
s.feed(eapol_key(0x008a, 1, anonce))
bad = bytearray(msg3)
bad[120] ^= 0x40
out = s.feed(bytes(bad))
check("tampered msg3 rejected, no keys installed", get(out, "err") and not get(out, "ptk"))
s.close()

# ---------------------------------------------------------------- WPA1 rejected
s = Supplicant(PASS)
wpa1 = bytearray(eapol_key(0x0089, 1, anonce))
wpa1[4] = 254
out = s.feed(bytes(wpa1))
check("WPA1/TKIP descriptor reported as unsupported", get(out, "err") and not get(out, "send"))
s.close()

print("ALL HANDSHAKE TESTS PASSED" if not fails else "HANDSHAKE TESTS FAILED (%d)" % fails)
sys.exit(1 if fails else 0)
