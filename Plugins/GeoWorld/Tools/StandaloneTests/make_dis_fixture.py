"""
Le PDU di prova di DIS scritte da open-dis (un'implementazione di DIS in
Python, da PyPI: pip install opendis), per confrontarle con le nostre.

    python make_dis_fixture.py <cartella TestData>

Scrive dis_fixture.bin: una Entity State, una Fire e una Detonation, una dopo
l'altra. geodis_tests (C++) e tests/test_dis.py (Python) scrivono le stesse
tre PDU con i propri scrittori e devono ottenere gli stessi byte; poi le
leggono e controllano i campi. I valori qui e nei due test sono gli stessi:
se se ne cambia uno, va cambiato in tutti e tre.

open-dis scrive i parametri variabili in un modo generico (un double, un
intero, ...): non si presta a scrivere una parte articolata, e la PDU di prova
non ne ha. Quelli li controllano i test con i byte scritti a mano.
"""

import os
import sys
from io import BytesIO

from opendis import dis7
from opendis.stream import DataOutputStream


def entity_id(site, application, number):
    e = dis7.EntityIdentifier()
    e.simulationAddress.site = site
    e.simulationAddress.application = application
    e.entityNumber = number
    return e


def event_id(site, application, number):
    e = dis7.EventIdentifier()
    e.simulationAddress.site = site
    e.simulationAddress.application = application
    e.eventNumber = number
    return e


def entity_type(kind, domain, country, category, subcategory, specific, extra):
    return dis7.EntityType(kind, domain, country, category, subcategory, specific, extra)


def vector3f(x, y, z):
    v = dis7.Vector3Float()
    v.x, v.y, v.z = x, y, z
    return v


def world(x, y, z):
    w = dis7.WorldCoordinates()
    w.x, w.y, w.z = x, y, z
    return w


def munition():
    return dis7.MunitionDescriptor(entity_type(2, 9, 225, 2, 1, 0, 0), 1000, 1100, 1, 0)


def entity_state():
    p = dis7.EntityStatePdu()
    p.protocolVersion = 7
    p.exerciseID = 3
    p.timestamp = 0x12345679
    p.length = 144
    p.entityID = entity_id(42, 3001, 7)
    p.forceId = 2
    p.entityType = entity_type(1, 1, 225, 1, 1, 3, 0)
    p.entityLinearVelocity = vector3f(1.5, -2.25, 0.125)
    p.entityLocation = world(4472000.25, 601000.5, 4492000.75)
    angles = dis7.EulerAngles()
    angles.psi, angles.theta, angles.phi = 0.5, -0.25, 1.75
    p.entityOrientation = angles
    p.entityAppearance = 0x201030
    p.deadReckoningParameters = dis7.DeadReckoningParameters(
        4, [0] * 15, vector3f(0.5, 0.25, -0.125), vector3f(0.01, -0.02, 0.03))
    text = b"T-72 ALFA"
    p.marking = dis7.EntityMarking(1, list(text) + [0] * (11 - len(text)))
    p.capabilities = 5
    return p


def fire():
    p = dis7.FirePdu()
    p.protocolVersion = 7
    p.exerciseID = 3
    p.timestamp = 0x100
    p.length = 96
    p.firingEntityID = entity_id(42, 3001, 7)
    p.targetEntityID = entity_id(42, 3001, 9)
    p.munitionExpendableID = entity_id(42, 3001, 100)
    p.eventID = event_id(42, 3001, 55)
    p.fireMissionIndex = 12
    p.location = world(4472010.0, 601010.0, 4492010.0)
    p.descriptor = munition()
    p.velocity = vector3f(800.0, 0.0, 10.0)
    p.range = 2500.0
    return p


def detonation():
    p = dis7.DetonationPdu()
    p.protocolVersion = 7
    p.exerciseID = 3
    p.timestamp = 0x200
    p.length = 104
    p.firingEntityID = entity_id(42, 3001, 7)
    p.targetEntityID = entity_id(42, 3001, 9)
    p.explodingEntityID = entity_id(42, 3001, 100)
    p.eventID = event_id(42, 3001, 55)
    p.velocity = vector3f(750.0, -5.0, -20.0)
    p.location = world(4473000.5, 601500.25, 4492500.125)
    p.descriptor = munition()
    p.locationInEntityCoordinates = vector3f(1.5, 0.0, -0.75)
    p.detonationResult = 1
    return p


def serialize(pdu) -> bytes:
    buffer = BytesIO()
    pdu.serialize(DataOutputStream(buffer))
    return buffer.getvalue()


def main() -> None:
    folder = sys.argv[1] if len(sys.argv) > 1 else "."
    data = b"".join(serialize(p) for p in (entity_state(), fire(), detonation()))
    path = os.path.join(folder, "dis_fixture.bin")
    with open(path, "wb") as handle:
        handle.write(data)
    print(f"Scritte {len(data)} byte (144 + 96 + 104) in {path}")


if __name__ == "__main__":
    main()
