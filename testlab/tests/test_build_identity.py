import importlib.util
from pathlib import Path

SPEC = importlib.util.spec_from_file_location("verify_build_identity", Path(__file__).resolve().parents[1] / "scripts" / "verify_build_identity.py")
vbi = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(vbi)


def _write(tmp_path, name, body):
    p = tmp_path / name
    p.write_bytes(body)
    return p


def test_consistent_binaries_pass(tmp_path):
    a = _write(tmp_path, "a.bin", b"xx v1.8.4-71-gb857ee00 yy")
    b = _write(tmp_path, "b.bin", b"v1.8.4-71-gb857ee00")
    ok, report = vbi.check([a, b])
    assert ok and report["a.bin"]["versions"] == ["v1.8.4-71-gb857ee00"]


def test_mixed_versions_are_rejected(tmp_path):
    a = _write(tmp_path, "a.bin", b"v1.8.4-71-gb857ee00")
    b = _write(tmp_path, "b.bin", b"v1.8.4-44-g6d791877")
    assert not vbi.check([a, b])[0]


def test_a_binary_with_two_versions_is_rejected(tmp_path):
    a = _write(tmp_path, "a.bin", b"v1.8.4-71-gb857ee00 and v1.8.4-44-g6d791877")
    assert not vbi.check([a])[0]


def test_a_binary_without_a_version_is_rejected(tmp_path):
    assert not vbi.check([_write(tmp_path, "a.bin", b"nothing")])[0]
