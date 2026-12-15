#!/usr/bin/env python3
# M8 流式上传 POC 的 Mac 端 TCP 服务器。
# 设备把麦克风 PCM（16kHz/16bit/单声道）通过 TCP 推过来，本脚本存 .pcm 并转成 .wav。
#
# 用法：
#   python3 scripts/poc_stream_server.py [port]
# 默认端口 8765，输出目录 ~/esp/recordings。
import os
import socket
import struct
import time

HOST = "0.0.0.0"
PORT = int(os.sys.argv[1]) if len(os.sys.argv) > 1 else 8765
SAMPLE_RATE = 16000
OUT_DIR = os.path.expanduser("~/esp/recordings")


def write_wav(pcm_path: str, wav_path: str) -> int:
    with open(pcm_path, "rb") as f:
        data = f.read()
    with open(wav_path, "wb") as w:
        w.write(b"RIFF")
        w.write(struct.pack("<I", 36 + len(data)))
        w.write(b"WAVE")
        w.write(b"fmt ")
        w.write(struct.pack("<IHHIIHH", 16, 1, 1, SAMPLE_RATE, SAMPLE_RATE * 2, 2, 16))
        w.write(b"data")
        w.write(struct.pack("<I", len(data)))
        w.write(data)
    return len(data)


def main() -> None:
    os.makedirs(OUT_DIR, exist_ok=True)
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((HOST, PORT))
    srv.listen(1)
    print(f"[poc] listening on {HOST}:{PORT}, out={OUT_DIR}", flush=True)
    while True:
        conn, addr = srv.accept()
        ts = time.strftime("%Y%m%d-%H%M%S")
        pcm_path = os.path.join(OUT_DIR, f"rec_{ts}.pcm")
        print(f"[poc] connected {addr} -> {pcm_path}", flush=True)
        total = 0
        with open(pcm_path, "wb") as f:
            while True:
                data = conn.recv(65536)
                if not data:
                    break
                f.write(data)
                total += len(data)
        conn.close()
        wav_path = os.path.join(OUT_DIR, f"rec_{ts}.wav")
        write_wav(pcm_path, wav_path)
        print(f"[poc] saved {total} bytes ({total / 32000.0:.1f}s) -> {wav_path}", flush=True)


if __name__ == "__main__":
    main()
