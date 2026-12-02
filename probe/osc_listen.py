"""Listen for OSC on several UDP ports and write every message as one JSON line.

Usage: python osc_listen.py OUT.jsonl SECONDS [PORT ...]

No dependencies: OSC 1.0 messages and bundles are decoded here (int32, float32, string, blob, int64, double,
true/false/nil, timetag). Anything undecodable is kept as hex, so nothing djay sends is lost.
"""
import json
import select
import socket
import struct
import sys
import time


def _string(data, i):
    end = data.index(b"\0", i)
    text = data[i:end].decode("utf-8", "replace")
    return text, (end + 4) & ~3


def _message(data):
    address, i = _string(data, 0)
    if i >= len(data) or data[i:i + 1] != b",":
        return {"address": address, "args": []}
    tags, i = _string(data, i)
    args = []
    for tag in tags[1:]:
        if tag == "i":
            args.append(struct.unpack(">i", data[i:i + 4])[0]); i += 4
        elif tag == "f":
            args.append(struct.unpack(">f", data[i:i + 4])[0]); i += 4
        elif tag == "h":
            args.append(struct.unpack(">q", data[i:i + 8])[0]); i += 8
        elif tag == "d":
            args.append(struct.unpack(">d", data[i:i + 8])[0]); i += 8
        elif tag == "t":
            args.append({"timetag": struct.unpack(">Q", data[i:i + 8])[0]}); i += 8
        elif tag in "sS":
            text, i = _string(data, i); args.append(text)
        elif tag == "b":
            n = struct.unpack(">i", data[i:i + 4])[0]; i += 4
            args.append({"blob": data[i:i + n].hex()}); i += (n + 3) & ~3
        elif tag == "T":
            args.append(True)
        elif tag == "F":
            args.append(False)
        elif tag == "N":
            args.append(None)
        else:
            args.append({"unknown_tag": tag})
    return {"address": address, "types": tags, "args": args}


def decode(data):
    if data.startswith(b"#bundle\0"):
        out, i = [], 16
        while i + 4 <= len(data):
            n = struct.unpack(">i", data[i:i + 4])[0]
            out.extend(decode(data[i + 4:i + 4 + n]))
            i += 4 + n
        return out
    return [_message(data)]


def main():
    out, seconds = sys.argv[1], float(sys.argv[2])
    ports = [int(p) for p in sys.argv[3:]] or [8000, 9000, 7000, 8001, 9001, 57120, 10000, 12000]
    sockets = {}
    for port in ports:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            s.bind(("0.0.0.0", port))
            sockets[s] = port
        except OSError as e:
            print(f"port {port}: {e}")
    print("listening on", sorted(sockets.values()))
    end = time.time() + seconds
    count = 0
    with open(out, "w", encoding="utf-8") as f:
        while time.time() < end:
            ready, _, _ = select.select(list(sockets), [], [], 0.5)
            for s in ready:
                data, sender = s.recvfrom(65535)
                record = {"t": round(time.time(), 3), "port": sockets[s], "from": f"{sender[0]}:{sender[1]}"}
                try:
                    record["messages"] = decode(data)
                except Exception as e:  # keep it raw
                    record["raw"] = data.hex(); record["error"] = str(e)
                f.write(json.dumps(record) + "\n")
                count += 1
    print(f"{count} packets")


if __name__ == "__main__":
    main()
