#!/usr/bin/env python3
"""
Concurrent Multi-Bot Load Tester for snake_server.

Spawns N async virtual players that connect, login, send periodic steering inputs
and heartbeats, auto-respawn on death, and measure QPS, bandwidth, and RTT percentiles.
"""

import argparse
import asyncio
import random
import struct
import sys
import time
from dataclasses import dataclass, field
from typing import List

from protocol_py import (
    FRAME_HEADER_FMT,
    FRAME_HEADER_SIZE,
    MSG_C2S_HEARTBEAT,
    MSG_C2S_INPUT,
    MSG_C2S_LOGIN,
    MSG_C2S_RESPAWN,
    MSG_S2C_HEARTBEAT,
    MSG_S2C_LOGIN_RESP,
    MSG_S2C_PLAYER_DEAD,
    MSG_S2C_WORLD_SNAPSHOT,
    PROTOCOL_MAGIC,
    encode_frame,
    encode_string,
)


@dataclass
class Stats:
    connected: int = 0
    logged_in: int = 0
    connect_errors: int = 0
    disconnects: int = 0
    frames_sent: int = 0
    frames_recv: int = 0
    snapshots_recv: int = 0
    bytes_sent: int = 0
    bytes_recv: int = 0
    rtt_ms: List[float] = field(default_factory=list)


async def read_frame(reader: asyncio.StreamReader):
    header = await reader.readexactly(FRAME_HEADER_SIZE)
    magic, msg_id, seq, payload_len = struct.unpack(FRAME_HEADER_FMT, header)
    if magic != PROTOCOL_MAGIC:
        raise ValueError(f"Bad magic: {hex(magic)}")
    payload = await reader.readexactly(payload_len) if payload_len > 0 else b""
    return msg_id, seq, payload, FRAME_HEADER_SIZE + payload_len


async def run_bot(bot_idx: int, host: str, port: int, stop_event: asyncio.Event, stats: Stats):
    seq = 1
    try:
        reader, writer = await asyncio.open_connection(host, port)
        stats.connected += 1
    except Exception:
        stats.connect_errors += 1
        return

    def send_raw(msg_id: int, payload: bytes = b""):
        nonlocal seq
        pkt = encode_frame(msg_id, seq, payload)
        seq += 1
        writer.write(pkt)
        stats.frames_sent += 1
        stats.bytes_sent += len(pkt)

    send_raw(MSG_C2S_LOGIN, encode_string(f"Bot_{bot_idx}"))
    await writer.drain()

    dead_state = {"dead": False}

    async def recv_loop():
        try:
            while not stop_event.is_set():
                msg_id, _, payload, raw_len = await asyncio.wait_for(read_frame(reader), timeout=1.0)
                stats.frames_recv += 1
                stats.bytes_recv += raw_len
                if msg_id == MSG_S2C_LOGIN_RESP:
                    stats.logged_in += 1
                elif msg_id == MSG_S2C_WORLD_SNAPSHOT:
                    stats.snapshots_recv += 1
                elif msg_id == MSG_S2C_PLAYER_DEAD:
                    dead_state["dead"] = True
                elif msg_id == MSG_S2C_HEARTBEAT and len(payload) >= 8:
                    (client_ts_us,) = struct.unpack_from(">Q", payload, 0)
                    now_us = int(time.monotonic() * 1_000_000)
                    rtt = (now_us - client_ts_us) / 1000.0
                    if 0.0 <= rtt < 10000.0:
                        stats.rtt_ms.append(rtt)
        except asyncio.TimeoutError:
            if not stop_event.is_set():
                await recv_loop()
        except (asyncio.IncompleteReadError, ConnectionResetError, OSError):
            if not stop_event.is_set():
                stats.disconnects += 1

    async def action_loop():
        rng = random.Random(bot_idx + 1337)
        hb_counter = 0
        while not stop_event.is_set():
            await asyncio.sleep(0.2 + rng.random() * 0.25)
            if stop_event.is_set():
                break
            try:
                if dead_state["dead"]:
                    send_raw(MSG_C2S_RESPAWN)
                    dead_state["dead"] = False
                else:
                    direction = rng.randint(0, 3)
                    boost = 1 if rng.random() < 0.1 else 0
                    send_raw(MSG_C2S_INPUT, struct.pack(">BB", direction, boost))

                hb_counter += 1
                if hb_counter % 3 == 0:
                    ts_us = int(time.monotonic() * 1_000_000)
                    send_raw(MSG_C2S_HEARTBEAT, struct.pack(">Q", ts_us))

                await writer.drain()
            except (ConnectionResetError, BrokenPipeError, OSError):
                break

    recv_task = asyncio.create_task(recv_loop())
    act_task = asyncio.create_task(action_loop())
    await stop_event.wait()

    act_task.cancel()
    recv_task.cancel()
    await asyncio.gather(act_task, recv_task, return_exceptions=True)

    writer.close()
    try:
        await writer.wait_closed()
    except Exception:
        pass


def percentile(values: List[float], p: float) -> float:
    if not values:
        return 0.0
    idx = min(len(values) - 1, int(len(values) * p))
    return values[idx]


async def main_async(args):
    stats = Stats()
    stop_event = asyncio.Event()

    start = time.monotonic()
    tasks = []
    for i in range(args.bots):
        tasks.append(asyncio.create_task(run_bot(i, args.host, args.port, stop_event, stats)))
        if i % 25 == 24:
            await asyncio.sleep(0.02)  # Gentle ramp-up to avoid listen backlog spikes

    await asyncio.sleep(args.duration)
    stop_event.set()
    await asyncio.gather(*tasks, return_exceptions=True)
    elapsed = max(0.001, time.monotonic() - start)

    rtts = sorted(stats.rtt_ms)
    avg_rtt = sum(rtts) / len(rtts) if rtts else 0.0
    p95_rtt = percentile(rtts, 0.95)
    p99_rtt = percentile(rtts, 0.99)

    print("=== Snake Server Load Test Report ===")
    print(f"Target          : {args.host}:{args.port}")
    print(f"Bots            : {args.bots} (connected={stats.connected}, logged_in={stats.logged_in}, errors={stats.connect_errors}, drops={stats.disconnects})")
    print(f"Duration        : {elapsed:.2f} s")
    print(f"Tx Frames / Rate: {stats.frames_sent} ({stats.frames_sent / elapsed:.1f} msg/s, {stats.bytes_sent / 1024.0 / elapsed:.1f} KB/s)")
    print(f"Rx Frames / Rate: {stats.frames_recv} ({stats.frames_recv / elapsed:.1f} msg/s, {stats.bytes_recv / 1024.0 / elapsed:.1f} KB/s)")
    print(f"Snapshots Recv  : {stats.snapshots_recv}")
    print(f"Heartbeat RTT   : avg={avg_rtt:.2f} ms | p95={p95_rtt:.2f} ms | p99={p99_rtt:.2f} ms (samples={len(rtts)})")

    if stats.logged_in < args.bots or stats.connect_errors > 0 or stats.snapshots_recv == 0:
        return 1
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Multi-bot load tester for snake_server")
    parser.add_argument("--host", default="127.0.0.1", help="Server host")
    parser.add_argument("--port", type=int, default=9000, help="Server port")
    parser.add_argument("--bots", type=int, default=50, help="Number of concurrent virtual bots")
    parser.add_argument("--duration", type=float, default=10.0, help="Test duration in seconds")
    args = parser.parse_args()
    return asyncio.run(main_async(args))


if __name__ == "__main__":
    sys.exit(main())
