"""The policy and value networks in PyTorch, matching native/net.c.

The weight block written by `write_block` is what the hook reads: see native/net.h for the layout.
"""

import struct

import numpy as np
import torch
from torch import nn

NET_MAGIC = 0x54454E54  # "TNET"
NET_LAYOUT = 1
NET_HEADER_BYTES = 64
ACTIVATIONS = {"tanh": 0, "relu": 1}
ACTIONS = 18


def mlp(inputs, hidden, outputs, activation):
    act = nn.Tanh if activation == "tanh" else nn.ReLU
    return nn.Sequential(
        nn.Linear(inputs, hidden), act(),
        nn.Linear(hidden, hidden), act(),
        nn.Linear(hidden, outputs),
    )


class PolicyValue(nn.Module):
    """Separate action and value networks, each with two hidden layers."""

    def __init__(self, inputs, hidden=128, actions=ACTIONS, activation="tanh"):
        super().__init__()
        self.inputs, self.hidden, self.actions, self.activation = inputs, hidden, actions, activation
        self.actor = mlp(inputs, hidden, actions, activation)
        self.critic = mlp(inputs, hidden, 1, activation)

    def forward(self, x):
        return self.actor(x), self.critic(x).squeeze(-1)


def grow_inputs(saved, inputs):
    """A checkpoint carried on with new inputs added at the end. Their weights start at 0, so the
    network plays exactly as before until it learns to use them. Returns how many were added."""
    old = saved["model"]["actor.0.weight"].shape[1]
    if inputs <= old:
        return 0

    def pad(t, fill=None):
        extra = t.new_zeros(t.shape[0], inputs - old)
        if fill is not None:
            extra += fill
        return torch.cat([t, extra], dim=1)
    hidden = saved["model"]["actor.0.weight"].shape[0]
    for net in ("actor", "critic"):
        saved["model"][f"{net}.0.weight"] = pad(saved["model"][f"{net}.0.weight"])
    for state in saved["optimizer"]["state"].values():
        if state["exp_avg"].shape == (hidden, old):
            state["exp_avg"] = pad(state["exp_avg"])
            # Adam's running squares: the old inputs' average, so the first steps aren't oversized.
            state["exp_avg_sq"] = pad(state["exp_avg_sq"], state["exp_avg_sq"].mean(dim=1, keepdim=True))
    return inputs - old


def _floats(net):
    parts = []
    for layer in net:
        if isinstance(layer, nn.Linear):
            # nn.Linear stores one row per output, the same order native/net.c reads.
            parts.append(layer.weight.detach().cpu().float().numpy().ravel())
            parts.append(layer.bias.detach().cpu().float().numpy().ravel())
    return np.concatenate(parts)


def weight_block(model, update=0):
    header = struct.pack(
        "<7I", NET_MAGIC, NET_LAYOUT, ACTIVATIONS[model.activation],
        model.inputs, model.hidden, model.actions, update,
    ).ljust(NET_HEADER_BYTES, b"\0")
    body = np.concatenate([_floats(model.actor), _floats(model.critic)]).astype("<f4")
    return header + body.tobytes()


def write_block(model, path, update=0):
    with open(path, "wb") as f:
        f.write(weight_block(model, update))
