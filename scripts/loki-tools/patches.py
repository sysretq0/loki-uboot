"""Board-scoped static security patch application and verification."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Iterable


class PatchVerificationError(RuntimeError):
    """Raised when a board static security patch does not match stock counts."""


@dataclass(frozen=True)
class PatchRule:
    """Single byte-pattern replacement rule scoped to one or more subpartitions."""

    name: str
    targets: tuple[str, ...]
    needle: bytes
    replacement: bytes
    description: str = ""

    def __post_init__(self) -> None:
        if len(self.needle) != len(self.replacement):
            raise ValueError(
                f"patch rule {self.name!r}: needle/replacement length mismatch "
                f"({len(self.needle)} != {len(self.replacement)})"
            )
        if not self.needle:
            raise ValueError(f"patch rule {self.name!r}: empty needle")


@dataclass(frozen=True)
class PatchHit:
    """One applied patch instance."""

    target: str
    rule_name: str
    offset: int


def parse_patch_rules(
    board_data: dict,
    include_force_green: bool = True,
) -> list[PatchRule]:
    """Load and validate static patch rules declared in board.json."""
    raw_rules = board_data.get("security_patch_rules")
    if not isinstance(raw_rules, list) or not raw_rules:
        raise PatchVerificationError("board.json missing non-empty security_patch_rules")

    rules: list[PatchRule] = []
    for entry in raw_rules:
        name = entry["name"]
        if name == "force_green_state" and not include_force_green:
            continue
        targets = tuple(entry["targets"])
        needle = bytes.fromhex(entry["needle"])
        replacement = bytes.fromhex(entry["replacement"])
        desc = entry.get("description", "")
        rules.append(
            PatchRule(
                name=name,
                targets=targets,
                needle=needle,
                replacement=replacement,
                description=desc,
            )
        )
    return rules


def parse_expected_counts(
    board_data: dict,
    include_force_green: bool = True,
) -> dict[tuple[str, str], int]:
    """Parse board.json security_patches expectations into (target, rule) -> count."""
    raw_expected = board_data.get("security_patches")
    if not isinstance(raw_expected, dict) or not raw_expected:
        raise PatchVerificationError("board.json missing non-empty security_patches")

    expected: dict[tuple[str, str], int] = {}
    for key, count in raw_expected.items():
        if ":" not in key:
            raise PatchVerificationError(f"invalid security_patches key {key!r} (want target:rule)")
        target, rule_name = key.split(":", 1)
        if rule_name == "force_green_state" and not include_force_green:
            continue
        expected[(target, rule_name)] = int(count)
    return expected


def apply_patch_rule(buf: bytearray, target: str, rule: PatchRule) -> list[PatchHit]:
    """Find every occurrence of rule.needle in buf and overwrite with rule.replacement."""
    hits: list[PatchHit] = []
    needle = rule.needle
    repl = rule.replacement
    nlen = len(needle)
    pos = 0
    while True:
        idx = buf.find(needle, pos)
        if idx == -1:
            break
        buf[idx : idx + nlen] = repl
        hits.append(PatchHit(target=target, rule_name=rule.name, offset=idx))
        pos = idx + nlen
    return hits


def apply_board_patches(
    subpartitions: Iterable,
    board_data: dict,
    include_force_green: bool = True,
) -> list[PatchHit]:
    """Apply and verify all board static security patches across matching subpartitions.

    Fails closed (raises PatchVerificationError) if any (target, rule) count
    differs from board_data['security_patches'].
    """
    rules = parse_patch_rules(board_data, include_force_green=include_force_green)
    expected = parse_expected_counts(board_data, include_force_green=include_force_green)

    by_name = {sp.name: sp for sp in subpartitions}
    actual_counts: dict[tuple[str, str], int] = {}
    all_hits: list[PatchHit] = []

    for rule in rules:
        for target in rule.targets:
            sp = by_name.get(target)
            if sp is None:
                continue
            buf = bytearray(sp.data)
            hits = apply_patch_rule(buf, target, rule)
            if hits:
                sp.update_data(bytes(buf))
                all_hits.extend(hits)
            actual_counts[(target, rule.name)] = len(hits)

    # Compare actual hits against expected pin table cleanly.
    all_keys = set(expected) | {k for k, v in actual_counts.items() if v > 0}
    mismatches: list[str] = []
    for target, rule_name in sorted(all_keys):
        exp = expected.get((target, rule_name), 0)
        act = actual_counts.get((target, rule_name), 0)
        if act != exp:
            mismatches.append(f"{target}:{rule_name}: expected {exp}, got {act}")

    if mismatches:
        raise PatchVerificationError(
            "static security patch count mismatch: " + "; ".join(mismatches)
        )

    return all_hits
