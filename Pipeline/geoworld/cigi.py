"""
Un HOST CIGI finto, per provare GeoWorld come generatore di immagini (IG)
senza un simulatore vero.

CIGI 3.3 (SISO-STD-013): a ogni frame l'host manda all'IG un messaggio UDP
(di solito alla porta 8004) fatto di pacchetti -- IG Control per primo, poi
le entita', le articolazioni, il cielo, il meteo, le viste, le domande -- e
l'IG risponde (alla porta 8005 dell'host) con Start of Frame per primo e le
risposte: le quote (HAT/HOT), le linee di vista, le collisioni.

PERCHE' UNA SECONDA SCRITTURA DEI PACCHETTI
------------------------------------------
Il lato C++ (Source/GeoEntities/Public/Cigi/CigiPackets.h) legge e scrive gli
stessi pacchetti. Qui li si scrive DI NUOVO, con struct e le tabelle della
ICD, senza guardare il C++: se le due scritture del messaggio di prova
(fixture_frame) danno gli stessi byte, un errore di offset dovrebbe essere
nello stesso punto in tutte e due -- possibile, ma molto meno probabile.
La prova vera resta un host vero.

L'ORDINE DEI BYTE: qui si scrive big-endian (l'ordine "di rete", quello di
molti host); il numero magico 0x8000 nei byte 6-7 di IG Control lo dice
all'IG. Le risposte si leggono nell'ordine che dice Start of Frame.

LA SCENA (run_demo): la stessa del generatore della memoria condivisa (due
aerei, un elicottero, quattro auto attorno a un punto) piu' un carro fermo
che gira la torretta e alza il cannone. L'entita' 0 (l'"ownship" di CIGI) e'
il primo aereo: la vista 0 ci sta attaccata (in cabina). Una volta al secondo
anche l'ora (UTC), l'atmosfera e uno strato di nuvole; e due domande
periodiche sull'ownship: HAT/HOT e una linea di vista 30 gradi in giu'.
"""

from __future__ import annotations

import datetime as _dt
import math
import socket
import struct
import time
from dataclasses import dataclass, field
from typing import Callable

from . import entitygen

MAGIC = 0x8000
IG_PORT = 8004
HOST_PORT = 8005

# I numeri dei pacchetti (opcode) e le loro lunghezze, dalla ICD di CIGI 3.3.
IG_CONTROL, ENTITY_CONTROL, CONFORMAL_CLAMPED, COMPONENT_CONTROL, SHORT_COMPONENT_CONTROL = 1, 2, 3, 4, 5
ARTICULATED_PART, SHORT_ARTICULATED_PART, RATE_CONTROL, CELESTIAL_SPHERE, ATMOSPHERE = 6, 7, 8, 9, 10
WEATHER_CONTROL, VIEW_CONTROL, VIEW_DEFINITION, COLLISION_SEGMENT, HAT_HOT_REQUEST = 12, 16, 21, 22, 24
LOS_SEGMENT_REQUEST, LOS_VECTOR_REQUEST = 25, 26
START_OF_FRAME, HAT_HOT_RESPONSE, HAT_HOT_EXTENDED, LOS_RESPONSE, LOS_EXTENDED, COLLISION_NOTIFICATION = 101, 102, 103, 104, 105, 113

# I componenti di entita' di GeoWorld (Component Control, classe 0): docs/manuale/22-cigi.md.
COMPONENT_DAMAGE, COMPONENT_ENGINE, COMPONENT_LIGHTS, COMPONENT_SMOKE, COMPONENT_FLAMES, COMPONENT_FROZEN = range(6)
LIGHT_NAV, LIGHT_ANTICOLLISION, LIGHT_LANDING, LIGHT_HEAD, LIGHT_TAIL, LIGHT_BRAKE = (1 << i for i in range(6))

# Le strutture, una per pacchetto, nell'ordine "big" (">"); "<" per little-endian.
_LAYOUTS = {
    IG_CONTROL: "BBBbBxHIII4x",
    ENTITY_CONTROL: "BBHBBBxHHfffddd",
    CONFORMAL_CLAMPED: "BBHfdd",
    COMPONENT_CONTROL: "BBHHBB6I",
    SHORT_COMPONENT_CONTROL: "BBHHBB2I",
    ARTICULATED_PART: "BBHBBxxffffff",
    SHORT_ARTICULATED_PART: "BBHBBBxff",
    RATE_CONTROL: "BBHBBxxffffff",
    CELESTIAL_SPHERE: "BBBBBxxxIf",
    ATMOSPHERE: "BBBBffffff4x",
    WEATHER_CONTROL: "BBHBBBB12f",
    VIEW_CONTROL: "BBHBBHffffff",
    VIEW_DEFINITION: "BBHBBBxffffff",
    COLLISION_SEGMENT: "BBHBBxxffffffI4x",
    HAT_HOT_REQUEST: "BBHBBHddd",
    LOS_SEGMENT_REQUEST: "BBHBBHddddddIBxH",
    LOS_VECTOR_REQUEST: "BBHBBHffffdddIB3x",
    START_OF_FRAME: "BBBbBBHIII4x",
    HAT_HOT_RESPONSE: "BBHB3xd",
    HAT_HOT_EXTENDED: "BBHB3xddIff4x",
    LOS_RESPONSE: "BBHBBHd",
    LOS_EXTENDED: "BBHBBHdddd4BIff",
    COLLISION_NOTIFICATION: "BBHBBHIf",
}

SIZES = {code: struct.calcsize(">" + layout) for code, layout in _LAYOUTS.items()}


def _pack(code: int, *values, big: bool = True) -> bytes:
    return struct.pack((">" if big else "<") + _LAYOUTS[code], code, SIZES[code], *values)


def _bits(*pairs: tuple[int, int]) -> int:
    """(valore, primo bit) -> un byte: _bits((stato, 0), (aggancio, 2))."""
    out = 0
    for value, first in pairs:
        out |= int(value) << first
    return out


# =============================================================================
#  L'host all'IG
# =============================================================================

def ig_control(host_frame: int, timestamp: int = 0, timestamp_valid: bool = False, extrapolation: bool = False,
               mode: int = 1, database: int = 0, last_ig_frame: int = 0, big: bool = True) -> bytes:
    """mode: 0 reset/standby, 1 operate, 2 debug, 3 offline. timestamp: unita' di 10 microsecondi."""
    flags = _bits((mode & 3, 0), (timestamp_valid, 2), (extrapolation, 3), (3, 4))
    return _pack(IG_CONTROL, 3, database, flags, MAGIC, host_frame & 0xFFFFFFFF, timestamp & 0xFFFFFFFF,
                 last_ig_frame & 0xFFFFFFFF, big=big)


def entity_control(entity: int, lat: float, lon: float, alt: float, yaw: float = 0.0, pitch: float = 0.0,
                   roll: float = 0.0, entity_type: int = 0, state: int = 1, attached: bool = False, parent: int = 0,
                   collision: bool = False, clamp: int = 0, extrapolation: bool = False, alpha: int = 255,
                   big: bool = True) -> bytes:
    """Gradi e metri sul MARE; agganciata: lat/lon/alt sono lo spostamento (avanti, destra, giu') nella madre."""
    flags = _bits((state & 3, 0), (attached, 2), (collision, 3), (clamp & 3, 5))
    return _pack(ENTITY_CONTROL, entity, flags, _bits((extrapolation, 5)), alpha, entity_type, parent,
                 roll, pitch, yaw, lat, lon, alt, big=big)


def component_control(component: int, instance: int, state: int, component_class: int = 0, data: tuple = (),
                      short: bool = False, big: bool = True) -> bytes:
    count = 2 if short else 6
    words = (list(data) + [0] * count)[:count]
    return _pack(SHORT_COMPONENT_CONTROL if short else COMPONENT_CONTROL, component, instance,
                 component_class & 63, state, *words, big=big)


def articulated_part(entity: int, part: int, x: float | None = None, y: float | None = None, z: float | None = None,
                     roll: float | None = None, pitch: float | None = None, yaw: float | None = None,
                     enabled: bool = True, big: bool = True) -> bytes:
    """Solo i campi dati (non None) sono accesi. Metri (avanti, destra, GIU') e gradi."""
    values = (x, y, z, roll, pitch, yaw)
    flags = _bits((enabled, 0), *((v is not None, i + 1) for i, v in enumerate(values)))
    return _pack(ARTICULATED_PART, entity, part, flags, *(v or 0.0 for v in values), big=big)


def short_articulated_part(entity: int, part1: int, dof1: int, value1: float, part2: int = 0, dof2: int = 0,
                           value2: float = 0.0, enabled1: bool = True, enabled2: bool = False, big: bool = True) -> bytes:
    """dof: 1 x, 2 y, 3 z, 4 imbardata, 5 beccheggio, 6 rollio."""
    flags = _bits((dof1 & 7, 0), (dof2 & 7, 3), (enabled1, 6), (enabled2, 7))
    return _pack(SHORT_ARTICULATED_PART, entity, part1, part2, flags, value1, value2, big=big)


def rate_control(entity: int, x: float = 0.0, y: float = 0.0, z: float = 0.0, roll: float = 0.0, pitch: float = 0.0,
                 yaw: float = 0.0, part: int | None = None, local: bool = False, big: bool = True) -> bytes:
    flags = _bits((part is not None, 0), (local, 1))
    return _pack(RATE_CONTROL, entity, part or 0, flags, x, y, z, roll, pitch, yaw, big=big)


def celestial_sphere(hour: int, minute: int, date: tuple[int, int, int] | None = None, sun: bool = True,
                     moon: bool = True, stars: bool = True, ephemeris: bool = True, star_intensity: float = 100.0,
                     big: bool = True) -> bytes:
    """date: (anno, mese, giorno), scritta MMDDYYYY."""
    encoded = 1012000 if date is None else date[1] * 1000000 + date[2] * 10000 + date[0]
    flags = _bits((ephemeris, 0), (sun, 1), (moon, 2), (stars, 3), (date is not None, 4))
    return _pack(CELESTIAL_SPHERE, hour, minute, flags, encoded, star_intensity, big=big)


def atmosphere(visibility: float = 50000.0, temperature: float = 15.0, humidity: int = 50, wind_speed: float = 0.0,
               wind_from: float = 0.0, vertical_wind: float = 0.0, pressure: float = 1013.25, model: bool = False,
               big: bool = True) -> bytes:
    return _pack(ATMOSPHERE, int(model), humidity, temperature, visibility, wind_speed, vertical_wind, wind_from,
                 pressure, big=big)


def weather_control(layer: int, enabled: bool = True, coverage: float = 0.0, base: float = 0.0, thickness: float = 0.0,
                    visibility: float = 0.0, severity: int = 0, scope: int = 0, region: int = 0, humidity: int = 0,
                    cloud_type: int = 0, lightning: bool = False, temperature: float = 0.0, transition: float = 0.0,
                    wind_speed: float = 0.0, wind_from: float = 0.0, big: bool = True) -> bytes:
    """layer: 0 nebbia al suolo, 1-3 nuvole, 4 pioggia, 5 neve, 6 nevischio, 7 grandine, 8 sabbia, 9 polvere."""
    flags = _bits((enabled, 0), (lightning, 3), (cloud_type & 15, 4))
    floats = (temperature, visibility, 0.0, coverage, base, thickness, transition, wind_speed, 0.0, wind_from, 0.0, 0.0)
    return _pack(WEATHER_CONTROL, region, layer, humidity, flags, _bits((scope & 3, 0), (severity & 7, 2)), *floats, big=big)


def view_control(view: int, entity: int, x: float | None = None, y: float | None = None, z: float | None = None,
                 roll: float | None = None, pitch: float | None = None, yaw: float | None = None, group: int = 0,
                 big: bool = True) -> bytes:
    values = (x, y, z, roll, pitch, yaw)
    flags = _bits(*((v is not None, i) for i, v in enumerate(values)))
    return _pack(VIEW_CONTROL, view, group, flags, entity, *(v or 0.0 for v in values), big=big)


def view_definition(view: int, left: float | None = None, right: float | None = None, top: float | None = None,
                    bottom: float | None = None, near: float | None = None, far: float | None = None, group: int = 0,
                    big: bool = True) -> bytes:
    values = (near, far, left, right, top, bottom)
    flags = _bits(*((v is not None, i) for i, v in enumerate(values)))
    return _pack(VIEW_DEFINITION, view, group, flags, 0, *(v or 0.0 for v in values), big=big)


def hat_hot_request(request: int, lat_or_x: float = 0.0, lon_or_y: float = 0.0, alt_or_z: float = 0.0,
                    request_type: int = 2, entity: int | None = None, period: int = 0, big: bool = True) -> bytes:
    """request_type: 0 HAT, 1 HOT, 2 tutti e due (risposta estesa). Con entity: coordinate nei suoi assi."""
    flags = _bits((request_type & 3, 0), (entity is not None, 2))
    return _pack(HAT_HOT_REQUEST, request, flags, period, entity or 0, lat_or_x, lon_or_y, alt_or_z, big=big)


def los_vector_request(request: int, azimuth: float, elevation: float, max_range: float, min_range: float = 0.0,
                       source: tuple[float, float, float] = (0.0, 0.0, 0.0), entity: int | None = None,
                       extended: bool = True, period: int = 0, big: bool = True) -> bytes:
    flags = _bits((extended, 0), (entity is not None, 1))
    return _pack(LOS_VECTOR_REQUEST, request, flags, 0, entity or 0, azimuth, elevation, min_range, max_range,
                 *source, 0, period, big=big)


def los_segment_request(request: int, source: tuple[float, float, float], destination: tuple[float, float, float],
                        extended: bool = True, period: int = 0, big: bool = True) -> bytes:
    """Due punti geodetici (gradi, metri sul mare)."""
    return _pack(LOS_SEGMENT_REQUEST, request, _bits((extended, 0)), 0, 0, *source, *destination, 0, period, 0, big=big)


def collision_segment(entity: int, segment: int, start: tuple[float, float, float], end: tuple[float, float, float],
                      enabled: bool = True, big: bool = True) -> bytes:
    return _pack(COLLISION_SEGMENT, entity, segment, int(enabled), *start, *end, 0, big=big)


# =============================================================================
#  L'IG all'host (per i test: come risponderebbe GeoWorld)
# =============================================================================

def start_of_frame(ig_frame: int, last_host_frame: int, database: int = 0, mode: int = 1, timestamp: int = 0,
                   big: bool = False) -> bytes:
    flags = _bits((mode & 3, 0), (timestamp != 0, 2), (3, 4))
    return _pack(START_OF_FRAME, 3, database, 0, flags, MAGIC, ig_frame, timestamp, last_host_frame, big=big)


def hat_hot_extended(request: int, hat: float, hot: float, valid: bool = True, frame_lsn: int = 0,
                     normal_azimuth: float = 0.0, normal_elevation: float = 90.0, big: bool = False) -> bytes:
    return _pack(HAT_HOT_EXTENDED, request, _bits((valid, 0), (frame_lsn & 15, 4)), hat, hot, 0,
                 normal_azimuth, normal_elevation, big=big)


def los_extended(request: int, visible: bool, distance: float = 0.0, point: tuple[float, float, float] = (0.0, 0.0, 0.0),
                 entity: int | None = None, big: bool = False) -> bytes:
    flags = _bits((True, 0), (entity is not None, 1), (not visible, 2), (visible, 3))
    return _pack(LOS_EXTENDED, request, flags, 1, entity or 0, distance, *point, 0, 0, 0, 0, 0, 0.0, 0.0, big=big)


# =============================================================================
#  Leggere
# =============================================================================

@dataclass
class Message:
    big: bool = False
    packets: list[tuple[int, dict]] = field(default_factory=list)
    unknown: int = 0

    def of(self, code: int) -> list[dict]:
        return [fields for kind, fields in self.packets if kind == code]


def _unpack_fields(code: int, data: bytes, big: bool) -> dict:
    v = struct.unpack((">" if big else "<") + _LAYOUTS[code], data[:SIZES[code]])
    if code == START_OF_FRAME:
        return {"major": v[2], "database": v[3], "status": v[4], "mode": v[5] & 3, "minor": v[5] >> 4,
                "ig_frame": v[7], "timestamp": v[8], "last_host_frame": v[9]}
    if code == IG_CONTROL:
        return {"major": v[2], "database": v[3], "mode": v[4] & 3, "timestamp_valid": bool(v[4] & 4),
                "extrapolation": bool(v[4] & 8), "host_frame": v[6], "timestamp": v[7]}
    if code == ENTITY_CONTROL:
        return {"entity": v[2], "state": v[3] & 3, "attached": bool(v[3] & 4), "clamp": (v[3] >> 5) & 3,
                "type": v[6], "parent": v[7], "roll": v[8], "pitch": v[9], "yaw": v[10], "lat": v[11], "lon": v[12], "alt": v[13]}
    if code == HAT_HOT_RESPONSE:
        return {"id": v[2], "valid": bool(v[3] & 1), "type": (v[3] >> 1) & 1, "height": v[4]}
    if code == HAT_HOT_EXTENDED:
        return {"id": v[2], "valid": bool(v[3] & 1), "hat": v[4], "hot": v[5], "material": v[6],
                "normal_azimuth": v[7], "normal_elevation": v[8]}
    if code == LOS_RESPONSE:
        return {"id": v[2], "valid": bool(v[3] & 1), "entity_valid": bool(v[3] & 2), "visible": bool(v[3] & 4),
                "count": v[4], "entity": v[5], "range": v[6]}
    if code == LOS_EXTENDED:
        return {"id": v[2], "valid": bool(v[3] & 1), "entity_valid": bool(v[3] & 2), "range_valid": bool(v[3] & 4),
                "visible": bool(v[3] & 8), "count": v[4], "entity": v[5], "range": v[6], "point": v[7:10]}
    if code == COLLISION_NOTIFICATION:
        return {"entity": v[2], "segment": v[3], "with_entity": bool(v[4] & 1), "contacted": v[5], "distance": v[7]}
    return {"values": v[2:]}


def parse_message(data: bytes) -> Message:
    """Un messaggio dell'host (IG Control per primo) o dell'IG (Start of Frame per primo)."""
    if len(data) < 8 or data[0] not in (IG_CONTROL, START_OF_FRAME):
        raise ValueError("il primo pacchetto non e' IG Control ne' Start of Frame")
    if data[6:8] == b"\x80\x00":
        big = True
    elif data[6:8] == b"\x00\x80":
        big = False
    else:
        raise ValueError("numero magico sbagliato nei byte 6-7")
    message = Message(big=big)
    at = 0
    while at + 2 <= len(data):
        code, size = data[at], data[at + 1]
        if size < 2 or at + size > len(data):
            raise ValueError(f"pacchetto {code} di lunghezza {size} a {at}: esce dal messaggio")
        if code in _LAYOUTS and size >= SIZES[code]:
            message.packets.append((code, _unpack_fields(code, data[at:at + size], big)))
        else:
            message.unknown += 1
        at += size
    return message


# =============================================================================
#  Il messaggio di prova (lo stesso che scrive geocigi_main.cpp)
# =============================================================================

def fixture_frame() -> bytes:
    """Ogni campo come nel test C++ (TestFixture): le due scritture devono dare gli stessi byte."""
    parts = [
        ig_control(42, timestamp=1234567, timestamp_valid=True, extrapolation=True, database=5),
        entity_control(1, 44.4949, 11.3426, 1500.0, yaw=135.0, pitch=5.0, roll=-10.0, entity_type=7, extrapolation=True),
        entity_control(2, 44.5, 11.35, 0.0, yaw=30.0, entity_type=12, clamp=1),
        articulated_part(2, 1, yaw=45.0),
        short_articulated_part(2, 2, 5, 8.0),
        component_control(COMPONENT_LIGHTS, 1, LIGHT_NAV | LIGHT_ANTICOLLISION, short=True),
        rate_control(1, x=120.0, local=True),
        celestial_sphere(18, 45, date=(2025, 7, 1)),
        atmosphere(visibility=20000.0, temperature=24.0, humidity=60, wind_speed=4.0, wind_from=225.0, model=True),
        weather_control(1, coverage=40.0, base=1800.0, thickness=1200.0, severity=1),
        view_definition(0, left=-35.0, right=35.0, top=20.0, bottom=-20.0),
        view_control(0, 1, x=4.0, z=-1.0, pitch=-3.0),
        hat_hot_request(1, request_type=2, entity=1, period=10),
        los_vector_request(2, 0.0, -30.0, 10000.0, entity=1),
    ]
    return b"".join(parts)


def main_fixture(path: str) -> None:
    import os
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "wb") as handle:
        handle.write(fixture_frame())


# =============================================================================
#  La scena di prova
# =============================================================================

OWNSHIP_TYPE = 1

# Le entita' del generatore della memoria condivisa -> numeri CIGI: 0 l'ownship, poi le altre.
_TYPE_OF = {"AEREO-1": 1, "AEREO-2": 4, "ELICOTTERO": 21}
TANK_ID, TANK_TYPE = 50, 12


@dataclass
class DemoFrame:
    data: bytes
    entities: int


class DemoHost:
    """Costruisce i messaggi della scena, frame per frame (senza rete: run_demo li manda)."""

    def __init__(self, centre_lat: float = entitygen.DEFAULT_CENTRE[0], centre_lon: float = entitygen.DEFAULT_CENTRE[1],
                 rate: float = 60.0, utc: Callable[[], _dt.datetime] | None = None):
        self.scenario = entitygen.demo_scenario(centre_lat, centre_lon)
        self.centre = (centre_lat, centre_lon)
        self.rate = rate
        self.frame = 0
        self.utc = utc or (lambda: _dt.datetime.now(_dt.timezone.utc))
        self.ids = {}
        for index, entity in enumerate(self.scenario.entities):
            self.ids[entity.label] = index if index < 3 else 10 + index

    def message(self, t: float, last_ig_frame: int = 0) -> DemoFrame:
        """Il messaggio del tempo t (secondi dall'avvio)."""
        self.frame += 1
        stamp = int(round(t / 1.0e-5)) & 0xFFFFFFFF
        parts = [ig_control(self.frame, timestamp=stamp, timestamp_valid=True, extrapolation=True, last_ig_frame=last_ig_frame)]
        for entity in self.scenario.entities:
            r = self.scenario.record(entity, t)
            parts.append(entity_control(self.ids[entity.label], r.lat, r.lon, r.alt, yaw=r.yaw, pitch=r.pitch, roll=r.roll,
                                        entity_type=_TYPE_OF.get(entity.label, 81), clamp=1 if entity.clamp else 0,
                                        extrapolation=True))
        # Il carro: fermo vicino al centro, la torretta che gira (6 gradi/s) e il cannone che sale e scende.
        lat = self.centre[0] + 200.0 / 111132.0
        parts.append(entity_control(TANK_ID, lat, self.centre[1], 0.0, yaw=20.0, entity_type=TANK_TYPE, clamp=1))
        parts.append(articulated_part(TANK_ID, 1, yaw=(6.0 * t) % 360.0))
        parts.append(short_articulated_part(TANK_ID, 2, 5, 10.0 + 8.0 * math.sin(0.5 * t)))
        if self.frame == 1 or self.frame % max(1, int(self.rate)) == 0:
            parts.extend(self._environment())
        return DemoFrame(b"".join(parts), len(self.scenario.entities) + 1)

    def _environment(self) -> list[bytes]:
        now = self.utc()
        lights = LIGHT_NAV | LIGHT_ANTICOLLISION
        return [
            celestial_sphere(now.hour, now.minute, date=(now.year, now.month, now.day)),
            atmosphere(visibility=30000.0, temperature=18.0, humidity=55, wind_speed=6.0, wind_from=270.0, model=True),
            weather_control(1, coverage=35.0, base=2000.0, thickness=900.0),
            view_definition(0, left=-40.0, right=40.0, top=24.0, bottom=-24.0),
            view_control(0, 0, x=6.0, z=-1.2, pitch=-2.0),
            component_control(COMPONENT_LIGHTS, 0, lights, short=True),
            component_control(COMPONENT_LIGHTS, 1, lights, short=True),
            hat_hot_request(1, request_type=2, entity=0, period=int(self.rate)),
            los_vector_request(2, 0.0, -30.0, 20000.0, entity=0, period=int(self.rate)),
        ]


def describe_reply(message: Message) -> list[str]:
    lines = []
    for sof in message.of(START_OF_FRAME):
        lines.append(f"  Start of Frame: IG frame {sof['ig_frame']}, ultimo host {sof['last_host_frame']}, modo {sof['mode']}")
    for r in message.of(HAT_HOT_EXTENDED):
        lines.append(f"  HAT/HOT {r['id']}: " + (f"HAT {r['hat']:.1f} m, HOT {r['hot']:.1f} m" if r["valid"] else "non valida (terreno non caricato?)"))
    for r in message.of(HAT_HOT_RESPONSE):
        lines.append(f"  HAT/HOT {r['id']}: {r['height']:.1f} m" if r["valid"] else f"  HAT/HOT {r['id']}: non valida")
    for r in message.of(LOS_EXTENDED) + message.of(LOS_RESPONSE):
        if not r["valid"]:
            lines.append(f"  linea di vista {r['id']}: non valida")
        elif r["visible"]:
            lines.append(f"  linea di vista {r['id']}: libera")
        else:
            who = f"entita' {r['entity']}" if r["entity_valid"] else "terreno"
            lines.append(f"  linea di vista {r['id']}: tagliata a {r['range']:.0f} m ({who})")
    for c in message.of(COLLISION_NOTIFICATION):
        lines.append(f"  collisione: entita' {c['entity']} segmento {c['segment']} a {c['distance']:.1f} m")
    return lines


def run_demo(ig_host: str = "127.0.0.1", ig_port: int = IG_PORT, reply_port: int = HOST_PORT, rate: float = 60.0,
             duration: float | None = None, centre_lat: float = entitygen.DEFAULT_CENTRE[0],
             centre_lon: float = entitygen.DEFAULT_CENTRE[1], report: Callable[[str], None] = print,
             clock: Callable[[], float] = time.monotonic) -> tuple[int, int]:
    """Manda la scena all'IG 'rate' volte al secondo; ascolta le risposte. Ritorna (mandati, ricevuti)."""
    if rate <= 0.0 or rate > 1000.0:
        raise ValueError("la frequenza va da 0 a 1000 Hz")
    host = DemoHost(centre_lat, centre_lon, rate)
    sender = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    receiver = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    receiver.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    receiver.bind(("0.0.0.0", reply_port))
    receiver.setblocking(False)
    sent = received = 0
    last_ig_frame = 0
    report(f"Host CIGI finto: {len(host.scenario.entities) + 1} entita' attorno a {centre_lat:.4f}, {centre_lon:.4f}, "
           f"{rate:g} frame al secondo verso {ig_host}:{ig_port}; risposte sulla porta {reply_port}. Ctrl+C per fermare.")
    report("In Unreal: geo.Cigi.Listen (e geo.Cigi.Camera 1 per guardare dalla vista 0, in cabina dell'entita' 0)")
    period = 1.0 / rate
    start = clock()
    next_report = 5.0
    latest: Message | None = None
    try:
        while True:
            t = clock() - start
            if duration is not None and t >= duration:
                break
            frame = host.message(t, last_ig_frame)
            sender.sendto(frame.data, (ig_host, ig_port))
            sent += 1
            while True:
                try:
                    data, _ = receiver.recvfrom(65536)
                except (BlockingIOError, InterruptedError):
                    break
                except OSError:
                    break
                try:
                    reply = parse_message(data)
                except ValueError as error:
                    report(f"  risposta illeggibile: {error}")
                    continue
                received += 1
                for sof in reply.of(START_OF_FRAME):
                    last_ig_frame = sof["ig_frame"]
                if len(reply.packets) > 1 or latest is None:
                    latest = reply
            if t >= next_report:
                report(f"  t = {t:6.1f} s: {sent} messaggi mandati, {received} risposte" + ("" if received else " (l'IG ascolta?)"))
                if latest is not None:
                    for line in describe_reply(latest):
                        report(line)
                next_report += 5.0
            sleep = start + sent * period - clock()
            if sleep > 0.0:
                time.sleep(sleep)
    except KeyboardInterrupt:
        report("Fermato.")
    finally:
        sender.close()
        receiver.close()
    return sent, received
