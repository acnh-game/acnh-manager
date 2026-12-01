"""Helpers for the signed Agent channel served from the repository root."""

from __future__ import annotations

import copy


LEGACY_AGENT_COMPAT = {
    "dirty": False,
    "buildFlags": 2,
}


def with_legacy_agent_compat(canonical: dict) -> dict:
    """Return the served view expected by Manager <=2.3.2."""
    served = copy.deepcopy(canonical)
    agent = served.get("agent")
    if not isinstance(agent, dict):
        raise ValueError("canonical manifest agent must be an object")
    agent.update(LEGACY_AGENT_COMPAT)
    return served


def strip_legacy_agent_compat(served_agent: object, canonical_agent: object):
    """Return a canonical-equivalent agent object and its legacy overlay."""
    if not isinstance(served_agent, dict) or not isinstance(canonical_agent, dict):
        return served_agent, {}, False
    normalized = dict(served_agent)
    overlay = {
        key: normalized[key]
        for key in LEGACY_AGENT_COMPAT
        if key in normalized and key not in canonical_agent
    }
    if not overlay:
        return normalized, {}, True
    exact_types = (
        type(overlay.get("dirty")) is bool and
        type(overlay.get("buildFlags")) is int
    )
    if not exact_types or overlay != LEGACY_AGENT_COMPAT:
        return dict(served_agent), overlay, False
    for key in LEGACY_AGENT_COMPAT:
        normalized.pop(key)
    return normalized, overlay, True


def build_served_manifest(canonical: dict, manager: dict) -> dict:
    """Build a remote channel manifest while retaining Manager self-update."""
    if not isinstance(manager, dict):
        raise ValueError("existing served manifest must carry a manager object")
    served = with_legacy_agent_compat(canonical)
    served["manager"] = copy.deepcopy(manager)
    return served
