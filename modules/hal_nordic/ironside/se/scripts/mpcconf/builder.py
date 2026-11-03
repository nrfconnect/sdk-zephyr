"""
Copyright (c) 2026 Nordic Semiconductor ASA
SPDX-License-Identifier: Apache-2.0
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any

from periphconf.builder import OwnerId

EDT = Any
Node = Any

# DT nordic,access permission bits (nordic-owned-memory.h)
_PERM_R = 1 << 0
_PERM_W = 1 << 1
_PERM_X = 1 << 2
_PERM_S = 1 << 3

# Override region addresses must be aligned to this value.
_MPC_OVERRIDE_GRANULARITY = 4096


class BuilderError(RuntimeError): ...


class BadDevicetreeError(BuilderError): ...


@dataclass(frozen=True)
class OwnedMemoryMpcRule:
    """SoC-specific MPC110 override target for an owned-memory nodelabel."""

    nodelabel: str
    override_index: int
    owner_id: OwnerId
    masterport_mask: int


@dataclass(frozen=True)
class MpcconfLookupTables:
    owned_memory_rules: list[OwnedMemoryMpcRule]


@dataclass(frozen=True)
class MpcRegion:
    nodelabel: str
    override_index: int
    owner_id: OwnerId
    read: bool
    write: bool
    execute: bool
    secure: bool
    masterport: int


def _access_pairs(node: Node) -> list[tuple[int, int]]:
    prop = node.props.get("nordic,access")
    if prop is None:
        raise BadDevicetreeError(f"{node.path}: nordic,access is required for MPCCONF generation")
    vals = [int(x) for x in prop.val]
    if len(vals) % 2 != 0:
        raise BadDevicetreeError(f"{node.path}: nordic,access must have an even number of cells")
    return list(zip(vals[0::2], vals[1::2], strict=True))


class MpcconfBuilder:
    def __init__(self, dt: EDT, lookup_tables: MpcconfLookupTables) -> None:
        self._dt = dt
        self._lookup_tables = lookup_tables
        self._regions: list[MpcRegion] = []

    def add_soc_owned_memory_mpc_rules(self) -> None:
        for rule in self._lookup_tables.owned_memory_rules:
            self._add_owned_memory_mpc(rule)

    def _add_owned_memory_mpc(self, rule: OwnedMemoryMpcRule) -> None:
        node = self._dt.label2node.get(rule.nodelabel)
        if node is None or node.status != "okay":
            return

        if "nordic,owned-memory" not in node.compats:
            raise BadDevicetreeError(
                f"Nodelabel '{rule.nodelabel}' is not compatible with nordic,owned-memory"
            )

        reg = node.props["reg"].val
        start = int(reg[0])
        end = start + int(reg[1])
        if start % _MPC_OVERRIDE_GRANULARITY or end % _MPC_OVERRIDE_GRANULARITY:
            raise BadDevicetreeError(
                f"{node.path}: region 0x{start:08x}-0x{end:08x} must be aligned to "
                f"{_MPC_OVERRIDE_GRANULARITY} bytes"
            )

        pairs = _access_pairs(node)
        perm = 0
        for _owner, p in pairs:
            perm |= p

        self._regions.append(
            MpcRegion(
                nodelabel=rule.nodelabel,
                override_index=rule.override_index,
                owner_id=rule.owner_id,
                read=bool(perm & _PERM_R),
                write=bool(perm & _PERM_W),
                execute=bool(perm & _PERM_X),
                secure=bool(perm & _PERM_S),
                masterport=rule.masterport_mask,
            )
        )

    def build_generated_source(self, generated_by: str) -> str:
        lines = [
            f"/* {generated_by} */",
            "",
            "#include <zephyr/devicetree.h>",
            "#include <ironside_zephyr/se/uicr_mpcconf.h>",
            "",
        ]

        for reg in self._regions:
            node = f"DT_NODELABEL({reg.nodelabel})"
            lines.extend(
                [
                    f"/* {reg.nodelabel} => MPC110 override {reg.override_index} */",
                    "UICR_MPCCONF_ENTRY(UICR_MPCCONF_OVERRIDE(",
                    f"\t&NRF_MPC110->OVERRIDE[{reg.override_index}],",
                    f"\t/* R */ {str(reg.read).lower()}, /* W */ {str(reg.write).lower()}, "
                    f"/* X */ {str(reg.execute).lower()}, /* S */ {str(reg.secure).lower()},",
                    f"\tDT_REG_ADDR({node}),",
                    f"\tDT_REG_ADDR({node}) + DT_REG_SIZE({node}),",
                    f"\t/* {reg.owner_id.name} */ {int(reg.owner_id)},",
                    f"\t/* MASTERPORT */ {hex(reg.masterport)}));",
                ]
            )

        lines.append("")
        return "\n".join(lines)
