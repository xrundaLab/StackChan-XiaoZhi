#!/usr/bin/env python3
# M8 流式转写 POC：设备 PCM → 本地 TCP → 腾讯云「实时语音识别」(WebSocket) → 转写文本。
#
# 环境变量（不要写进仓库）：
#   TENCENT_APPID        腾讯云 AppID（如 1600178975）
#   TENCENT_SECRET_ID    CAM SecretId
#   TENCENT_SECRET_KEY   CAM SecretKey
#   TENCENT_ASR_ENGINE   引擎，默认 16k_zh
#   POC_PORT             监听端口，默认 18877
#
# 用法：
#   ~/esp/poc_venv/bin/python scripts/asr_stream_server.py
#
# 依赖：websocket-client（已装在 ~/esp/poc_venv）。
import base64
import hashlib
import hmac
import json
import os
import random
import socket
import struct
import threading
import time
import urllib.parse
import uuid

import websocket

HOST = "asr.cloud.tencent.com"
SAMPLE_RATE = 16000
OUT_DIR = os.path.expanduser("~/esp/recordings")


def build_asr_url(appid, secret_id, secret_key, engine):
    """按腾讯云文档构造带 HMAC-SHA1 签名的 wss URL。"""
    timestamp = int(time.time())
    expired = timestamp + 3600
    nonce = random.randint(10000000, 99999999)
    voice_id = str(uuid.uuid4())
    params = {
        "secretid": secret_id,
        "timestamp": timestamp,
        "expired": expired,
        "nonce": nonce,
        "engine_model_type": engine,
        "voice_id": voice_id,
        "voice_format": 1,  # 1 = pcm
    }
    path = f"/asr/v2/{appid}"
    query = "&".join(f"{k}={v}" for k, v in sorted(params.items()))
    source = f"{HOST}{path}?{query}"
    signature = base64.b64encode(
        hmac.new(secret_key.encode(), source.encode(), hashlib.sha1).digest()
    ).decode()
    signature = urllib.parse.quote(signature, safe="")
    return f"wss://{HOST}{path}?{query}&signature={signature}", voice_id


def write_wav(pcm_path, wav_path):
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


def run_asr(conn, addr, appid, secret_id, secret_key, engine):
    ts = time.strftime("%Y%m%d-%H%M%S")
    pcm_path = os.path.join(OUT_DIR, f"rec_{ts}.pcm")
    txt_path = os.path.join(OUT_DIR, f"rec_{ts}.txt")

    url, voice_id = build_asr_url(appid, secret_id, secret_key, engine)
    print(f"[asr] device {addr} -> voice_id={voice_id} engine={engine}", flush=True)
    try:
        ws = websocket.create_connection(url, timeout=10)
    except Exception as e:
        print(f"[asr] connect failed: {e}", flush=True)
        conn.close()
        return

    stop = threading.Event()
    transcript = []

    def ws_reader():
        while not stop.is_set():
            try:
                msg = ws.recv()
            except Exception:
                break
            if not msg:
                break
            try:
                obj = json.loads(msg)
            except Exception:
                continue
            code = obj.get("code", 0)
            if code and code != 0:
                print(f"[asr] error {code}: {obj.get('message')}", flush=True)
                break
            res = obj.get("result") or {}
            text = res.get("voice_text_str") or ""
            slice_type = res.get("slice_type")
            if text:
                if slice_type == 2:  # 一句话稳定
                    transcript.append(text)
                    print(f"[asr] ✅ {text}", flush=True)
                else:
                    print(f"[asr] … {text}", flush=True)
            if obj.get("final") == 1:
                break

    reader = threading.Thread(target=ws_reader, daemon=True)
    reader.start()

    total = 0
    with open(pcm_path, "wb") as f:
        while True:
            data = conn.recv(65536)
            if not data:
                break
            f.write(data)
            total += len(data)
            try:
                ws.send_binary(data)
            except Exception as e:
                print(f"[asr] send failed: {e}", flush=True)
                break
    try:
        ws.send('{"type":"end"}')
    except Exception:
        pass
    reader.join(timeout=10)
    stop.set()
    try:
        ws.close()
    except Exception:
        pass
    conn.close()

    write_wav(pcm_path, os.path.join(OUT_DIR, f"rec_{ts}.wav"))
    with open(txt_path, "w", encoding="utf-8") as f:
        f.write("\n".join(transcript))
    print(f"[asr] saved {total} bytes ({total / 32000.0:.1f}s) "
          f"-> wav + {txt_path} ({len(transcript)} sentences)", flush=True)


def load_dotenv():
    """从 cwd 和脚本上级目录加载 .env（无第三方依赖）。"""
    here = os.path.dirname(os.path.abspath(__file__))
    for path in (".env", os.path.join(here, "..", ".env"), os.path.join(here, ".env")):
        if not os.path.exists(path):
            continue
        with open(path, encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith("#") or "=" not in line:
                    continue
                k, v = line.split("=", 1)
                k = k.strip()
                v = v.strip().strip('"').strip("'")
                if k and v:
                    os.environ.setdefault(k, v)


def main():
    load_dotenv()
    appid = os.environ.get("TENCENT_APPID", "")
    secret_id = os.environ.get("TENCENT_SECRET_ID", "")
    secret_key = os.environ.get("TENCENT_SECRET_KEY", "")
    engine = os.environ.get("TENCENT_ASR_ENGINE", "16k_zh")
    port = int(os.environ.get("POC_PORT", "18877"))

    if not (appid and secret_id and secret_key):
        print("[asr] 缺少凭据：请设置 TENCENT_APPID / TENCENT_SECRET_ID / TENCENT_SECRET_KEY",
              flush=True)
        return

    os.makedirs(OUT_DIR, exist_ok=True)
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", port))
    srv.listen(1)
    print(f"[asr] listening on 0.0.0.0:{port}, engine={engine}, out={OUT_DIR}", flush=True)
    while True:
        conn, addr = srv.accept()
        run_asr(conn, addr, appid, secret_id, secret_key, engine)


if __name__ == "__main__":
    main()
