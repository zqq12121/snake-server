#!/usr/bin/env python3
"""Shared binary protocol helpers matching src/protocol/codec.cpp."""

import struct
from typing import Dict, List, Tuple

PROTOCOL_MAGIC = 0x534E
FRAME_HEADER_FMT = ">HHII"
FRAME_HEADER_SIZE = 12

MSG_C2S_LOGIN = 1
MSG_S2C_LOGIN_RESP = 2
MSG_C2S_HEARTBEAT = 3
MSG_S2C_HEARTBEAT = 4
MSG_C2S_INPUT = 5
MSG_C2S_RESPAWN = 6
MSG_S2C_WORLD_SNAPSHOT = 7
MSG_S2C_LEADERBOARD = 8
MSG_S2C_PLAYER_DEAD = 9

DIR_UP = 0
DIR_DOWN = 1
DIR_LEFT = 2
DIR_RIGHT = 3


def encode_string(s: str) -> bytes:
    raw = s.encode("utf-8")
    return struct.pack(">H", len(raw)) + raw


def encode_frame(msg_id: int, seq: int, payload: bytes = b"") -> bytes:
    header = struct.pack(FRAME_HEADER_FMT, PROTOCOL_MAGIC, msg_id, seq, len(payload))
    return header + payload


class ByteReader:
    def __init__(self, data: bytes):
        self.data = data
        self.pos = 0

    def read_u8(self) -> int:
        v = self.data[self.pos]
        self.pos += 1
        return v

    def read_u16(self) -> int:
        (v,) = struct.unpack_from(">H", self.data, self.pos)
        self.pos += 2
        return v

    def read_u32(self) -> int:
        (v,) = struct.unpack_from(">I", self.data, self.pos)
        self.pos += 4
        return v

    def read_u64(self) -> int:
        (v,) = struct.unpack_from(">Q", self.data, self.pos)
        self.pos += 8
        return v

    def read_string(self) -> str:
        length = self.read_u16()
        s = self.data[self.pos : self.pos + length].decode("utf-8", errors="replace")
        self.pos += length
        return s


def decode_login_resp(payload: bytes) -> Dict[str, int]:
    r = ByteReader(payload)
    return {
        "player_id": r.read_u32(),
        "map_width": r.read_u16(),
        "map_height": r.read_u16(),
        "tick_rate": r.read_u16(),
    }


def decode_snapshot(payload: bytes) -> Dict[str, object]:
    r = ByteReader(payload)
    tick = r.read_u32()
    self_id = r.read_u32()
    self_alive = r.read_u8() != 0
    self_score = r.read_u32()

    snake_count = r.read_u16()
    snakes = []
    for _ in range(snake_count):
        pid = r.read_u32()
        name = r.read_string()
        score = r.read_u32()
        direction = r.read_u8()
        boosting = r.read_u8() != 0
        body_len = r.read_u16()
        body: List[Tuple[int, int]] = []
        for _ in range(body_len):
            body.append((r.read_u16(), r.read_u16()))
        snakes.append(
            {
                "player_id": pid,
                "name": name,
                "score": score,
                "dir": direction,
                "boosting": boosting,
                "body": body,
            }
        )

    food_count = r.read_u16()
    foods = []
    for _ in range(food_count):
        fid = r.read_u32()
        type_id = r.read_u8()
        x = r.read_u16()
        y = r.read_u16()
        foods.append({"food_id": fid, "type_id": type_id, "x": x, "y": y})

    return {
        "tick": tick,
        "self_id": self_id,
        "self_alive": self_alive,
        "self_score": self_score,
        "snakes": snakes,
        "foods": foods,
    }


def decode_leaderboard(payload: bytes) -> Tuple[int, List[Dict[str, object]]]:
    r = ByteReader(payload)
    online = r.read_u32()
    count = r.read_u16()
    entries = []
    for _ in range(count):
        entries.append(
            {
                "player_id": r.read_u32(),
                "name": r.read_string(),
                "score": r.read_u32(),
            }
        )
    return online, entries


def decode_player_dead(payload: bytes) -> Dict[str, object]:
    r = ByteReader(payload)
    return {
        "killer_id": r.read_u32(),
        "final_score": r.read_u32(),
        "reason": r.read_string(),
    }
