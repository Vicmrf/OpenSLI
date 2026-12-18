"""Experimental presentation scheduling policy. No GPU or display backend."""
from dataclasses import dataclass
from math import isfinite, ceil

@dataclass(frozen=True)
class Frame:
    id: int
    deadline_ms: float
    epoch: int

class Scheduler:
    def __init__(self, capacity=3, margin_ms=1.0):
        if capacity not in (2,3) or not isfinite(margin_ms) or margin_ms < 0:
            raise ValueError("invalid configuration")
        self.capacity = capacity
        self.margin = margin_ms
        self.pending = []
        self.epoch = 0
        self.last_id = -1
        self.samples = []
    def reset(self):
        self.epoch += 1
        self.pending.clear()
        self.samples.clear()
        self.last_id = -1
    def observe(self, transfer, processing, composition):
        parts = (transfer, processing, composition)
        if any(not isfinite(x) or x < 0 for x in parts):
            raise ValueError("invalid timing")
        self.samples = (self.samples + [sum(parts)])[-120:]
    def estimate(self):
        if len(self.samples) < 20:
            return float("inf")
        ordered = sorted(self.samples)
        return ordered[ceil(.95 * len(ordered))-1] + self.margin
    def admit(self, frame, now_ms, supported=True):
        if not supported or frame.epoch != self.epoch or frame.id <= self.last_id:
            return False
        if not isfinite(now_ms) or not isfinite(frame.deadline_ms):
            return False
        if len(self.pending) >= self.capacity:
            return False
        if now_ms + self.estimate() * (len(self.pending)+1) > frame.deadline_ms:
            return False
        self.pending.append(frame)
        self.last_id = frame.id
        return True
    def complete(self, frame, now_ms):
        if not self.pending or self.pending[0] != frame:
            return False
        self.pending.pop(0)
        return isfinite(now_ms) and now_ms <= frame.deadline_ms and frame.epoch == self.epoch
