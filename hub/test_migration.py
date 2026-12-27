import copy
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import patch
from hub import migration
from hub.mixed.inventory import identities, check_mapping
from hub.mixed.revision import REVISION
from hub.ota.maintenance import check_ownership, switch


class Migration(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        inventory = {f"Room {slot}": slot for slot in range(1, 13)}
        (self.folder / "zones").write_text(json.dumps(inventory))
        table = dict(
            devices={str(i): [100 + i, str(i)] for i in inventory.values()},
            revdev={str(i + 100): str(i) for i in inventory.values()},
        )
        (self.folder / "devices").write_text(json.dumps(table))
        self.ids = identities(self.folder, inventory)
        self.mapping = dict(
            inventory=inventory, migrated={}, writes=True, finalised=False
        )
        self.state = dict(
            mapping=self.mapping,
            ids=self.ids,
            cloud=True,
            links=list(self.ids.values()),
            free=2**27,
            offline=[],
            overrides=[],
            timers=[2, 3],
            targets={},
            outputs={},
            blocks={},
        )
        for name, slot in inventory.items():
            b = bytearray(54)
            b[0], b[36], b[13] = REVISION, 12, 18
            b[6] = int(slot not in self.state["timers"])
            self.state["targets"][str(slot)] = "18.0" if b[6] else None
            self.state["outputs"][str(slot)] = [False, False]
            self.state["blocks"][self.ids[name]] = [b.hex()] + ["00"] * 9

    def test_incremental_then_finalise(self):
        m = self.mapping
        for zone, address in self.ids.items():
            with self.assertRaises(ValueError):
                switch(copy.deepcopy(m), None, None, self.folder)
            switch(m, zone, address, self.folder)
            self.assertFalse(m["finalised"])
            with self.assertRaises(ValueError):
                switch(m, zone, address, self.folder)
        with (
            patch.object(migration, "status", return_value=self.state),
            patch.object(migration, "route") as route,
        ):
            migration.finalise(SimpleNamespace(write=False))
            route.assert_not_called()
            migration.finalise(SimpleNamespace(write=True))
            route.assert_called_once()
        switch(m, None, None, self.folder)
        self.assertEqual(len(check_mapping(self.folder, json.loads(json.dumps(m)))), 12)
        with self.assertRaises(ValueError):
            switch(m, None, None, self.folder)

    def test_post_boot_check(self):
        self.mapping.update(migrated=self.ids.copy(), finalised=True)
        self.state["radio"] = True
        with patch.object(migration, "status", return_value=self.state) as read:
            migration.checked_status(None)
            self.assertEqual(list(read.call_args.args[1]), list(self.ids.values()))
            self.state["radio"] = False
            with self.assertRaisesRegex(ValueError, "radio"):
                migration.checked_status(None)
            self.state["radio"] = True
            self.state["blocks"][self.ids["Room 3"]].pop()
            with self.assertRaisesRegex(ValueError, "revision"):
                migration.checked_status(None)

    def test_wrong_identity(self):
        with self.assertRaises(ValueError):
            switch(self.mapping, "Room 1", self.ids["Room 2"], self.folder)

    def test_live_temperature_required_for_heating_only(self):
        def status(zone, primary, selection=0, floor=255):
            blocks = self.state["blocks"][self.ids[zone]]
            b = bytearray.fromhex(blocks[0])
            b[11:13], b[35], b[28] = primary, selection, floor
            blocks[0] = b.hex()

        status("Room 2", bytes([255, 255]))
        migration.validate(self.state, ["Room 2"])
        for missing in (bytes([255, 255]), bytes([22, 10])):
            status("Room 1", missing)
            with self.assertRaisesRegex(ValueError, "primary temperature"):
                migration.validate(self.state, ["Room 1"])
        status("Room 1", bytes([22, 2]), 3)
        with self.assertRaisesRegex(ValueError, "floor temperature"):
            migration.validate(self.state, ["Room 1"])
        status("Room 1", bytes([22, 2]), 3, 21)
        migration.validate(self.state, ["Room 1"])

    def test_overrides_are_informational(self):
        from hub.mixed.observe import overrides

        clear = dict(HOLD_ON=False, TEMPORARY_SET_FLAG=False, HOLD_TIME="0:00")
        self.assertEqual(overrides({1: clear}), [])
        slots = overrides(
            {
                1: clear,
                2: dict(clear, HOLD_ON=True),
                9: dict(clear, TEMPORARY_SET_FLAG=True),
                12: dict(clear, HOLD_TIME="0:58"),
            }
        )
        self.assertEqual(slots, [2, 9, 12])
        migration.healthy(dict(self.state, overrides=slots))

    def test_health(self):
        for field, value in [("cloud", False), ("offline", [2]), ("free", 0)]:
            with self.assertRaises(ValueError):
                migration.healthy(dict(self.state, **{field: value}))
        for field in ("targets", "outputs", "ids", "timers"):
            with self.assertRaises(ValueError):
                migration.unchanged(self.state, dict(self.state, **{field: {}}))

    def test_stale_revision_and_mode(self):
        migration.validate(self.state, self.ids)
        for index, value in [(0, 35), (6, 0), (36, 11), (13, 19)]:
            state = copy.deepcopy(self.state)
            blocks = state["blocks"][self.ids["Room 1"]]
            b = bytearray.fromhex(blocks[0])
            b[index] = value
            blocks[0] = b.hex()
            with self.assertRaises(ValueError):
                migration.validate(state, self.ids)

    def test_independent_handover_and_optional_connection(self):
        zone = "Room 1"
        address = self.ids[zone]
        args = SimpleNamespace(site=self.folder, zone=zone, write=True)
        app = self.folder / "build/firmware/neostat.bin"
        app.parent.mkdir(parents=True)
        app.write_bytes(b"app")
        (self.folder / "stock-pan").write_text("01" * 8)
        app.with_suffix(".ota").write_bytes(b"image")
        with (
            patch.object(migration, "ROOT", self.folder),
            patch.object(migration, "status", return_value=self.state),
            patch.object(migration, "display"),
            patch.object(migration, "verify_shared"),
            patch.object(migration, "maintenance") as send,
            patch.object(migration, "route") as route,
            patch.object(
                migration.sp,
                "run",
                side_effect=AssertionError("unexpected external call"),
            ),
        ):
            self.state["links"] = []
            migration.migrate(args)
            route.assert_not_called()
            data = send.call_args.args[1]
            self.assertEqual(data[:8], bytes([1]) * 8)
            self.assertEqual(data[8:16], bytes.fromhex(address[2:])[::-1])
            self.assertEqual(data[16:], b"image")
            self.assertEqual([c.args[2] for c in send.call_args_list], ["--check", ""])
            self.state["offline"] = [1]
            with self.assertRaises(ValueError):
                migration.migrate(args)
            with self.assertRaisesRegex(ValueError, "pairing"):
                migration.connect(args)
            args.zone = "Room 2"
            args.write = False
            migration.migrate(args)
            self.assertEqual(send.call_args.args[2], "--check")
            args.zone = zone
            args.write = True
            self.state["links"] = [address]
            route.side_effect = TimeoutError
            with self.assertRaises(TimeoutError):
                migration.connect(args)
            self.mapping["migrated"][zone] = address
            self.state["offline"] = []
            migration.connect(args)
            route.assert_called_once()
            self.assertEqual(send.call_count, 3)
            self.assertFalse((self.folder / "pending.json").exists())

    def test_unconfirmed_transfer_blocks_another_send(self):
        (self.folder / "pending.json").write_text("{}")
        args = SimpleNamespace(site=self.folder, zone="Room 1", write=True)
        with (
            patch.object(migration, "status", return_value=self.state),
            patch.object(migration, "maintenance") as send,
        ):
            with self.assertRaisesRegex(ValueError, "pending"):
                migration.migrate(args)
            send.assert_not_called()

    def application(self):
        from firmware.ota import BASE
        import struct

        image = bytearray(512)
        image[16:20] = bytes.fromhex("a70a0801")
        image[72:84] = b"\xff" * 12
        struct.pack_into("<I", image, 0x94, BASE + len(image))
        return bytes(image)

    def test_universal_image_and_target_separation(self):
        from firmware.ota import package, verify_shared, APP_SIZE

        image = self.application()
        wire = package(image)
        self.assertEqual(len(wire), 166718)
        tail = 62 + 144 + APP_SIZE + 81 * 8 - 128 + 8
        self.assertEqual(wire[tail : tail + 36], b"\xff" * 36)
        verify_shared(wire, image)
        with self.assertRaises(ValueError):
            verify_shared(wire[:tail] + bytes(36) + wire[tail + 36 :], image)

    def test_sender_envelope_excludes_destination(self):
        from firmware import ota
        from hub.ota.maintenance import check_input
        import sys

        image = self.application()
        wire = ota.package(image)
        header = b"original" + bytes(range(8))
        with (
            patch.dict(sys.modules, ota=ota),
            patch.object(Path, "read_bytes", return_value=image),
        ):
            check_input(header + wire, [])
            with self.assertRaises(ValueError):
                check_input(header + b"selector" + wire, [])

    def test_retired_radio_requires_idle_port_and_no_worker(self):
        from hub.mixed.observe import radio_off

        worker = self.folder / "comm"
        worker.write_text("hmmlx\n")
        with (
            patch.object(Path, "exists", return_value=True),
            patch("hub.mixed.observe.owner", return_value=[25]) as owners,
            patch.object(Path, "glob", return_value=[worker]),
        ):
            with self.assertRaisesRegex(ValueError, "serial port"):
                radio_off()
            owners.return_value = []
            with self.assertRaisesRegex(ValueError, "worker"):
                radio_off()
            worker.write_text("heatmiserapp\n")
            self.assertTrue(radio_off())

    def test_startup_repeats_reads_without_rewriting_the_route(self):
        before = copy.deepcopy(self.state)
        self.mapping["migrated"]["Room 1"] = self.ids["Room 1"]
        self.state["radio"] = False
        failure = subprocess.CalledProcessError(1, "read")
        with (
            patch.object(migration.time, "sleep"),
            patch.object(migration, "maintenance") as send,
            patch.object(migration, "display"),
            patch.object(
                migration,
                "status",
                side_effect=[failure, self.state, failure, self.state, self.state],
            ) as read,
        ):
            migration.route(None, before, "Room 1")
            send.assert_called_once()
            self.assertEqual(read.call_count, 5)

    def test_route_after_stock_radio_exits(self):
        namespace = SimpleNamespace(
            samefile=lambda path: path in ("/proc/20/ns/pid", "/proc/21/ns/pid")
        )
        check_ownership(namespace, 20, [], routing=True)
        check_ownership(namespace, 20, [21], routing=False)
        for app, owners, routing in [
            (20, [], False),
            (20, [22], True),
            (20, [21, 22], True),
            (22, [], True),
        ]:
            with self.assertRaises(RuntimeError):
                check_ownership(namespace, app, owners, routing=routing)
        with self.assertRaises(RuntimeError):
            check_ownership(
                SimpleNamespace(samefile=lambda _: True), 20, [], routing=True
            )

    def test_transfer(self):
        exe = self.folder / "transfer"
        subprocess.run(
            [
                "cc",
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                f"-DNEO_REVISION={REVISION}",
                Path(__file__).parent / "ota/test_transfer.c",
                "-o",
                exe,
            ],
            check=True,
        )
        subprocess.run([exe], check=True)
