"""Real-progress event stream (NDJSON) for the Builder backend MVP.

Only truthful counters (completed/total, bytes, counts) are allowed. Fabricated
percentages or ETAs are rejected (AGENTS.md §5.14).
"""

from __future__ import annotations

import json
from pathlib import Path

FORBIDDEN_FIELDS = frozenset({"eta", "eta_seconds", "percent", "percentage"})


class EventStream:
    def __init__(self, path: Path) -> None:
        self.path = Path(path)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self._fh = open(self.path, "w", encoding="utf-8")
        self.seq = 0
        self.records: list[dict] = []

    def emit(self, stage: str, event: str, **fields) -> dict:
        bad = FORBIDDEN_FIELDS.intersection(fields)
        if bad:
            raise ValueError(f"fabricated progress field(s) forbidden: {sorted(bad)}")
        self.seq += 1
        record = {"seq": self.seq, "stage": stage, "event": event, **fields}
        self.records.append(record)
        self._fh.write(json.dumps(record, sort_keys=True) + "\n")
        self._fh.flush()
        return record

    def close(self) -> None:
        self._fh.close()

    @staticmethod
    def read(path: Path) -> list[dict]:
        records = []
        for line in Path(path).read_text(encoding="utf-8").splitlines():
            if line.strip():
                records.append(json.loads(line))
        return records
