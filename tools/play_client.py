#!/usr/bin/env python3
"""
Interactive Multiplayer Terminal Client (Python stdlib curses, zero external deps).

Controls:
  W/A/S/D or Arrow keys : Change direction
  SPACE                 : Toggle speed boost (requires length > initial length)
  R                     : Respawn after death
  Q                     : Quit
"""

import argparse
import curses
import socket
import struct
import sys
import threading
import time

from protocol_py import (
    DIR_DOWN,
    DIR_LEFT,
    DIR_RIGHT,
    DIR_UP,
    FRAME_HEADER_FMT,
    FRAME_HEADER_SIZE,
    MSG_C2S_HEARTBEAT,
    MSG_C2S_INPUT,
    MSG_C2S_LOGIN,
    MSG_C2S_RESPAWN,
    MSG_S2C_HEARTBEAT,
    MSG_S2C_LEADERBOARD,
    MSG_S2C_LOGIN_RESP,
    MSG_S2C_PLAYER_DEAD,
    MSG_S2C_WORLD_SNAPSHOT,
    PROTOCOL_MAGIC,
    decode_leaderboard,
    decode_login_resp,
    decode_player_dead,
    decode_snapshot,
    encode_frame,
    encode_string,
)


def recv_exact(sock: socket.socket, n: int) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise ConnectionError("Server closed connection")
        buf.extend(chunk)
    return bytes(buf)


class SnakeClient:
    def __init__(self, host: str, port: int, name: str):
        self.host = host
        self.port = port
        self.name = name
        self.sock = socket.create_connection((host, port), timeout=5.0)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock.settimeout(None)

        self.lock = threading.Lock()
        self.running = True
        self.seq = 1

        self.player_id = 0
        self.map_width = 80
        self.map_height = 40
        self.tick_rate = 10
        self.snapshot = None
        self.leaderboard = []
        self.online_count = 0
        self.death_msg = ""
        self.rtt_ms = 0.0
        self.current_dir = DIR_RIGHT
        self.boosting = False

    def send(self, msg_id: int, payload: bytes = b""):
        with self.lock:
            pkt = encode_frame(msg_id, self.seq, payload)
            self.seq += 1
        try:
            self.sock.sendall(pkt)
        except OSError:
            self.running = False

    def start(self):
        self.send(MSG_C2S_LOGIN, encode_string(self.name))
        threading.Thread(target=self._recv_thread, daemon=True).start()
        threading.Thread(target=self._heartbeat_thread, daemon=True).start()

    def _heartbeat_thread(self):
        while self.running:
            ts_us = int(time.monotonic() * 1_000_000)
            self.send(MSG_C2S_HEARTBEAT, struct.pack(">Q", ts_us))
            time.sleep(2.0)

    def _recv_thread(self):
        try:
            while self.running:
                hdr = recv_exact(self.sock, FRAME_HEADER_SIZE)
                magic, msg_id, _, payload_len = struct.unpack(FRAME_HEADER_FMT, hdr)
                if magic != PROTOCOL_MAGIC:
                    break
                payload = recv_exact(self.sock, payload_len) if payload_len > 0 else b""
                with self.lock:
                    if msg_id == MSG_S2C_LOGIN_RESP:
                        info = decode_login_resp(payload)
                        self.player_id = info["player_id"]
                        self.map_width = info["map_width"]
                        self.map_height = info["map_height"]
                        self.tick_rate = info["tick_rate"]
                    elif msg_id == MSG_S2C_WORLD_SNAPSHOT:
                        self.snapshot = decode_snapshot(payload)
                        if self.snapshot["self_alive"]:
                            self.death_msg = ""
                    elif msg_id == MSG_S2C_LEADERBOARD:
                        self.online_count, self.leaderboard = decode_leaderboard(payload)
                    elif msg_id == MSG_S2C_PLAYER_DEAD:
                        info = decode_player_dead(payload)
                        self.death_msg = (
                            f"YOU DIED ({info['reason']}) | Final Score: {info['final_score']} "
                            f"| Press [R] to Respawn"
                        )
                    elif msg_id == MSG_S2C_HEARTBEAT and len(payload) >= 8:
                        (ts_us,) = struct.unpack_from(">Q", payload, 0)
                        self.rtt_ms = (int(time.monotonic() * 1_000_000) - ts_us) / 1000.0
        except Exception:
            self.running = False

    def close(self):
        self.running = False
        try:
            self.sock.close()
        except OSError:
            pass


def run_ui(stdscr, client: SnakeClient):
    curses.curs_set(0)
    stdscr.nodelay(True)
    stdscr.timeout(50)

    if curses.has_colors():
        curses.start_color()
        curses.use_default_colors()
        curses.init_pair(1, curses.COLOR_GREEN, -1)   # Self snake
        curses.init_pair(2, curses.COLOR_CYAN, -1)    # Other snakes
        curses.init_pair(3, curses.COLOR_RED, -1)     # Normal food
        curses.init_pair(4, curses.COLOR_YELLOW, -1)  # Special / drop food
        curses.init_pair(5, curses.COLOR_MAGENTA, -1) # Rare orb

    food_chars = {1: ("*", 3), 2: ("$", 4), 3: ("@", 5), 4: ("+", 4)}

    while client.running:
        key = stdscr.getch()
        if key in (ord("q"), ord("Q")):
            break
        elif key in (ord("w"), ord("W"), curses.KEY_UP):
            client.current_dir = DIR_UP
            client.send(MSG_C2S_INPUT, struct.pack(">BB", client.current_dir, int(client.boosting)))
        elif key in (ord("s"), ord("S"), curses.KEY_DOWN):
            client.current_dir = DIR_DOWN
            client.send(MSG_C2S_INPUT, struct.pack(">BB", client.current_dir, int(client.boosting)))
        elif key in (ord("a"), ord("A"), curses.KEY_LEFT):
            client.current_dir = DIR_LEFT
            client.send(MSG_C2S_INPUT, struct.pack(">BB", client.current_dir, int(client.boosting)))
        elif key in (ord("d"), ord("D"), curses.KEY_RIGHT):
            client.current_dir = DIR_RIGHT
            client.send(MSG_C2S_INPUT, struct.pack(">BB", client.current_dir, int(client.boosting)))
        elif key == ord(" "):
            client.boosting = not client.boosting
            client.send(MSG_C2S_INPUT, struct.pack(">BB", client.current_dir, int(client.boosting)))
        elif key in (ord("r"), ord("R")):
            client.send(MSG_C2S_RESPAWN)

        stdscr.erase()
        max_y, max_x = stdscr.getmaxyx()

        with client.lock:
            snap = client.snapshot
            lb = list(client.leaderboard)
            online = client.online_count
            death_msg = client.death_msg
            rtt = client.rtt_ms
            map_w = client.map_width
            map_h = client.map_height
            pid = client.player_id

        # Header bar
        score = snap["self_score"] if snap else 0
        boost_str = "BOOST:ON" if client.boosting else "BOOST:OFF"
        header = (
            f" Snake Server | {client.name} (id={pid}) | Score:{score} | {boost_str} | "
            f"Online:{online} | RTT:{rtt:.1f}ms | WASD/Arrows Space:Boost R:Respawn Q:Quit"
        )
        stdscr.addnstr(0, 0, header, max_x - 1)

        view_w = min(map_w, max(10, max_x - 26))
        view_h = min(map_h, max(10, max_y - 4))

        # Camera centered on self snake head
        cam_x, cam_y = max(0, (map_w - view_w) // 2), max(0, (map_h - view_h) // 2)
        if snap:
            for s in snap["snakes"]:
                if s["player_id"] == pid and s["body"]:
                    hx, hy = s["body"][0]
                    cam_x = max(0, min(map_w - view_w, hx - view_w // 2))
                    cam_y = max(0, min(map_h - view_h, hy - view_h // 2))
                    break

        # Draw viewport border
        for x in range(view_w + 2):
            if 1 < max_y and x < max_x - 1:
                stdscr.addch(1, x, "#")
            if view_h + 2 < max_y and x < max_x - 1:
                stdscr.addch(view_h + 2, x, "#")
        for y in range(1, view_h + 3):
            if y < max_y:
                stdscr.addch(y, 0, "#")
                if view_w + 1 < max_x - 1:
                    stdscr.addch(y, view_w + 1, "#")

        if snap:
            for f in snap["foods"]:
                sx = f["x"] - cam_x
                sy = f["y"] - cam_y
                if 0 <= sx < view_w and 0 <= sy < view_h:
                    ch, col = food_chars.get(f["type_id"], ("*", 3))
                    stdscr.addch(sy + 2, sx + 1, ch, curses.color_pair(col))

            for s in snap["snakes"]:
                is_self = s["player_id"] == pid
                col = curses.color_pair(1 if is_self else 2)
                for idx, (bx, by) in enumerate(s["body"]):
                    sx = bx - cam_x
                    sy = by - cam_y
                    if 0 <= sx < view_w and 0 <= sy < view_h:
                        ch = "@" if (idx == 0 and is_self) else ("O" if idx == 0 else "o")
                        stdscr.addch(sy + 2, sx + 1, ch, col)

        # Sidebar leaderboard
        side_x = view_w + 4
        if side_x + 18 < max_x:
            stdscr.addnstr(1, side_x, "=== Leaderboard ===", max_x - side_x - 1)
            for idx, entry in enumerate(lb[: min(10, view_h)]):
                marker = ">" if entry["player_id"] == pid else " "
                line = f"{marker}{idx + 1}. {entry['name'][:10]:10s} {entry['score']:4d}"
                stdscr.addnstr(2 + idx, side_x, line, max_x - side_x - 1)

        if death_msg and view_h + 3 < max_y:
            stdscr.addnstr(view_h + 3, 1, death_msg, max_x - 2, curses.A_BOLD)

        stdscr.refresh()


def main() -> int:
    parser = argparse.ArgumentParser(description="Interactive terminal client for snake_server")
    parser.add_argument("--host", default="127.0.0.1", help="Server host")
    parser.add_argument("--port", type=int, default=9000, help="Server port")
    parser.add_argument("--name", default="Player", help="Player display name")
    args = parser.parse_args()

    client = SnakeClient(args.host, args.port, args.name)
    client.start()
    try:
        curses.wrapper(run_ui, client)
    finally:
        client.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
