"""The offline decoder must agree with the C++ layout (Code/encoding/LifecycleRecorder.h static_asserts 40/48 bytes)."""
import importlib.util
import struct
from pathlib import Path

SPEC = importlib.util.spec_from_file_location("decode_flight_recorder", Path(__file__).resolve().parents[1] / "scripts" / "decode_flight_recorder.py")
dec = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(dec)


def test_layout_sizes_match_the_cpp_static_asserts():
    assert dec.HEADER.size == 40
    assert dec.RECORD.size == 48


def test_decode_round_trip_and_formatting():
    records = [
        (1000, 11, 1, 0x200028, 0x5A6CA, 0, 1, 13, 0, 2, 0),   # OwnershipGained
        (2000, 11, 1, 0xFFFFFFFF, 0x5A6CA, 0, 0, 17, 1, 1, 0),  # NativeOperation enter MoveActor
        (3000, 11, 1, 0xFFFFFFFF, 0x5A6CA, 0, 0, 17, 2, 1, 0),  # exit
    ]
    data = struct.pack("<8sIIQQII", b"EVBLIFE1", 1, 48, 1000, 3, 64, len(records))
    for r in records:
        data += dec.RECORD.pack(*r)
    out = dec.decode(data)
    assert out["capacity"] == 64 and len(out["records"]) == 3
    line = dec.format_record(out["records"][1], out["records"][0][0], out["ticks_per_second"])
    assert "NativeOperation/enter" in line and "op=MoveActor" in line and "server=-" in line and "form=5A6CA" in line


def test_rejects_other_files():
    try:
        dec.decode(b"x" * 100)
    except ValueError:
        return
    raise AssertionError("expected ValueError")


def test_decodes_a_real_dump_written_by_the_cpp_recorder(tmp_path):
    import os
    import subprocess

    exe = Path(__file__).resolve().parents[2] / "build" / "windows" / "x64" / "releasedbg" / "TPTests.exe"
    if not exe.exists():
        import pytest
        pytest.skip("BLOCKED: TPTests.exe not built")
    target = tmp_path / "real.evb"
    env = dict(os.environ, EVB_LIFECYCLE_TEST_DUMP=str(target))
    run = subprocess.run([str(exe), "[lifecycle.recorder]"], env=env, capture_output=True, text=True, timeout=120)
    assert run.returncode == 0, run.stdout[-500:]
    out = dec.decode(target.read_bytes())
    assert out["capacity"] == 64 and out["next_index"] == 100 and len(out["records"]) == 64
    assert out["records"][0][9] == 36 and out["records"][-1][9] == 99  # arg0 of the first and last kept record
    assert "CellAttached/point" in dec.format_record(out["records"][0], out["records"][0][0], out["ticks_per_second"])
