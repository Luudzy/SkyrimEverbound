import hashlib
import importlib.util
import json
from pathlib import Path
from zipfile import ZipFile

spec = importlib.util.spec_from_file_location(
    "package_manifest", Path(__file__).resolve().parents[1] / "scripts" / "package_manifest.py"
)
pm = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pm)


def test_build_and_verify_manifest_filters_and_detects_changes(tmp_path):
    build = tmp_path / "releasedbg"
    build.mkdir()
    exe = build / "SkyrimTogetherServer.exe"
    dll = build / "STServer.dll"
    pdb = build / "STServer.pdb"
    sub = build / "sub"
    sub.mkdir()
    nested = sub / "ignored.dll"

    exe.write_bytes(b"server-exe-bytes")
    dll.write_bytes(b"server-dll-bytes")
    pdb.write_bytes(b"debug-symbols")
    nested.write_bytes(b"nested-dll")

    manifest = pm.build_manifest(build, patterns=["*.dll", "*.exe"], recursive=False)

    assert manifest["schema_version"] == 1
    assert manifest["file_count"] == 2
    assert manifest["total_bytes"] == len(b"server-exe-bytes") + len(b"server-dll-bytes")
    paths = [entry["path"] for entry in manifest["files"]]
    assert paths == ["STServer.dll", "SkyrimTogetherServer.exe"]
    assert manifest["files"][0]["sha256"] == hashlib.sha256(b"server-dll-bytes").hexdigest()
    assert manifest["files"][1]["sha256"] == hashlib.sha256(b"server-exe-bytes").hexdigest()

    missing, mismatched, extra = pm.verify_manifest(build, manifest, strict=True)
    assert (missing, mismatched, extra) == ([], [], [])

    # Detect content change of same size
    dll.write_bytes(b"SERVER-DLL-BYTES")
    missing, mismatched, extra = pm.verify_manifest(build, manifest, strict=True)
    assert missing == []
    assert mismatched == ["STServer.dll"]
    assert extra == []

    # Restore and test missing + extra detection
    dll.write_bytes(b"server-dll-bytes")
    exe.unlink()
    (build / "extra.dll").write_bytes(b"new")
    missing, mismatched, extra = pm.verify_manifest(build, manifest, strict=True)
    assert missing == ["SkyrimTogetherServer.exe"]
    assert mismatched == []
    assert extra == ["extra.dll"]


def test_cli_writes_json_sha256sums_and_verifies(tmp_path):
    build = tmp_path / "bin"
    build.mkdir()
    (build / "a.dll").write_bytes(b"alpha")
    (build / "b.exe").write_bytes(b"beta")

    out_json = tmp_path / "out" / "manifest.json"
    out_sums = tmp_path / "out" / "SHA256SUMS.txt"

    rc = pm.main(
        [
            "--dir",
            str(build),
            "--include",
            "*.dll",
            "*.exe",
            "--out",
            str(out_json),
            "--sha256sums",
            str(out_sums),
        ]
    )
    assert rc == 0
    loaded = json.loads(out_json.read_text(encoding="utf-8"))
    assert loaded["file_count"] == 2
    sums_lines = out_sums.read_text(encoding="utf-8").strip().splitlines()
    assert len(sums_lines) == 2
    assert sums_lines[0].endswith("  a.dll")
    assert sums_lines[1].endswith("  b.exe")

    assert pm.main(["--dir", str(build), "--verify", str(out_json), "--strict"]) == 0
    (build / "a.dll").write_bytes(b"ALPHA")
    assert pm.main(["--dir", str(build), "--verify", str(out_json), "--strict"]) == 1


def test_cli_checks_final_zip_against_staging(tmp_path):
    stage = tmp_path / "stage"
    (stage / "UI").mkdir(parents=True)
    (stage / "UI/index.html").write_bytes(b"playable UI")
    (stage / "runtime.dll").write_bytes(b"runtime")
    archive = tmp_path / "playable.zip"
    manifest = tmp_path / "manifest.json"
    args = [
        "--dir", str(stage), "--include", "*", "--recursive",
        "--archive", str(archive), "--out", str(manifest),
    ]

    with ZipFile(archive, "w") as zip_file:
        zip_file.write(stage / "UI/index.html", "UI/index.html")
        zip_file.write(stage / "runtime.dll", "runtime.dll")

    assert pm.main(args) == 0
    result = json.loads(manifest.read_text(encoding="utf-8"))
    assert result["archive"] == {"name": archive.name, "sha256": pm.sha256_file(archive)}
    assert [entry["path"] for entry in result["files"]] == ["UI/index.html", "runtime.dll"]

    with ZipFile(archive, "w") as zip_file:
        zip_file.writestr("runtime.dll", b"RUNTIME")
        zip_file.writestr("extra.txt", b"unexpected")

    assert pm.verify_archive(archive, result) == (["UI/index.html"], ["runtime.dll"], ["extra.txt"])
    assert pm.main(args) == 1
    assert json.loads(manifest.read_text(encoding="utf-8")) == result
