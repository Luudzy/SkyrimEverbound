"""Decode a lifecycle_<pid>.evb file written by the Actor Lifecycle Flight Recorder (crash handler or DumpToFile).

Usage: decode_flight_recorder.py FILE [--last N]. Format: 40-byte header (EVBLIFE1) + 48-byte records, oldest first.
Records are only a diagnostic trail: a torn or overwritten slot is skipped by the writer, never reconstructed.
"""
import struct
import sys

HEADER = struct.Struct("<8sIIQQII")  # magic, version, record size, ticks/s, next index, capacity, count
RECORD = struct.Struct("<QIIIIIIHHII4x")  # ticks, tid, session, server, form, binding gen, epoch, type, phase, arg0, arg1 (+4 padding: sizeof(Payload) is 48)
EVENTS = ["Unknown", "SessionStart", "SessionEnd", "ActorSpawnRequested", "ActorRemoved", "LocalActorAssigned", "RemoteBound",
          "ReferenceInvalidated", "CellAttached", "CellDetached", "Ready3D", "AnimationGraphReady", "PhysicsReady", "OwnershipGained",
          "OwnershipChanged", "OwnershipDeclined", "OwnershipRelinquished", "NativeOperation", "PendingCancelled", "DeathState",
          "InventoryRevision", "KillToMatch", "RespawnToMatch"]
OPERATIONS = ["None", "MoveActor", "ForceAction", "Kill", "Resurrect", "SetInventory"]
PHASES = ["point", "enter", "exit"]


def decode(data: bytes):
    magic, version, record_size, tps, next_index, capacity, count = HEADER.unpack_from(data, 0)
    if magic != b"EVBLIFE1" or version != 1 or record_size != RECORD.size:
        raise ValueError("not a version 1 flight recorder file")
    records = [RECORD.unpack_from(data, HEADER.size + i * RECORD.size) for i in range(count)]
    return {"ticks_per_second": tps, "next_index": next_index, "capacity": capacity, "records": records}


def format_record(rec, t0, tps):
    ticks, tid, session, server, form, gen, epoch, kind, phase, arg0, arg1 = rec
    name = EVENTS[kind] if kind < len(EVENTS) else f"Event{kind}"
    arg = f"arg0={arg0:#x} arg1={arg1:#x}"
    if name == "NativeOperation":
        arg = f"op={OPERATIONS[arg0] if arg0 < len(OPERATIONS) else arg0}"
    ms = (ticks - t0) * 1000.0 / tps if tps else 0.0
    unknown = 0xFFFFFFFF
    fmt = lambda v: "-" if v == unknown else f"{v:X}"
    return (f"+{ms:10.3f}ms tid={tid} session={session} {name}/{PHASES[phase] if phase < 3 else phase} "
            f"server={fmt(server)} form={fmt(form)} gen={gen} epoch={epoch} {arg}")


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    last = None
    if "--last" in argv:
        last = int(argv[argv.index("--last") + 1])
    decoded = decode(open(argv[1], "rb").read())
    records = decoded["records"][-last:] if last else decoded["records"]
    t0 = records[0][0] if records else 0
    print(f"capacity={decoded['capacity']} written={decoded['next_index']} shown={len(records)}")
    for rec in records:
        print(format_record(rec, t0, decoded["ticks_per_second"]))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
