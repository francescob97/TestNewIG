"""
Test dell'host CIGI finto (geoworld/cigi.py): le misure e gli offset dei
pacchetti come nella ICD di CIGI 3.3, l'ordine dei byte, il messaggio di prova
(lo stesso che il test C++ scrive per conto suo), la lettura delle risposte
dell'IG, la scena, e un giro vero su UDP contro un IG finto.
"""

import os
import socket
import struct
import tempfile
import threading
import unittest

from geoworld import cigi, cli, entitygen

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
FIXTURE = os.path.join(REPO, "Plugins", "GeoWorld", "Source", "GeoTiles", "TestData", "cigi_host_frame.bin")

# Le lunghezze della ICD di CIGI 3.3 (tabella dei pacchetti), scritte a mano.
ICD_SIZES = {
    cigi.IG_CONTROL: 24, cigi.ENTITY_CONTROL: 48, cigi.CONFORMAL_CLAMPED: 24, cigi.COMPONENT_CONTROL: 32,
    cigi.SHORT_COMPONENT_CONTROL: 16, cigi.ARTICULATED_PART: 32, cigi.SHORT_ARTICULATED_PART: 16,
    cigi.RATE_CONTROL: 32, cigi.CELESTIAL_SPHERE: 16, cigi.ATMOSPHERE: 32, cigi.WEATHER_CONTROL: 56,
    cigi.VIEW_CONTROL: 32, cigi.VIEW_DEFINITION: 32, cigi.COLLISION_SEGMENT: 40, cigi.HAT_HOT_REQUEST: 32,
    cigi.LOS_SEGMENT_REQUEST: 64, cigi.LOS_VECTOR_REQUEST: 56, cigi.START_OF_FRAME: 24, cigi.HAT_HOT_RESPONSE: 16,
    cigi.HAT_HOT_EXTENDED: 40, cigi.LOS_RESPONSE: 16, cigi.LOS_EXTENDED: 56, cigi.COLLISION_NOTIFICATION: 16,
}


def free_udp_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class PacketTests(unittest.TestCase):
    def test_sizes_are_the_icd_ones(self):
        self.assertEqual(set(cigi.SIZES), set(ICD_SIZES))
        for code, size in ICD_SIZES.items():
            self.assertEqual(cigi.SIZES[code], size, f"pacchetto {code}")

    def test_magic_number_tells_the_byte_order(self):
        big = cigi.ig_control(77, timestamp=5, timestamp_valid=True)
        little = cigi.ig_control(77, big=False)
        self.assertEqual(big[6:8], b"\x80\x00")
        self.assertEqual(little[6:8], b"\x00\x80")
        self.assertEqual(big[8:12], b"\x00\x00\x00\x4d")
        self.assertEqual(little[8:12], b"\x4d\x00\x00\x00")
        self.assertEqual(big[2], 3)
        # Il byte 4: modo 1 (bit 0-1), timestamp valido (bit 2), versione minore 3 (bit 4-7).
        self.assertEqual(big[4], 0x01 | 0x04 | 0x30)

    def test_entity_control_offsets(self):
        data = cigi.entity_control(513, 45.0, 9.25, 1234.5, yaw=271.0, entity_type=12, parent=9, clamp=2,
                                   collision=True, extrapolation=True, alpha=200)
        self.assertEqual(len(data), 48)
        self.assertEqual(data[0:2], b"\x02\x30")
        self.assertEqual(data[2:4], b"\x02\x01")
        self.assertEqual(data[4], 0x49)   # stato 1, collisione (bit 3), aggancio al suolo 2 (bit 5-6)
        self.assertEqual(data[5], 0x20)   # estrapolazione (bit 5)
        self.assertEqual(data[6], 200)
        self.assertEqual(struct.unpack(">H", data[8:10])[0], 12)
        self.assertEqual(struct.unpack(">H", data[10:12])[0], 9)
        self.assertEqual(struct.unpack(">f", data[20:24])[0], 271.0)
        self.assertEqual(data[24:32], bytes.fromhex("4046800000000000"))   # 45.0 in IEEE 754
        self.assertEqual(struct.unpack(">d", data[40:48])[0], 1234.5)

    def test_bit_fields(self):
        part = cigi.articulated_part(3, 1, yaw=30.0, z=0.5)
        self.assertEqual(part[5], 0x01 | 0x08 | 0x40)   # parte accesa, z, imbardata
        self.assertEqual(struct.unpack(">f", part[16:20])[0], 0.5)
        self.assertEqual(struct.unpack(">f", part[28:32])[0], 30.0)
        short = cigi.short_articulated_part(3, 2, 5, 10.0, part2=4, dof2=6, enabled2=True)
        self.assertEqual(short[6], 5 | (6 << 3) | 0x40 | 0x80)
        weather = cigi.weather_control(4, severity=3, scope=1, cloud_type=7, lightning=True, coverage=60.0)
        self.assertEqual(weather[6], 0x01 | 0x08 | 0x70)
        self.assertEqual(weather[7], 1 | (3 << 2))
        self.assertEqual(struct.unpack(">f", weather[20:24])[0], 60.0)
        sky = cigi.celestial_sphere(14, 30, date=(2025, 6, 15))
        self.assertEqual(struct.unpack(">I", sky[8:12])[0], 6152025)
        self.assertEqual(sky[4], 0x1F)
        request = cigi.los_segment_request(5, (45.0, 9.0, 100.0), (45.1, 9.0, 100.0), period=2)
        self.assertEqual(request[60], 2)

    def test_parse_round_trip_and_errors(self):
        message = cigi.parse_message(cigi.fixture_frame())
        self.assertTrue(message.big)
        self.assertEqual(message.of(cigi.IG_CONTROL)[0]["host_frame"], 42)
        entities = message.of(cigi.ENTITY_CONTROL)
        self.assertEqual([e["entity"] for e in entities], [1, 2])
        self.assertEqual(entities[1]["clamp"], 1)
        self.assertAlmostEqual(entities[0]["lat"], 44.4949)
        odd = cigi.ig_control(1) + bytes([200, 12]) + bytes(10) + cigi.entity_control(4, 1.0, 2.0, 3.0)
        parsed = cigi.parse_message(odd)
        self.assertEqual(parsed.unknown, 1)
        self.assertEqual(parsed.of(cigi.ENTITY_CONTROL)[0]["entity"], 4)
        broken = bytearray(odd)
        broken[6] = 0x12
        with self.assertRaises(ValueError):
            cigi.parse_message(bytes(broken))
        with self.assertRaises(ValueError):
            cigi.parse_message(odd[:-5])
        with self.assertRaises(ValueError):
            cigi.parse_message(cigi.entity_control(1, 0.0, 0.0, 0.0))

    def test_reading_an_ig_reply(self):
        reply = (cigi.start_of_frame(1000, 77) + cigi.hat_hot_extended(1, 1000.0, 160.0, frame_lsn=13)
                 + cigi.los_extended(2, False, 812.5, (45.1, 9.0, 160.0), entity=3))
        message = cigi.parse_message(reply)
        self.assertFalse(message.big)
        self.assertEqual(message.of(cigi.START_OF_FRAME)[0]["ig_frame"], 1000)
        self.assertEqual(message.of(cigi.HAT_HOT_EXTENDED)[0]["hot"], 160.0)
        los = message.of(cigi.LOS_EXTENDED)[0]
        self.assertTrue(los["entity_valid"] and los["range_valid"] and not los["visible"])
        self.assertEqual(los["entity"], 3)
        lines = cigi.describe_reply(message)
        self.assertTrue(any("HAT 1000.0" in line for line in lines))
        self.assertTrue(any("tagliata a 812 m (entita' 3)" in line for line in lines))


class FixtureTests(unittest.TestCase):
    def test_fixture_file_is_current(self):
        with open(FIXTURE, "rb") as handle:
            self.assertEqual(handle.read(), cigi.fixture_frame(),
                             "rigenerare con: geoworld demo-cigi --fixture " + FIXTURE)

    def test_cli_writes_the_fixture(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "frame.bin")
            self.assertEqual(cli.main(["demo-cigi", "--fixture", path]), 0)
            with open(path, "rb") as handle:
                self.assertEqual(handle.read(), cigi.fixture_frame())


class DemoTests(unittest.TestCase):
    def test_frames(self):
        host = cigi.DemoHost(rate=60.0)
        first = cigi.parse_message(host.message(0.0).data)
        second = cigi.parse_message(host.message(1.0 / 60.0).data)
        self.assertEqual(first.packets[0][0], cigi.IG_CONTROL)
        control = second.of(cigi.IG_CONTROL)[0]
        self.assertEqual(control["host_frame"], 2)
        self.assertEqual(control["timestamp"], round((1.0 / 60.0) / 1.0e-5))
        self.assertTrue(control["timestamp_valid"] and control["extrapolation"])
        ids = sorted(e["entity"] for e in first.of(cigi.ENTITY_CONTROL))
        self.assertEqual(ids[:3], [0, 1, 2])
        self.assertIn(cigi.TANK_ID, ids)
        self.assertEqual(len(ids), len(host.scenario.entities) + 1)
        # L'ambiente e le domande al primo frame, non a ogni frame.
        self.assertEqual(len(first.of(cigi.CELESTIAL_SPHERE)), 1)
        self.assertEqual(len(second.of(cigi.CELESTIAL_SPHERE)), 0)
        self.assertEqual(len(first.of(cigi.HAT_HOT_REQUEST)), 1)
        # L'ownship e' il primo aereo del generatore, nello stesso punto.
        record = host.scenario.record(host.scenario.entities[0], 0.0)
        ownship = [e for e in first.of(cigi.ENTITY_CONTROL) if e["entity"] == 0][0]
        self.assertAlmostEqual(ownship["lat"], record.lat, places=12)
        self.assertAlmostEqual(ownship["alt"], record.alt, places=9)
        self.assertAlmostEqual(ownship["yaw"], record.yaw, places=3)
        cars = [e for e in first.of(cigi.ENTITY_CONTROL) if e["type"] == 81]
        self.assertEqual(len(cars), 4)
        self.assertTrue(all(c["clamp"] == 1 for c in cars))

    def test_udp_round_trip_with_a_fake_ig(self):
        ig_port, reply_port = free_udp_port(), free_udp_port()
        ig = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        ig.bind(("127.0.0.1", ig_port))
        ig.settimeout(0.2)
        seen = {"messages": 0, "entities": 0}
        stop = threading.Event()

        def fake_ig():
            frame = 0
            while not stop.is_set():
                try:
                    data, _ = ig.recvfrom(65536)
                except socket.timeout:
                    continue
                message = cigi.parse_message(data)
                seen["messages"] += 1
                seen["entities"] = max(seen["entities"], len(message.of(cigi.ENTITY_CONTROL)))
                frame += 1
                host_frame = message.of(cigi.IG_CONTROL)[0]["host_frame"]
                reply = cigi.start_of_frame(frame, host_frame) + cigi.hat_hot_extended(1, 1500.0, 240.0)
                ig.sendto(reply, ("127.0.0.1", reply_port))

        thread = threading.Thread(target=fake_ig, daemon=True)
        thread.start()
        lines = []
        try:
            sent, received = cigi.run_demo(ig_port=ig_port, reply_port=reply_port, rate=50.0, duration=0.4, report=lines.append)
        finally:
            stop.set()
            thread.join(1.0)
            ig.close()
        self.assertGreaterEqual(sent, 10)
        self.assertGreater(received, 0)
        self.assertGreaterEqual(seen["messages"], 10)
        self.assertEqual(seen["entities"], len(entitygen.demo_scenario().entities) + 1)
        self.assertTrue(any("geo.Cigi.Listen" in line for line in lines))

    def test_rate_is_checked(self):
        with self.assertRaises(ValueError):
            cigi.run_demo(rate=0.0, duration=0.1)


if __name__ == "__main__":
    unittest.main()
