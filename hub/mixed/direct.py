"""One authenticated converter, one in-flight transaction, no offline queue."""

import json
import os
from pathlib import Path
import secrets
import select
import socket
import ssl
import sys
import time
from threading import Thread

from adapter import BLOCK_SIZES, field_allowed, confirmed


def receive(stream):
    line = stream.readline(1025)
    if len(line) > 1024 or not line.endswith(b"\n"):
        raise ValueError("Incomplete frame")
    value = json.loads(line)
    if not isinstance(value, dict):
        raise ValueError("Expected object")
    return value


def send(sock, message):
    sock.sendall(json.dumps(message, separators=(",", ":")).encode() + b"\n")


def validate(command, writable):
    block = command.get("block")
    if type(block) is not int or block not in BLOCK_SIZES:
        raise ValueError("Unsupported block")
    if set(command) == {"block"}:
        return block
    if writable and set(command) == {"block", "offset", "hex", "before"}:
        offset = command["offset"]
        if (
            type(offset) is not int
            or not isinstance(command["hex"], str)
            or not field_allowed(block, offset, len(bytes.fromhex(command["hex"])))
            or not isinstance(command["before"], str)
            or len(bytes.fromhex(command["before"])) != BLOCK_SIZES[block]
        ):
            raise ValueError("Invalid field edit")
        return block
    if not writable or block != 257 or set(command) != {"block", "target", "before"}:
        raise ValueError("Only normal targets can be changed")
    target = command["target"]
    before = command["before"]
    if (
        type(target) not in (float, int)
        or not (5 <= target <= 30 or 41 <= target <= 86)
        or target * 2 % 1
        or not isinstance(before, str)
        or len(before) != 108
        or len(bytes.fromhex(before)) != 54
    ):
        raise ValueError("Invalid edit")
    return block


def transaction(peer, stream, command, writable):
    poll = command == {"block": 257, "poll": True} and command.get("poll") is True
    if poll:
        command = {"block": 257}
    block = validate(command, writable)
    nonce = secrets.token_hex(16)
    request = dict(id=nonce, until=int(time.time() * 1000) + 6000, command=command)
    if poll:
        request["poll"] = True
    send(peer, request)
    result = receive(stream)
    if result.get("id") != nonce or result.get("block") != block:
        raise ValueError("Unexpected reply")
    if result.get("error"):
        return {"error": 1}
    raw = result.get("hex")
    if not isinstance(raw, str) or len(bytes.fromhex(raw)) != BLOCK_SIZES[block]:
        raise ValueError("Invalid payload")
    if "target" in command:
        data = bytes.fromhex(raw)
        if data[13] + data[14] / 10 != command["target"]:
            raise ValueError("Target mismatch")
    if "offset" in command:
        pos, value = command["offset"], bytes.fromhex(command["hex"])
        if not confirmed(block, pos, value, bytes.fromhex(raw)):
            raise ValueError("Readback mismatch")
    reply = {"block": block, "hex": raw}
    if poll and result.get("clockChanged") is True:
        reply["clockChanged"] = True
    return reply


def session(peer, folder, addresses, writable):
    peer.settimeout(7)
    with peer.makefile("rb") as stream, socket.socket(socket.AF_UNIX) as local:
        hello = receive(stream)
        ieee = hello.get("pilot")
        if hello != {"pilot": ieee, "version": 1} or ieee not in addresses:
            raise ValueError("Unexpected converter")
        path = folder / (ieee + ".sock")
        local.bind(str(path))
        try:
            path.chmod(0o600)
            local.listen(1)
            print("Converter connected", flush=True)
            while True:
                ready = select.select([peer, local], [], [], 25)[0]
                if peer in ready:
                    return
                if not ready:
                    send(peer, {"ping": True})
                    if receive(stream) != {"pong": True}:
                        return
                    continue
                with local.accept()[0] as client:
                    client.settimeout(1)
                    with client.makefile("rb") as source:
                        command = receive(source)
                    reply = transaction(peer, stream, command, writable)
                    send(client, reply)
                    if "target" in command:
                        print(
                            "Target read back" if "hex" in reply else "Target declined",
                            flush=True,
                        )
        finally:
            path.unlink(missing_ok=True)


def serve(folder, path):
    settings = json.loads((folder / "direct.json").read_text())
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_3
    context.load_cert_chain(folder / "hub.crt", folder / "hub.key")
    context.load_verify_locations(folder / "ca.crt")
    context.verify_mode = ssl.CERT_REQUIRED
    addresses = settings["addresses"]
    for ieee in addresses:
        old = path / (ieee + ".sock")
        if old.is_socket():
            old.unlink()

    def connect(client):
        with client:
            client.settimeout(5)
            try:
                with context.wrap_socket(client, server_side=True) as peer:
                    session(peer, path, addresses, settings["writes"] is True)
            except (OSError, ValueError) as exc:
                print("Session closed", type(exc).__name__, flush=True)

    with socket.create_server((settings["bind"], settings["port"])) as server:
        while True:
            client, addr = server.accept()
            if addr[0] == settings["peer"]:
                Thread(target=connect, args=(client,), daemon=True).start()
            else:
                client.close()


if __name__ == "__main__":
    os.umask(0o077)
    serve(Path(sys.argv[1]), Path(sys.argv[2]))
