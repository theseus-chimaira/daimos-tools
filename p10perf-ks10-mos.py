#!/usr/bin/env python3
"""Event-level, single-port KS10 MOS controller timing experiment.

Time is measured in nominal 150 ns T clocks. DEC TM-001 section
5.6.1 and TM-002 sections 5.6.1, 5.7 describe the command/data
separation. The nominal six-clock clean read is anchored at the
900 ns read/bus-release point in TM-001. Sub-clock phases are
not represented. Write recovery is an explicit input, not a
fitted or assumed hardware constant. No refresh/DMA arbitration
or historical calibration is implied.
"""
from dataclasses import dataclass

T_NS = 150
CYCLE_TICKS = 6


def ticks(value, name):
    if type(value) is not int or value < 0:
        raise ValueError("invalid " + name)
    return value


@dataclass(frozen=True)
class Read:
    command: int
    response: int
    available: int

    def wait(self, consume):
        return max(0, self.response - ticks(consume, "consume time"))


@dataclass(frozen=True)
class Write:
    command: int
    data: int
    available: int

    def wait(self, consume):
        # The CPU write delay ends at command grant, not array recovery.
        return max(0, self.command - ticks(consume, "consume time"))


class MOS:
    """One memory controller, constant-size state, independent CPU clock.

    Calls must arrive in nondecreasing request-time order. Each request
    is scheduled at the earliest available command boundary. This is
    an uncontended, no-refresh model, not a general bus arbitrator.
    """

    def __init__(self):
        self.available = 0
        self.last_request = 0

    def _command(self, request):
        request = ticks(request, "request time")
        if request < self.last_request:
            raise ValueError("requests out of order")
        self.last_request = request
        return max(request, self.available)

    def read(self, request, corrected=False):
        if type(corrected) is not bool:
            raise ValueError("invalid ECC flag")
        command = self._command(request)
        response = command + CYCLE_TICKS + int(corrected)
        self.available = response
        return Read(command, response, self.available)

    def write(self, request, data_ready, *, recovery):
        data_ready = ticks(data_ready, "write-data time")
        recovery = ticks(recovery, "write recovery")
        if recovery == 0:
            raise ValueError("write recovery must be explicit and positive")
        command = self._command(request)
        data = max(command + 1, data_ready)
        # Earliest data cycle follows the command. A late write holds
        # the bus until data arrives and the array recovery completes.
        self.available = max(command + CYCLE_TICKS, data + recovery)
        return Write(command, data, self.available)

    @staticmethod
    def local_read(consume):
        # A cache or AC reference uses the local read path. No MOS
        # command and no MOS wait; CPU execution clocks still apply.
        ticks(consume, "consume time")
        return 0
