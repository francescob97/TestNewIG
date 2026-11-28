"""
Una rete DIS finta, per provare GeoWorld senza un simulatore vero.

DIS (Distributed Interactive Simulation, IEEE 1278.1) non ha un capo: ogni
simulatore manda in broadcast (porta 3000, di solito) lo stato delle SUE
entita' -- quando cambiano piu' di una soglia, e comunque ogni 5 secondi -- e
tutti ascoltano tutti. Qui si fa la parte di uno di quei simulatori: la scena
del generatore della memoria condivisa (due aerei, un elicottero, quattro
auto), piu' un carro che gira la torretta, alza il cannone e ogni tanto spara
(una Fire, e qualche secondo dopo la Detonation al suolo).

Si ascolta anche: le Entity State degli altri (GeoWorld che pubblica la sua
camera con geo.Dis.Publish) si stampano.

LE PDU sono scritte qui con struct, dalle tabelle dello standard. Il file di
prova Plugins/GeoWorld/Source/GeoTiles/TestData/dis_fixture.bin lo scrive
open-dis (un'altra implementazione, da PyPI): fixture_pdus() deve dare gli
stessi byte, e cosi' il C++. Tre scritture, due delle quali non nostre.

Tutto big-endian (l'ordine di rete), sempre.
"""

from __future__ import annotations

import math
import socket
import struct
import time
from dataclasses import dataclass
from typing import Callable

from . import entitygen as g

DIS_PORT = 3000
ENTITY_STATE, FIRE, DETONATION, ENTITY_STATE_UPDATE = 1, 2, 3, 67
FAMILY_ENTITY, FAMILY_WARFARE = 1, 2
TIME_UNIT = 3600.0 / 2 ** 31

HEADER = struct.Struct(">BBBBIHBx")
ENTITY_STATE_BODY = struct.Struct(">HHHBB" "BBHBBBB" "BBHBBBB" "3f" "3d" "3f" "I" "B15s" "3f" "3f" "B11s" "I")
ARTICULATED = struct.Struct(">BBHIf4x")
ATTACHED = struct.Struct(">BBHIBBHBBBB")
FIRE_BODY = struct.Struct(">HHH" "HHH" "HHH" "HHH" "I" "3d" "BBHBBBB" "HHHH" "3f" "f")
DETONATION_BODY = struct.Struct(">HHH" "HHH" "HHH" "HHH" "3f" "3d" "BBHBBBB" "HHHH" "3f" "BBH")

# I bit dell'aspetto che usiamo.
DAMAGE_SHIFT, SMOKE_SHIFT = 3, 5
LIGHT12, LIGHT13, LIGHT14 = 1 << 12, 1 << 13, 1 << 14
FLAMING, FROZEN, POWER_PLANT, DEACTIVATED = 1 << 15, 1 << 20, 1 << 21, 1 << 22

Kind = tuple[int, int, int, int, int, int, int]
EntityId = tuple[int, int, int]


def timestamp(seconds_in_hour: float, absolute: bool) -> int:
    """I secondi dentro l'ora -> 31 bit di unita' di 3600/2^31 s, piu' il bit 0 (1 = assoluto, UTC)."""
    units = min(int((seconds_in_hour % 3600.0) / TIME_UNIT), 0x7FFFFFFF)
    return (units << 1) | (1 if absolute else 0)


def timestamp_seconds(raw: int) -> float:
    return (raw >> 1) * TIME_UNIT


def header(pdu_type: int, family: int, length: int, stamp: int, exercise: int = 1, version: int = 7) -> bytes:
    return HEADER.pack(version, exercise, pdu_type, family, stamp, length, 0)


def articulated_part(class_and_metric: int, value: float, attached_to: int = 0, change: int = 0) -> bytes:
    """Una parte articolata: classe (multiplo di 32) + metrica; il valore in RADIANTI o metri, come vuole DIS."""
    return ARTICULATED.pack(0, change, attached_to, class_and_metric, value)


def attached_part(station: int, kind: Kind, detached: bool = False) -> bytes:
    return ATTACHED.pack(1, 1 if detached else 0, 0, station, *kind)


def entity_state(entity: EntityId, kind: Kind, location: tuple, velocity: tuple = (0.0, 0.0, 0.0),
                 orientation: tuple = (0.0, 0.0, 0.0), appearance: int = 0, force: int = 0, algorithm: int = 2,
                 acceleration: tuple = (0.0, 0.0, 0.0), angular_velocity: tuple = (0.0, 0.0, 0.0), marking: str = "",
                 capabilities: int = 0, parameters: list[bytes] | None = None, stamp: int = 0, exercise: int = 1,
                 alternative_kind: Kind = (0, 0, 0, 0, 0, 0, 0)) -> bytes:
    """Una Entity State: ECEF (m, m/s), gli angoli psi, theta, phi in radianti rispetto agli assi ECEF."""
    parameters = parameters or []
    length = HEADER.size + ENTITY_STATE_BODY.size + 16 * len(parameters)
    body = ENTITY_STATE_BODY.pack(*entity, force, len(parameters), *kind, *alternative_kind, *velocity, *location,
                                  *orientation, appearance, algorithm, bytes(15), *acceleration, *angular_velocity,
                                  1, marking.encode("ascii", "replace")[:11], capabilities)
    return header(ENTITY_STATE, FAMILY_ENTITY, length, stamp, exercise) + body + b"".join(parameters)


MUNITION_FIELDS = 11   # tipo (7) + testata, spoletta, quantita', cadenza


def fire(shooter: EntityId, target: EntityId, munition_id: EntityId, event: EntityId, location: tuple, velocity: tuple,
         munition: Kind, range_m: float, warhead: int = 0, fuse: int = 0, quantity: int = 1, rate: int = 0,
         mission: int = 0, stamp: int = 0, exercise: int = 1) -> bytes:
    body = FIRE_BODY.pack(*shooter, *target, *munition_id, *event, mission, *location, *munition, warhead, fuse,
                          quantity, rate, *velocity, range_m)
    return header(FIRE, FAMILY_WARFARE, HEADER.size + FIRE_BODY.size, stamp, exercise) + body


def detonation(shooter: EntityId, target: EntityId, munition_id: EntityId, event: EntityId, location: tuple,
               velocity: tuple, munition: Kind, result: int, in_entity: tuple = (0.0, 0.0, 0.0), warhead: int = 0,
               fuse: int = 0, quantity: int = 1, rate: int = 0, stamp: int = 0, exercise: int = 1) -> bytes:
    body = DETONATION_BODY.pack(*shooter, *target, *munition_id, *event, *velocity, *location, *munition, warhead, fuse,
                                quantity, rate, *in_entity, result, 0, 0)
    return header(DETONATION, FAMILY_WARFARE, HEADER.size + DETONATION_BODY.size, stamp, exercise) + body


def parse_pdu(data: bytes) -> dict:
    """Una PDU -> un dizionario. ValueError se e' rotta."""
    if len(data) < HEADER.size:
        raise ValueError("PDU piu' corta dell'intestazione")
    version, exercise, pdu_type, family, stamp, length, status = HEADER.unpack_from(data)
    if not 4 <= version <= 7:
        raise ValueError(f"versione {version}")
    if length < HEADER.size or length > len(data):
        raise ValueError(f"lunghezza {length} su {len(data)} byte")
    out = {"version": version, "exercise": exercise, "type": pdu_type, "family": family, "timestamp": stamp,
           "length": length, "status": status}
    if pdu_type == ENTITY_STATE:
        v = ENTITY_STATE_BODY.unpack_from(data, HEADER.size)
        count = v[4]
        out.update(entity=v[0:3], force=v[3], kind=v[5:12], velocity=v[19:22], location=v[22:25],
                   orientation=v[25:28], appearance=v[28], algorithm=v[29], acceleration=v[31:34],
                   angular_velocity=v[34:37], marking=v[38].split(b"\0")[0].decode("ascii", "replace").rstrip(),
                   capabilities=v[39], parameters=[])
        at = HEADER.size + ENTITY_STATE_BODY.size
        if at + 16 * count > length:
            raise ValueError(f"{count} parametri non stanno nella PDU")
        for index in range(count):
            raw = data[at + 16 * index: at + 16 * (index + 1)]
            if raw[0] == 1:
                p = ATTACHED.unpack(raw)
                out["parameters"].append({"record": 1, "detached": p[1], "station": p[3], "kind": p[4:11]})
            else:
                p = ARTICULATED.unpack(raw)
                out["parameters"].append({"record": 0, "type": p[3], "value": p[4]})
    elif pdu_type == FIRE:
        v = FIRE_BODY.unpack_from(data, HEADER.size)
        out.update(shooter=v[0:3], target=v[3:6], munition_id=v[6:9], event=v[9:12], mission=v[12],
                   location=v[13:16], munition=v[16:23], warhead=v[23], velocity=v[27:30], range=v[30])
    elif pdu_type == DETONATION:
        v = DETONATION_BODY.unpack_from(data, HEADER.size)
        out.update(shooter=v[0:3], target=v[3:6], munition_id=v[6:9], event=v[9:12], velocity=v[12:15],
                   location=v[15:18], munition=v[18:25], in_entity=v[29:32], result=v[32])
    return out


# =============================================================================
#  Le PDU di prova (le stesse di Tools/StandaloneTests/make_dis_fixture.py, scritte da open-dis)
# =============================================================================

def fixture_pdus() -> bytes:
    munition = (2, 9, 225, 2, 1, 0, 0)
    state = entity_state((42, 3001, 7), (1, 1, 225, 1, 1, 3, 0), (4472000.25, 601000.5, 4492000.75),
                         velocity=(1.5, -2.25, 0.125), orientation=(0.5, -0.25, 1.75), appearance=0x201030, force=2,
                         algorithm=4, acceleration=(0.5, 0.25, -0.125), angular_velocity=(0.01, -0.02, 0.03),
                         marking="T-72 ALFA", capabilities=5, stamp=0x12345679, exercise=3)
    shot = fire((42, 3001, 7), (42, 3001, 9), (42, 3001, 100), (42, 3001, 55), (4472010.0, 601010.0, 4492010.0),
                (800.0, 0.0, 10.0), munition, 2500.0, warhead=1000, fuse=1100, quantity=1, mission=12, stamp=0x100,
                exercise=3)
    boom = detonation((42, 3001, 7), (42, 3001, 9), (42, 3001, 100), (42, 3001, 55), (4473000.5, 601500.25, 4492500.125),
                      (750.0, -5.0, -20.0), munition, 1, in_entity=(1.5, 0.0, -0.75), warhead=1000, fuse=1100,
                      quantity=1, stamp=0x200, exercise=3)
    return state + shot + boom


# =============================================================================
#  La scena
# =============================================================================

SITE, APPLICATION = 1, 1001
TANK_NUMBER = 50
TANK_KIND = (1, 1, 105, 1, 1, 0, 0)
SHELL_KIND = (2, 9, 105, 2, 1, 0, 0)
MISSILE_KIND = (2, 1, 105, 1, 2, 0, 0)


def _cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def dis_state(record: g.EntityRecord) -> dict:
    """Un record del generatore (NED locale, come CIGI) -> i numeri di DIS (ECEF)."""
    to_ecef = g.transpose(g.ned_basis(record.lat, record.lon))
    attitude = g.mat_mul(to_ecef, g.matrix_from_euler(math.radians(record.yaw), math.radians(record.pitch),
                                                      math.radians(record.roll)))
    psi, theta, phi = g.euler_from_matrix(attitude)
    velocity = g.mat_vec(to_ecef, record.velocity_ned)
    acceleration = g.mat_vec(to_ecef, record.acceleration_ned)
    if record.dead_reckoning in (g.DR_FPB, g.DR_RPB, g.DR_RVB, g.DR_FVB):
        # Negli assi del corpo: ab = R^T a - w x vb (il contrario di quello che fa GeoWorld).
        inverse = g.transpose(attitude)
        body_velocity = g.mat_vec(inverse, velocity)
        body_acceleration = g.mat_vec(inverse, acceleration)
        turn = _cross(record.rates, body_velocity)
        acceleration = tuple(a - t for a, t in zip(body_acceleration, turn))
    return {"location": g.geodetic_to_ecef(record.lat, record.lon, record.alt), "velocity": velocity,
            "orientation": (psi, theta, phi), "acceleration": acceleration, "angular_velocity": record.rates}


@dataclass
class DemoFrame:
    pdus: list[bytes]


class DemoNetwork:
    """Le PDU della scena al tempo t (senza rete: run_demo le manda)."""

    def __init__(self, centre_lat: float = g.DEFAULT_CENTRE[0], centre_lon: float = g.DEFAULT_CENTRE[1],
                 exercise: int = 1, shot_period: float = 15.0):
        self.scenario = g.demo_scenario(centre_lat, centre_lon)
        self.centre = (centre_lat, centre_lon)
        self.exercise = exercise
        self.shot_period = shot_period
        self.event = 0
        self.pending_detonation: tuple[float, bytes] | None = None
        self.last_shot = -1.0e9

    def tank_location(self) -> tuple[float, float, float]:
        return g.geodetic_to_ecef(self.centre[0] + 200.0 / 111132.0, self.centre[1], 0.0)

    def frame(self, t: float, seconds_in_hour: float | None = None) -> DemoFrame:
        stamp = timestamp(t if seconds_in_hour is None else seconds_in_hour, seconds_in_hour is not None)
        pdus = []
        for entity in self.scenario.entities:
            r = self.scenario.record(entity, t)
            d = dis_state(r)
            appearance = POWER_PLANT | (LIGHT13 | LIGHT14 if entity.kind[1] == 2 else LIGHT12)
            pdus.append(entity_state((SITE, APPLICATION, entity.id), entity.kind, d["location"], d["velocity"],
                                     d["orientation"], appearance, entity.force, entity.dead_reckoning,
                                     d["acceleration"], d["angular_velocity"], entity.label, stamp=stamp,
                                     exercise=self.exercise))
        # Il carro: fermo, la torretta che gira (6 gradi/s), il cannone su e giu', un missile sulla stazione 1.
        here = self.centre
        to_ecef = g.transpose(g.ned_basis(here[0], here[1]))
        attitude = g.mat_mul(to_ecef, g.matrix_from_euler(math.radians(20.0), 0.0, 0.0))
        orientation = g.euler_from_matrix(attitude)
        parameters = [articulated_part(4096 + 11, math.radians((6.0 * t) % 360.0)),
                      articulated_part(4416 + 13, math.radians(10.0 + 8.0 * math.sin(0.5 * t))),
                      attached_part(1, MISSILE_KIND)]
        pdus.append(entity_state((SITE, APPLICATION, TANK_NUMBER), TANK_KIND, self.tank_location(), orientation=orientation,
                                 appearance=POWER_PLANT, force=g.FORCE_FRIENDLY, algorithm=1, marking="CARRO-1",
                                 parameters=parameters, stamp=stamp, exercise=self.exercise))
        if t - self.last_shot >= self.shot_period:
            pdus.extend(self._shoot(t, stamp))
        if self.pending_detonation and t >= self.pending_detonation[0]:
            pdus.append(self.pending_detonation[1])
            self.pending_detonation = None
        return DemoFrame(pdus)

    def _shoot(self, t: float, stamp: int) -> list[bytes]:
        """Il carro spara 2 km verso nord-est: la Fire adesso, la Detonation al suolo fra 3 s."""
        self.last_shot = t
        self.event += 1
        tank = (SITE, APPLICATION, TANK_NUMBER)
        nobody = (0, 0, 0)
        shell = (SITE, APPLICATION, 1000 + self.event)
        event = (SITE, APPLICATION, self.event)
        start = self.tank_location()
        north_east = (self.centre[0] + 1414.0 / 111132.0,
                      self.centre[1] + 1414.0 / (111320.0 * math.cos(math.radians(self.centre[0]))))
        end = g.geodetic_to_ecef(north_east[0], north_east[1], 0.0)
        velocity = tuple((e - s) / 3.0 for s, e in zip(start, end))
        shot = fire(tank, nobody, shell, event, start, velocity, SHELL_KIND, 2000.0, quantity=1, stamp=stamp,
                    exercise=self.exercise)
        boom = detonation(tank, nobody, shell, event, end, velocity, SHELL_KIND, 3, stamp=stamp, exercise=self.exercise)
        self.pending_detonation = (t + 3.0, boom)
        return [shot]


def describe(pdu: dict) -> str:
    if pdu["type"] == ENTITY_STATE:
        lat, lon, alt = g.ecef_to_geodetic(pdu["location"])
        return (f"  Entity State {':'.join(map(str, pdu['entity']))} '{pdu['marking']}' tipo "
                f"{'.'.join(map(str, pdu['kind']))}: {lat:.5f}, {lon:.5f}, {alt:.0f} m, "
                f"{math.sqrt(sum(v * v for v in pdu['velocity'])):.1f} m/s, algoritmo {pdu['algorithm']}")
    return f"  PDU di tipo {pdu['type']}"


def run_demo(to: str = "255.255.255.255", port: int = DIS_PORT, rate: float = 5.0, duration: float | None = None,
             exercise: int = 1, centre_lat: float = g.DEFAULT_CENTRE[0], centre_lon: float = g.DEFAULT_CENTRE[1],
             report: Callable[[str], None] = print, clock: Callable[[], float] = time.monotonic,
             listen: bool = True) -> tuple[int, int]:
    """Manda la scena 'rate' volte al secondo; ascolta le Entity State degli altri. Ritorna (mandate, ricevute)."""
    if rate <= 0.0 or rate > 100.0:
        raise ValueError("la frequenza va da 0 a 100 Hz")
    network = DemoNetwork(centre_lat, centre_lon, exercise)
    out = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    out.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    inbox = None
    if listen:
        inbox = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        inbox.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        if hasattr(socket, "SO_REUSEPORT"):
            try:
                inbox.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
            except OSError:
                pass
        try:
            inbox.bind(("0.0.0.0", port))
            inbox.setblocking(False)
        except OSError as error:
            report(f"  (non ascolto la porta {port}: {error}; mando soltanto)")
            inbox.close()
            inbox = None
    sent = received = 0
    seen: dict[tuple, dict] = {}
    report(f"Rete DIS finta: {len(network.scenario.entities) + 1} entita' attorno a {centre_lat:.4f}, {centre_lon:.4f}, "
           f"esercitazione {exercise}, {rate:g} volte al secondo verso {to}:{port}. Ctrl+C per fermare.")
    report(f"In Unreal: geo.Dis.Listen {port} {exercise} (e geo.Dis.Publish per far vedere la camera a questa rete)")
    period = 1.0 / rate
    start = clock()
    frames = 0
    next_report = 5.0
    try:
        while True:
            t = clock() - start
            if duration is not None and t >= duration:
                break
            now = time.gmtime()
            for pdu in network.frame(t, now.tm_min * 60.0 + now.tm_sec + (time.time() % 1.0)).pdus:
                try:
                    out.sendto(pdu, (to, port))
                    sent += 1
                except OSError as error:
                    report(f"  non riesco a mandare a {to}: {error} (prova --to 127.0.0.1)")
                    raise
            frames += 1
            while inbox is not None:
                try:
                    data, _ = inbox.recvfrom(8192)
                except (BlockingIOError, InterruptedError):
                    break
                except OSError:
                    break
                try:
                    pdu = parse_pdu(data)
                except (ValueError, struct.error):
                    continue
                if pdu["type"] == ENTITY_STATE and tuple(pdu["entity"][:2]) != (SITE, APPLICATION):
                    received += 1
                    seen[tuple(pdu["entity"])] = pdu
            if t >= next_report:
                report(f"  t = {t:6.1f} s: {sent} PDU mandate; {len(seen)} entita' di altri in rete")
                for pdu in seen.values():
                    report(describe(pdu))
                next_report += 5.0
            sleep = start + frames * period - clock()
            if sleep > 0.0:
                time.sleep(sleep)
    except KeyboardInterrupt:
        report("Fermato.")
    finally:
        out.close()
        if inbox is not None:
            inbox.close()
    return sent, received
