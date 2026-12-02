#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
无硬件时的协议对测设备（假开发板）

作用：在没有实物板/COM 口的情况下，用 TCP 扮演开发板，验证上位机的
      ENV 解析、0xFF 重同步、TIME,OK / TIME,INVALID 判定与 7 秒过期逻辑。
      它只用于开发自测，不能作为验收证据 —— 验收必须用真实开发板。

用法：
    python tools/fake_device.py                 # 监听 127.0.0.1:9999
    python pc_gateway.py --port socket://127.0.0.1:9999

行为与固件一致：
    - 每 2.1 s 发一条 ENV,<seq>,<t*10>,<h*10>,<status>,<hh:mm:ss>
    - 收到 0xFF       -> 丢弃半包，回 ACK,<累计字节计数>
    - 收到 7 字节      -> 合法则 TIME,OK，非法则 TIME,INVALID
"""
import argparse
import socket
import threading
import time
from datetime import datetime

STATUS_OK = 0
STATUS_TIMEOUT = 1


class Device:
    def __init__(self, sock):
        self.sock = sock
        self.lock = threading.Lock()
        self.running = True
        self.seq = 1480
        self.clock = datetime.now().replace(hour=9, minute=41, second=33)
        self.pack = bytearray()
        self.ack = 0
        self.inject_fail = False

    def send(self, text):
        with self.lock:
            try:
                self.sock.sendall((text + "\r\n").encode("ascii"))
            except OSError:
                self.running = False

    def days_in_month(self, month, year):
        dim = [31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31]
        if not 1 <= month <= 12:
            return 0
        if month == 2 and (year % 4 == 0 and year % 100 != 0 or year % 400 == 0):
            return 29
        return dim[month - 1]

    def valid(self, p):
        year = 2000 + p[0]
        if p[1] < 1 or p[1] > 12:
            return False
        if p[2] < 1 or p[2] > self.days_in_month(p[1], year):
            return False
        if p[3] < 1 or p[3] > 7:
            return False
        return p[4] <= 23 and p[5] <= 59 and p[6] <= 59

    def rx_thread(self):
        while self.running:
            try:
                data = self.sock.recv(64)
            except OSError:
                break
            if not data:
                break
            for b in data:
                self.ack = (self.ack + 1) % 256
                if b == 0xFF:
                    self.pack.clear()
                    self.send(f"ACK,{self.ack}")
                    continue
                self.pack.append(b)
                if len(self.pack) >= 7:
                    frame = bytes(self.pack[:7])
                    del self.pack[:7]
                    if self.valid(frame):
                        self.clock = datetime(2000 + frame[0], frame[1], frame[2],
                                              frame[4], frame[5], frame[6])
                        self.send("TIME,OK")
                        print(f"[DEV] 校时成功 -> {self.clock:%Y-%m-%d %H:%M:%S}", flush=True)
                    else:
                        self.send("TIME,INVALID")
                        print(f"[DEV] 拒绝非法包 {frame.hex(' ')}", flush=True)

    def tx_thread(self):
        temp, humi = 208, 630
        drift = 1
        while self.running:
            self.seq += 1
            temp += drift
            if temp > 240 or temp < 195:
                drift = -drift
            humi += 2 if self.seq % 3 else -1
            status = STATUS_OK
            if self.inject_fail:
                self.send(f"ERR,{STATUS_TIMEOUT},1")
                time.sleep(2.1)
                continue
            self.send(f"ENV,{self.seq},{temp},{humi},{status},"
                      f"{self.clock:%H:%M:%S}")
            self.clock = self.clock.replace(second=(self.clock.second + 2) % 60)
            time.sleep(2.1)


def handle(conn, addr):
    print(f"[DEV] 客户端接入 {addr}", flush=True)
    dev = Device(conn)
    threading.Thread(target=dev.rx_thread, daemon=True).start()
    threading.Thread(target=dev.tx_thread, daemon=True).start()
    while dev.running:
        time.sleep(0.3)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=9999)
    args = ap.parse_args()
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((args.host, args.port))
    srv.listen(1)
    print(f"[DEV] 假开发板监听 {args.host}:{args.port}", flush=True)
    while True:
        conn, addr = srv.accept()
        threading.Thread(target=handle, args=(conn, addr), daemon=True).start()


if __name__ == "__main__":
    main()
