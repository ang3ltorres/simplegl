#!/usr/bin/env python3
"""Serve a simplegl web build and relay same-origin WebSocket rooms on a trusted LAN."""

import argparse
import asyncio
import mimetypes
import re
import struct
from pathlib import Path
from urllib.parse import unquote, urlsplit

from websockets.asyncio.server import serve
from websockets.datastructures import Headers
from websockets.exceptions import ConnectionClosed
from websockets.http11 import Response

CONNECT, DROP, PACKET = range(3)
MAX_PAYLOAD = 1200
ROOM = re.compile(r"/simplegl/([1-9][0-9]{0,4})/(host|join)/([0-9]{1,10})")


def event(kind, peer, data=0):
    return struct.pack("<BBI", kind, peer, data)


class Room:
    def __init__(self, host, capacity):
        self.host = host
        self.capacity = capacity
        self.guests = {}

    async def run_host(self):
        async for frame in self.host:
            if not valid(frame):
                return
            guest = self.guests.get(frame[1])
            if guest is None:
                continue  # A packet crossed a disconnect.
            try:
                await guest.send(bytes((frame[0], 0)) + frame[2:])
                if frame[0] == DROP:
                    await guest.close()
            except ConnectionClosed:
                continue

    async def run_guest(self, guest, data):
        slot = next((i for i in range(self.capacity) if i not in self.guests), None)
        if slot is None:
            await guest.close(1008, "Room full")
            return
        self.guests[slot] = guest
        reason = 0
        try:
            await self.host.send(event(CONNECT, slot, data))
            await guest.send(event(CONNECT, 0))
            async for frame in guest:
                if not valid(frame) or frame[1]:
                    return
                if frame[0] == DROP:
                    reason = int.from_bytes(frame[2:], "little")
                    break
                # The relay assigns the sender, never the guest.
                await self.host.send(bytes((PACKET, slot)) + frame[2:])
        finally:
            del self.guests[slot]
            await self.host.send(event(DROP, slot, reason))


def valid(frame):
    return (isinstance(frame, bytes) and len(frame) > 2 and
            (frame[0] == PACKET or (frame[0] == DROP and len(frame) == 6)))


async def run(root, bind, port):
    rooms = {}

    async def request(connection, req):
        if "Upgrade" in req.headers:
            if not ROOM.fullmatch(req.path):
                return connection.respond(404, "Unknown endpoint")
            if req.headers.get("Origin") != "http://" + req.headers["Host"]:
                return connection.respond(403, "Open the game from this server")
            return None
        path = unquote(urlsplit(req.path).path).lstrip("/") or "index.html"
        try:
            file = (root / path).resolve()
            if not file.is_relative_to(root) or not file.is_file():
                return connection.respond(404, "No such file")
            data = await asyncio.to_thread(file.read_bytes)
        except (OSError, ValueError):
            return connection.respond(404, "No such file")
        mime = mimetypes.guess_type(file.name)[0] or "application/octet-stream"
        headers = Headers({"Content-Type": mime, "Content-Length": str(len(data)),
                           "Cache-Control": "no-cache", "Connection": "close"})
        return Response(200, "OK", headers, data)

    async def relay(socket):
        number, role, value = ROOM.fullmatch(socket.request.path).groups()
        value = int(value)
        room = rooms.get(number)
        try:
            if int(number) > 65535 or value > 0xffffffff:
                await socket.close(1008, "Invalid room settings")
            elif role == "join" and room:
                await room.run_guest(socket, value)
            elif role == "host" and not room and 1 <= value <= 255:
                room = rooms[number] = Room(socket, value)
                try:
                    await room.run_host()
                finally:
                    del rooms[number]
                    await asyncio.gather(*(guest.close() for guest in room.guests.values()))
            else:
                await socket.close(1008, "Room unavailable")
        except ConnectionClosed:
            pass

    async with serve(relay, bind, port, process_request=request, compression=None,
                     max_size=MAX_PAYLOAD + 2, close_timeout=2) as server:
        print(f"Serving {root} at http://{bind}:{port}/", flush=True)
        await server.serve_forever()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="Directory containing index.html")
    parser.add_argument("--bind", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8000)
    args = parser.parse_args()
    if not args.directory.is_dir():
        parser.error("Build the web target first")
    try:
        asyncio.run(run(args.directory.resolve(), args.bind, args.port))
    except KeyboardInterrupt:
        pass
