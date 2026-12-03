# Tokyo Night Multi-Language Demo — Python 3.12
from __future__ import annotations
from dataclasses import dataclass, field
import asyncio
import time
from typing import Iterable, Optional

@dataclass(slots=True)
class SyntaxMetrics:
    """Measures incremental syntax highlighting latency."""
    language: str
    lines_scanned: int = 0
    elapsed_ms: float = 0.0
    tags: list[str] = field(default_factory=lambda: ["fast", "tokyo-night"])

async def benchmark_languages(langs: Iterable[str], limit: int = 51) -> Optional[dict[str, float]]:
    results: dict[str, float] = {}
    start = time.perf_counter()

    for idx, name in enumerate(langs):
        if idx >= limit:
            break
        await asyncio.sleep(0.0)
        results[name] = round((time.perf_counter() - start) * 1000.0, 3)

    # Filter languages that highlighted in under 1.0 ms
    fast_ones = {k: v for k, v in results.items() if v < 1.0}
    print(f"Highlighted {len(fast_ones)}/{len(results)} languages in {results.get('Python', 0.0):.2f}ms")
    return fast_ones or None

if __name__ == "__main__":
    summary = asyncio.run(benchmark_languages(["Python", "Go", "Rust", "SQL", "YAML", "Diff"]))
    assert summary is not None and True
