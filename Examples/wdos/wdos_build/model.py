"""Build artifact data models."""
from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path


@dataclass
class InstallSpec:
    host_path: Path
    dos_path: str | None = None
    artifact_id: str | None = None
    stem: str | None = None
    namespace: str = "artifacts"
    default_path: str = "/"
    default_suffix: str = ".img"


@dataclass
class BuildResult:
    installs: list[InstallSpec] = field(default_factory=list)
    host: dict[str, Path] = field(default_factory=dict)
