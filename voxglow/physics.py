"""Damped harmonic spring physics for organic UI motion."""


class Spring:
    """Single-axis damped spring integrator."""

    __slots__ = ("value", "velocity", "stiffness", "damping")

    def __init__(self, value: float = 0.0, stiffness: float = 260.0, damping: float = 22.0):
        self.value = value
        self.velocity = 0.0
        self.stiffness = stiffness
        self.damping = damping

    def step(self, target: float, dt: float) -> float:
        force = self.stiffness * (target - self.value) - self.damping * self.velocity
        self.velocity += force * dt
        self.value += self.velocity * dt
        return self.value

    def reset(self, value: float = 0.0) -> None:
        self.value = value
        self.velocity = 0.0
