# SPDX-License-Identifier: GPL-3.0-or-later
"""The fields of what the API answers, as controller/openapi.json has them.
The answers are plain dicts."""

from typing import TypedDict


class Agent(TypedDict, total=False):
    id: str
    address: str
    tls: bool
    has_token: bool
    state: str                  # connecting, online or offline
    checked_at: str | None
    error: dict | None


class Port(TypedDict, total=False):
    id: str
    name: str | None
    description: str | None
    speed_mbps: float
    mtu: int
    transmit_mode: str
    link: str                   # up, down or unknown
    lease: dict | None
    exact_interleaved_rates: bool


class Lease(TypedDict, total=False):
    id: str
    port: str
    by: str
    state: str                  # pending, active, releasing, failed or lost
    ttl_sec: int
    expires: str | None
    job: str
    error: dict | None


class Job(TypedDict, total=False):
    id: str
    state: str
    created_at: str | None
    created_by: str
    started_at: str | None
    ended_at: str | None
    scenario_sha256: str
    options: dict
    stop_requested: bool
    error: dict | None
    issues: list
    warnings: list[str]
