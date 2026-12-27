"""Exercise the production converter protocol without a thermostat."""
import io
import json
import unittest
from unittest.mock import patch

from mixed.direct import receive, transaction, validate
from adapter import BLOCK_SIZES


class Peer:
    def __init__(self):
        self.sent = []

    def sendall(self, data):
        self.sent.append(json.loads(data))


class DirectTest(unittest.TestCase):
    def setUp(self):
        self.peer = Peer()
        self.edit = dict(block=257, before="00" * 54, target=16.5)
        self.payload = bytearray(54)
        self.payload[13:15] = bytes([16, 5])

    def exchange(self, **kwargs):
        reply = dict(id="nonce", block=257, hex=self.payload.hex())
        reply.update(kwargs)
        with patch("mixed.direct.secrets.token_hex", return_value="nonce"):
            return transaction(self.peer, io.BytesIO(json.dumps(reply).encode() + b"\n"),
                               self.edit, True)

    def test_clock_notification_only_on_mapped_poll(self):
        for poll in (False, True):
            command = {"block": 257}
            if poll:
                command["poll"] = True
            result = dict(id="nonce", block=257, hex=self.payload.hex(), clockChanged=True)
            stream = io.BytesIO(json.dumps(result).encode() + b"\n")
            with patch("mixed.direct.secrets.token_hex", return_value="nonce"):
                reply = transaction(self.peer, stream, command, True)
            self.assertEqual(self.peer.sent[-1]["command"], {"block": 257})
            self.assertEqual(self.peer.sent[-1].get("poll", False), poll)
            self.assertEqual(reply.get("clockChanged", False), poll)

    def test_read_only(self):
        for block in BLOCK_SIZES:
            self.assertEqual(validate(dict(block=block), False), block)
        with self.assertRaises(ValueError):
            validate(self.edit, False)

    def test_reject_invalid_commands(self):
        for overrides in (dict(block=258), dict(block=267), dict(target=True),
                          dict(target=4), dict(target=30.5), dict(target=16.2),
                          dict(before="ff"), dict(before="zz" * 54), dict(offset=45)):
            with self.subTest(keys=list(overrides)), self.assertRaises(ValueError):
                validate(self.edit | overrides, True)

    def test_readback(self):
        with patch("mixed.direct.time.time", return_value=100):
            self.assertEqual(self.exchange()["hex"], self.payload.hex())
        self.assertEqual(self.peer.sent, [dict(id="nonce", until=106000, command=self.edit)])

    def test_invalid_reply_never_replayed(self):
        for changes in (dict(id="previous"), dict(block=258), dict(hex="ff"),
                        dict(hex="00" * 54)):
            self.peer.sent.clear()
            with self.assertRaises(ValueError):
                self.exchange(**changes)
            self.assertEqual(len(self.peer.sent), 1)

    def test_declined_edit(self):
        self.assertEqual(self.exchange(error=True), {"error": 1})

    def test_incomplete_or_oversized_frame(self):
        for data in (b"{}", b"", b"[]\n", b" " * 1024 + b"{}\n"):
            with self.assertRaises(ValueError):
                receive(io.BytesIO(data))
