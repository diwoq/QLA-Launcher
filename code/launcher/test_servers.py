"""Exercise actual UDP traffic with deterministic loopback fixtures."""
import socket
import bz2
import zlib
import struct
import subprocess
import sys


def run(sock):
    ff = b"\xff" * 4

    def request(expected):
        data, peer = sock.recvfrom(1024)
        if data != expected:
            raise ValueError((data, expected))
        return lambda reply: sock.sendto(reply, peer)

    first = socket.inet_aton("192.0.2.1") + struct.pack(">H", 27960)
    second = socket.inet_aton("192.0.2.2") + struct.pack(">H", 27961)
    send = request(ff + b"getservers 68 empty full")
    send(ff + b"getserversResponse\\" + first + b"\\EOT")
    send(ff + b"getserversResponse\\" + second + b"\\EOT")
    for cursor, entries in [(b"0.0.0.0:0", first), (b"192.0.2.1:27960", second + bytes(6))]:
        request(b"1\xff" + cursor + b"\0\\appid\\282440\0")(ff + b"f\n" + entries)

    request(ff + b"getinfo 1")(
        ff + b"infoResponse\n\\challenge\\1\\protocol\\68\\clients\\3"
        b"\\g_humanplayers\\2\\sv_maxclients\\8\\needpass\\0")
    request(ff + b"getinfo 2")(ff + b"infoResponse\n\\challenge\\2\\protocol\\71\\clients\\2\\g_humanplayers\\2\\hostname\\^1Arena")
    request(ff + b"getstatus")(
        ff + b"statusResponse\n\\sv_hostname\\    ^1Arena\\Players_Red\\1\\Players_Blue\\2\n"
        b'-2 42 "two words"\n5 0 "bot"\n')

    info = ff + b"TSource Engine Query\0"
    header = ff + b"I\x11Arena\0campgrounds\0baseq3\0Quake Live\0"
    header += bytes([0, 0, 2, 8, 1]) + b"dl\0\1v1\0"
    challenge = b"\x00\x01\xff\x03"
    for cmd, reply in [(info, header + b"\x80" + struct.pack("<H", 27960)),
                       (ff + b"U", ff + b"D\1\0nova\0" + struct.pack("<if", -5, 1.0)),
                       (ff + b"V", ff + b"E\2\0g_gametype\0" + b"4\0protocol\0" + b"91\0")]:
        request(cmd if cmd == info else cmd + ff)(ff + b"A" + challenge)
        send = request(cmd + challenge)
        if cmd.endswith(b"V"):
            for index in (1, 0):
                send(struct.pack("<IIBBH", 0xfffffffe, 7, 2, index, 20)
                     + reply[20 * index:20 * (index + 1)])
        elif cmd.endswith(b"U"):
            data = bz2.compress(reply)
            send(struct.pack("<IIBBHII", 0xfffffffe, 0x80000007, 1, 0, 1248,
                             len(reply), zlib.crc32(reply)) + data)
        else:
            send(reply)
    request(info)(header)
    request(ff + b"U" + ff)(ff + b"D\1\0truncated")
    request(ff + b"V" + ff)(ff + b"E\xff\xff")
    request(ff + b"getinfo 3")(ff + b"infoResponse\n\\challenge\\wrong")
    request(info)(ff + b"I\x11unterminated")
    request(ff + b"getinfo 4")  # intentionally time out
    peers = dict(sock.recvfrom(1024) for _ in range(2))
    sock.sendto(ff + b"infoResponse\n\\challenge\\5", peers[ff + b"getinfo 5"])
    request(ff + b"getinfo 6")(ff + b"infoResponse\n\\challenge\\6")
    send = request(ff + b"getstatus")
    sock.sendto(header, peers[info])  # late result from superseded batch
    send(ff + b"statusResponse\n\\mapname\\q3dm6\n")
    for token in (b"7", b"8"):
        request(ff + b"getinfo " + token)(ff + b"infoResponse\n\\challenge\\" + token)
    request(ff + b"getinfo 9")
    request(ff + b"getinfo 10")(ff + b"infoResponse\n\\challenge\\10")
    request(ff + b"getinfo 11")
    request(ff + b"getstatus")
    request(ff + b"getstatus")(ff + b'statusResponse\n\\sv_hostname\\FREE\\mapname\\ztn3tourney1\n5 32 "Player"\n')


if __name__ == "__main__":
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        sock.settimeout(3)
        with subprocess.Popen([sys.argv[1], str(sock.getsockname()[1])]) as child:
            run(sock)
            sys.exit(child.wait(timeout=3))
