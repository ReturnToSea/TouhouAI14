"""Checks that the hook's networks (native/net.c, through native/build/net_test.exe) give the same
results as PyTorch (tools/train/net.py) for the same weights and inputs.

    .venv\\Scripts\\python tools\\train\\check_net.py [--vectors 20000]

Runs several cases: both activations, PyTorch's starting weights and larger ones, and inputs of
several sizes. For each it compares the policy outputs, values, log probabilities, the most likely
action, and the action sampled from the same random number, against PyTorch on the CPU and on the GPU.
"""

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
import torch

sys.path.insert(0, str(Path(__file__).resolve().parent))
from net import ACTIONS, PolicyValue, write_block  # noqa: E402

REPO = Path(__file__).resolve().parents[2]
NET_TEST = REPO / "native" / "build" / "net_test.exe"
INPUTS = 600  # about the size of the agreed input vector


def sample(logits, uniforms):
    """The same sampling rule as net_sample in native/net.c, in float64."""
    p = np.exp(logits - logits.max(axis=1, keepdims=True))
    cumulative = np.cumsum(p, axis=1) / p.sum(axis=1, keepdims=True)
    return np.minimum((cumulative < uniforms[:, None]).sum(axis=1), ACTIONS - 1)


def run_case(name, activation, weight_scale, input_scale, vectors, tmp, rng):
    torch.manual_seed(int(rng.integers(1 << 30)))
    model = PolicyValue(INPUTS, 128, ACTIONS, activation)
    with torch.no_grad():
        for p in model.parameters():
            p.mul_(weight_scale)
    inputs = (rng.standard_normal((vectors, INPUTS)) * input_scale).astype("<f4")
    # Some inputs are exactly zero, as empty bullet slots will be.
    inputs[:, INPUTS // 2:] *= rng.random((vectors, 1)) < 0.5
    uniforms = rng.random(vectors).astype("<f4")
    paths = {k: tmp / f"{name}.{k}" for k in ("w", "in", "u", "out")}
    write_block(model, paths["w"])
    inputs.tofile(paths["in"])
    uniforms.tofile(paths["u"])
    subprocess.run([str(NET_TEST), *(str(paths[k]) for k in ("w", "in", "u", "out"))],
                   check=True, capture_output=True)
    c = np.fromfile(paths["out"], dtype="<f4").reshape(vectors, ACTIONS + 3)
    c_logits, c_value, c_action, c_logp = c[:, :ACTIONS], c[:, ACTIONS], c[:, ACTIONS + 1].astype(int), c[:, ACTIONS + 2]

    results = []
    devices = ["cpu"] + (["cuda"] if torch.cuda.is_available() else [])
    for device in devices:
        m = model.to(device)
        with torch.no_grad():
            logits, value = m(torch.from_numpy(inputs).to(device))
            logp_all = torch.log_softmax(logits, dim=1)
        logits, value, logp_all = (t.double().cpu().numpy() for t in (logits, value, logp_all))
        torch_logp = logp_all[np.arange(vectors), c_action]
        torch_sample = sample(logits, uniforms.astype(np.float64))
        results.append({
            "case": name, "device": device,
            "logit_diff": np.abs(c_logits - logits).max(),
            "value_diff": np.abs(c_value - value).max(),
            "logp_diff": np.abs(c_logp - torch_logp).max(),
            "top_action_same": (c_logits.argmax(1) == logits.argmax(1)).mean(),
            "sampled_same": (c_action == torch_sample).mean(),
            "logit_range": np.abs(logits).max(),
        })
    return results


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--vectors", type=int, default=20000)
    args = parser.parse_args()
    if not NET_TEST.exists():
        sys.exit(f"build native first: {NET_TEST} is missing")
    rng = np.random.default_rng(1)
    cases = [
        ("tanh-start", "tanh", 1.0, 1.0),
        ("tanh-large-weights", "tanh", 4.0, 1.0),
        ("tanh-large-inputs", "tanh", 1.0, 5.0),
        ("relu-start", "relu", 1.0, 1.0),
        ("relu-large", "relu", 3.0, 3.0),
    ]
    rows = []
    with tempfile.TemporaryDirectory() as tmp:
        for case in cases:
            rows += run_case(*case, args.vectors, Path(tmp), rng)
    print(f"{'case':20} {'device':6} {'max logit diff':>14} {'max value diff':>14} {'max logp diff':>13}"
          f" {'top same':>9} {'sample same':>11} {'logit range':>11}")
    worst = 0.0
    for r in rows:
        print(f"{r['case']:20} {r['device']:6} {r['logit_diff']:14.2e} {r['value_diff']:14.2e} "
              f"{r['logp_diff']:13.2e} {r['top_action_same']:9.5f} {r['sampled_same']:11.5f} {r['logit_range']:11.3f}")
        worst = max(worst, r["logit_diff"] / max(1.0, r["logit_range"]), r["logp_diff"])
    print(f"worst relative difference: {worst:.2e}")


if __name__ == "__main__":
    main()
