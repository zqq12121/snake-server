#!/usr/bin/env python3
"""
Zero-dependency HTTP + RFC 6455 WebSocket-to-TCP Gateway for snake_server.

Serves the HTML5 Canvas GUI at http://127.0.0.1:8080/ and bridges WebSocket
binary frames on /ws directly to the C++ snake_server binary TCP protocol.
"""

import argparse
import asyncio
import base64
import hashlib
import struct
import sys
from pathlib import Path

WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
FRAME_HEADER_FMT = ">HHII"
FRAME_HEADER_SIZE = 12
PROTOCOL_MAGIC = 0x534E


def build_ws_frame(opcode: int, payload: bytes) -> bytes:
    header = bytearray([0x80 | (opcode & 0x0F)])
    length = len(payload)
    if length < 126:
        header.append(length)
    elif length < 65536:
        header.append(126)
        header.extend(struct.pack(">H", length))
    else:
        header.append(127)
        header.extend(struct.pack(">Q", length))
    return bytes(header) + payload


async def read_ws_frame(reader: asyncio.StreamReader):
    b1, b2 = await reader.readexactly(2)
    opcode = b1 & 0x0F
    masked = (b2 & 0x80) != 0
    length = b2 & 0x7F
    if length == 126:
        (length,) = struct.unpack(">H", await reader.readexactly(2))
    elif length == 127:
        (length,) = struct.unpack(">Q", await reader.readexactly(8))

    if length > 1024 * 1024:
        raise ValueError("WebSocket frame too large")

    mask_key = await reader.readexactly(4) if masked else None
    payload = bytearray(await reader.readexactly(length)) if length > 0 else bytearray()
    if mask_key:
        for i in range(length):
            payload[i] ^= mask_key[i & 3]
    return opcode, bytes(payload)


class WebGateway:
    def __init__(self, tcp_host: str, tcp_port: int, html_path: Path):
        self.tcp_host = tcp_host
        self.tcp_port = tcp_port
        self.html_path = html_path

    async def handle_client(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter):
        try:
            raw_headers = await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), timeout=5.0)
        except Exception:
            writer.close()
            return

        lines = raw_headers.decode("utf-8", errors="replace").split("\r\n")
        if not lines:
            writer.close()
            return

        req_parts = lines[0].split(" ")
        path = req_parts[1] if len(req_parts) >= 2 else "/"

        headers = {}
        for line in lines[1:]:
            if ":" in line:
                k, v = line.split(":", 1)
                headers[k.strip().lower()] = v.strip()

        if headers.get("upgrade", "").lower() == "websocket" and path.startswith("/ws"):
            await self._handle_websocket(reader, writer, headers)
        else:
            await self._handle_http(writer, path)

    async def _handle_http(self, writer: asyncio.StreamWriter, path: str):
        try:
            if path in ("/", "/index.html"):
                body = self.html_path.read_bytes()
                resp = (
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Type: text/html; charset=utf-8\r\n"
                    f"Content-Length: {len(body)}\r\n"
                    "Cache-Control: no-cache\r\n"
                    "Connection: close\r\n\r\n"
                ).encode("utf-8") + body
            else:
                body = b"Not Found"
                resp = (
                    "HTTP/1.1 404 Not Found\r\n"
                    f"Content-Length: {len(body)}\r\n"
                    "Connection: close\r\n\r\n"
                ).encode("utf-8") + body
            writer.write(resp)
            await writer.drain()
        finally:
            writer.close()
            try:
                await writer.wait_closed()
            except Exception:
                pass

    async def _handle_websocket(
        self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter, headers: dict
    ):
        ws_key = headers.get("sec-websocket-key")
        if not ws_key:
            writer.close()
            return

        accept = base64.b64encode(hashlib.sha1((ws_key + WS_GUID).encode("utf-8")).digest()).decode(
            "ascii"
        )
        handshake = (
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Accept: {accept}\r\n\r\n"
        ).encode("utf-8")
        writer.write(handshake)
        await writer.drain()

        try:
            tcp_reader, tcp_writer = await asyncio.open_connection(self.tcp_host, self.tcp_port)
        except OSError as exc:
            print(f"[gateway] Failed to connect to snake_server {self.tcp_host}:{self.tcp_port}: {exc}")
            writer.write(build_ws_frame(0x8, b""))
            await writer.drain()
            writer.close()
            return

        async def ws_to_tcp():
            try:
                while True:
                    opcode, payload = await read_ws_frame(reader)
                    if opcode == 0x8:  # Close
                        break
                    elif opcode == 0x9:  # Ping -> Pong
                        writer.write(build_ws_frame(0xA, payload))
                        await writer.drain()
                    elif opcode == 0x2 and payload:  # Binary frame -> forward to C++ server
                        tcp_writer.write(payload)
                        await tcp_writer.drain()
            except Exception:
                pass

        async def tcp_to_ws():
            try:
                while True:
                    hdr = await tcp_reader.readexactly(FRAME_HEADER_SIZE)
                    magic, _, _, payload_len = struct.unpack(FRAME_HEADER_FMT, hdr)
                    if magic != PROTOCOL_MAGIC:
                        break
                    payload = await tcp_reader.readexactly(payload_len) if payload_len > 0 else b""
                    writer.write(build_ws_frame(0x2, hdr + payload))
                    await writer.drain()
            except Exception:
                pass

        t1 = asyncio.create_task(ws_to_tcp())
        t2 = asyncio.create_task(tcp_to_ws())
        done, pending = await asyncio.wait({t1, t2}, return_when=asyncio.FIRST_COMPLETED)
        for task in pending:
            task.cancel()
        await asyncio.gather(*done, *pending, return_exceptions=True)

        for w in (tcp_writer, writer):
            w.close()
            try:
                await w.wait_closed()
            except Exception:
                pass


async def main_async(args):
    html_path = Path(__file__).resolve().parent / "web_client" / "index.html"
    if not html_path.exists():
        print(f"[gateway] Missing HTML file: {html_path}", file=sys.stderr)
        return 1

    gw = WebGateway(args.server_host, args.server_port, html_path)
    server = await asyncio.start_server(gw.handle_client, args.bind, args.web_port)
    print(f"[gateway] Web GUI ready at: http://127.0.0.1:{args.web_port}")
    print(f"[gateway] Bridging WebSocket /ws -> C++ snake_server {args.server_host}:{args.server_port}")
    async with server:
        await server.serve_forever()
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Web GUI + WebSocket-to-TCP gateway for snake_server")
    parser.add_argument("--bind", default="127.0.0.1", help="HTTP/WS bind host")
    parser.add_argument("--web-port", type=int, default=8080, help="HTTP/WS listen port")
    parser.add_argument("--server-host", default="127.0.0.1", help="C++ snake_server host")
    parser.add_argument("--server-port", type=int, default=9000, help="C++ snake_server port")
    args = parser.parse_args()
    try:
        return asyncio.run(main_async(args))
    except KeyboardInterrupt:
        print("\n[gateway] Stopped.")
        return 0


if __name__ == "__main__":
    sys.exit(main())
