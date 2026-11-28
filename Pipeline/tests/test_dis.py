"""
Test della rete DIS finta (geoworld/dis.py): le misure dello standard, gli
offset, i parametri variabili scritti a mano, le tre PDU di prova uguali byte
per byte a quelle di open-dis (il file nel repository; e open-dis stesso, se
installato), la scena (gli angoli e l'accelerazione negli assi del corpo
tornano), e un giro vero su UDP.
"""

import math
import os
import socket
import struct
import unittest

from geoworld import dis, entitygen as g

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
FIXTURE = os.path.join(REPO, "Plugins", "GeoWorld", "Source", "GeoTiles", "TestData", "dis_fixture.bin")

try:
    from opendis import dis7 as _opendis  # noqa: F401
    HAVE_OPENDIS = True
except ImportError:
    HAVE_OPENDIS = False


class PduTests(unittest.TestCase):
    def test_sizes(self):
        self.assertEqual(dis.HEADER.size, 12)
        self.assertEqual(dis.HEADER.size + dis.ENTITY_STATE_BODY.size, 144)
        self.assertEqual(dis.HEADER.size + dis.FIRE_BODY.size, 96)
        self.assertEqual(dis.HEADER.size + dis.DETONATION_BODY.size, 104)
        self.assertEqual(dis.ARTICULATED.size, 16)
        self.assertEqual(dis.ATTACHED.size, 16)

    def test_offsets(self):
        pdu = dis.entity_state((42, 3001, 7), (1, 2, 225, 1, 3, 0, 0), (1.0, 2.0, 3.0), velocity=(4.0, 5.0, 6.0),
                               orientation=(0.5, 0.25, 0.125), appearance=0x00201030, force=1, algorithm=4,
                               marking="F16", parameters=[dis.articulated_part(4096 + 11, math.radians(30.0))])
        self.assertEqual(len(pdu), 160)
        self.assertEqual(pdu[0:4], bytes([7, 1, 1, 1]))
        self.assertEqual(struct.unpack(">H", pdu[8:10])[0], 160)
        self.assertEqual(pdu[12:18], bytes.fromhex("002a0bb90007"))
        self.assertEqual(pdu[18], 1)
        self.assertEqual(pdu[19], 1)
        self.assertEqual(struct.unpack(">3f", pdu[36:48]), (4.0, 5.0, 6.0))
        self.assertEqual(struct.unpack(">3d", pdu[48:72]), (1.0, 2.0, 3.0))
        self.assertEqual(struct.unpack(">3f", pdu[72:84]), (0.5, 0.25, 0.125))
        self.assertEqual(struct.unpack(">I", pdu[84:88])[0], 0x00201030)
        self.assertEqual(pdu[88], 4)
        self.assertEqual(pdu[128], 1)
        self.assertEqual(pdu[129:132], b"F16")
        # La parte articolata, a mano: 0 | 0 | 0000 | 0000100B | 30 gradi in radianti (3F060A92) | 00000000.
        self.assertEqual(pdu[144:160], bytes.fromhex("00000000" "0000100b" "3f060a92" "00000000"))

    def test_attached_part_and_parse(self):
        pdu = dis.entity_state((1, 2, 3), (1, 1, 105, 1, 0, 0, 0), (0.0, 0.0, 0.0),
                               parameters=[dis.attached_part(2, (2, 1, 105, 1, 2, 0, 0)),
                                           dis.articulated_part(4416 + 13, 0.25)])
        self.assertEqual(pdu[144:152], bytes.fromhex("0100000000000002"))
        self.assertEqual(pdu[152:160], bytes([2, 1, 0, 105, 1, 2, 0, 0]))
        parsed = dis.parse_pdu(pdu)
        self.assertEqual(parsed["parameters"][0], {"record": 1, "detached": 0, "station": 2, "kind": (2, 1, 105, 1, 2, 0, 0)})
        self.assertEqual(parsed["parameters"][1]["type"], 4429)
        self.assertAlmostEqual(parsed["parameters"][1]["value"], 0.25)

    def test_broken(self):
        pdu = dis.entity_state((1, 2, 3), (1, 1, 105, 1, 0, 0, 0), (0.0, 0.0, 0.0))
        with self.assertRaises(ValueError):
            dis.parse_pdu(pdu[:10])
        with self.assertRaises(ValueError):
            dis.parse_pdu(bytes([3]) + pdu[1:])
        with self.assertRaises(ValueError):
            dis.parse_pdu(pdu[:100])
        too_many = bytearray(pdu)
        too_many[19] = 4
        with self.assertRaises(ValueError):
            dis.parse_pdu(bytes(too_many))

    def test_timestamp(self):
        raw = dis.timestamp(1800.0, True)
        self.assertEqual(raw & 1, 1)
        self.assertAlmostEqual(dis.timestamp_seconds(raw), 1800.0, places=5)
        self.assertEqual(dis.timestamp(1800.0, False) & 1, 0)
        self.assertAlmostEqual(dis.timestamp_seconds(dis.timestamp(3612.5, False)), 12.5, places=5)


class FixtureTests(unittest.TestCase):
    def test_same_bytes_as_opendis_file(self):
        with open(FIXTURE, "rb") as handle:
            theirs = handle.read()
        self.assertEqual(len(theirs), 344)
        self.assertEqual(dis.fixture_pdus(), theirs)
        state = dis.parse_pdu(theirs)
        self.assertEqual(state["marking"], "T-72 ALFA")
        shot = dis.parse_pdu(theirs[144:])
        self.assertEqual((shot["type"], shot["mission"], shot["range"], shot["warhead"]), (dis.FIRE, 12, 2500.0, 1000))
        boom = dis.parse_pdu(theirs[240:])
        self.assertEqual((boom["type"], boom["result"], boom["in_entity"]), (dis.DETONATION, 1, (1.5, 0.0, -0.75)))

    @unittest.skipUnless(HAVE_OPENDIS, "open-dis non installato (pip install opendis)")
    def test_opendis_reads_ours(self):
        from opendis.PduFactory import createPdu
        from opendis import dis7
        data = dis.entity_state((5, 6, 7), (1, 2, 105, 1, 0, 0, 0), (4.5e6, 6.0e5, 4.5e6), velocity=(100.0, 0.0, 0.0),
                                orientation=(0.1, 0.2, 0.3), appearance=dis.POWER_PLANT, force=1, algorithm=4,
                                marking="GEOWORLD")
        pdu = createPdu(data)
        self.assertIsInstance(pdu, dis7.EntityStatePdu)
        self.assertEqual(pdu.entityID.entityNumber, 7)
        self.assertEqual(pdu.entityLocation.x, 4.5e6)
        self.assertAlmostEqual(pdu.entityOrientation.theta, 0.2, places=6)
        self.assertEqual(bytes(pdu.marking.characters[:8]), b"GEOWORLD")


class SceneTests(unittest.TestCase):
    def test_frame(self):
        network = dis.DemoNetwork(shot_period=15.0)
        pdus = [dis.parse_pdu(p) for p in network.frame(0.0).pdus]
        states = [p for p in pdus if p["type"] == dis.ENTITY_STATE]
        self.assertEqual(len(states), len(network.scenario.entities) + 1)
        self.assertEqual(sum(1 for p in pdus if p["type"] == dis.FIRE), 1)
        tank = [p for p in states if p["entity"][2] == dis.TANK_NUMBER][0]
        self.assertEqual(len(tank["parameters"]), 3)
        self.assertEqual(tank["parameters"][0]["type"], 4107)
        later = [dis.parse_pdu(p) for p in network.frame(3.1).pdus]
        self.assertEqual(sum(1 for p in later if p["type"] == dis.DETONATION), 1)
        self.assertEqual(sum(1 for p in later if p["type"] == dis.FIRE), 0)

    def test_angles_and_body_acceleration(self):
        """L'aereo che vira (RVB): gli angoli di DIS e l'accelerazione nel corpo tornano a quelli del generatore."""
        scenario = g.demo_scenario()
        entity = scenario.entities[0]
        self.assertEqual(entity.dead_reckoning, g.DR_RVB)
        record = scenario.record(entity, 10.0)
        d = dis.dis_state(record)
        attitude = g.matrix_from_euler(*d["orientation"])
        local = g.mat_mul(g.ned_basis(record.lat, record.lon), attitude)
        yaw, pitch, roll = g.euler_from_matrix(local)
        self.assertAlmostEqual(math.degrees(yaw) % 360.0, record.yaw % 360.0, places=6)
        self.assertAlmostEqual(math.degrees(roll), record.roll, places=6)
        # In una virata stabile la velocita' vista dal corpo non cambia: ab = 0.
        self.assertLess(math.sqrt(sum(a * a for a in d["acceleration"])), 1e-6)


class NetworkTests(unittest.TestCase):
    def test_udp_round_trip(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as receiver:
            receiver.bind(("127.0.0.1", 0))
            port = receiver.getsockname()[1]
            receiver.settimeout(2.0)
            lines = []
            sent, _ = dis.run_demo(to="127.0.0.1", port=port, rate=10.0, duration=0.35, report=lines.append, listen=False)
            self.assertGreaterEqual(sent, 20)
            got = [dis.parse_pdu(receiver.recvfrom(8192)[0]) for _ in range(10)]
        self.assertTrue(all(p["version"] == 7 for p in got))
        self.assertTrue(any(p.get("marking") == "AEREO-1" for p in got))
        self.assertTrue(any("geo.Dis.Listen" in line for line in lines))

    def test_rate_is_checked(self):
        with self.assertRaises(ValueError):
            dis.run_demo(rate=0.0, duration=0.1, listen=False)


if __name__ == "__main__":
    unittest.main()
