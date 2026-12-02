"""Validate the source-to-relay measurement independently of live transport."""

import pytest

from scripts.replication_profile import relay_latency


def write_batches(path, batches):
    path.write_text(
        "".join(f"[client] PROFILE_BATCH tick={tick} counter={counter}\n" for tick, counter in batches),
        encoding="utf-8",
    )


def test_relay_latency_counts_reordered_duplicate_and_missing_batches(tmp_path):
    source = tmp_path / "source.log"
    observer = tmp_path / "observer.log"
    steady_batches = [(tick, 1000 + (tick - 2) * 100) for tick in range(2, 8)]
    write_batches(source, [(1, 990), *steady_batches, (8, 2000)])
    write_batches(observer, [(1, 995), (3, 1120), (2, 1010), (2, 1030), (4, 1240), (8, 2001)])

    result = relay_latency(source, [observer], frequency=1000, start=1000, seconds=1)

    assert result["source_batches"] == 6
    assert result["observers"] == [{
        "log": "observer.log",
        "received_full_batches": 3,
        "missing_full_batches": 3,
        "duplicate_full_batches": 1,
        "min_ms": 10,
        "median_ms": 20,
        "p95_ms": 40,
        "max_ms": 40,
    }]


def test_relay_latency_rejects_negative_elapsed_time(tmp_path):
    source = tmp_path / "source.log"
    observer = tmp_path / "observer.log"
    write_batches(source, [(tick, 1000 + tick * 100) for tick in range(6)])
    write_batches(observer, [(1, 1099)])

    with pytest.raises(RuntimeError, match="invalid source-to-relay measurements"):
        relay_latency(source, [observer], frequency=1000, start=1000, seconds=1)
