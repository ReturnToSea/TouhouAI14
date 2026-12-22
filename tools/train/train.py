"""PPO training on the real game: 12 copies (3 per section), synchronous rounds, no time limit.

    .venv\\Scripts\\python tools/train/train.py --name NAME [--resume] [--copies 12]

Start it as a desktop.ps1 job so it outlives the terminal. It runs until runs/NAME/stop exists,
then saves a checkpoint and stops every copy it started. --resume carries on from
runs/NAME/checkpoints/latest.pt (networks, optimizer, update count): the copies are new, and redo
their setup passes. Settings and their reasons are in docs/notes/design.md.

Each round: wait for every copy's step buffer to fill, work out advantages (GAE, with the value at
cut-offs and at the end of each buffer), normalize them per section, run the PPO update on the
GPU, and publish the new weights. A copy that exits, or isn't recording steps 30 s into a round
while the others carry on, is replaced by a new copy for the same section (dropped instead after too
many replacements in an hour). One that is only slow gets up to 2 minutes.

Writes to runs/NAME/: status.json (rewritten as it goes), rounds.jsonl (one line per round:
timings, losses, and per-section episode stats from the copies' own episode files), events.jsonl
(dropped copies, checkpoints, stops), copies.json, and checkpoints/.
"""

import argparse
import collections
import ctypes
import json
import os
import subprocess
import sys
import threading
import time
from pathlib import Path

import numpy as np
import torch

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from net import PolicyValue, grow_inputs  # noqa: E402
from rollout import END_CUTOFF, END_NONE, Steps, Weights, weights_tag  # noqa: E402
import sections as S  # noqa: E402
from choose import SectionChooser  # noqa: E402
import run_random  # noqa: E402
from run_random import REPO, Run, alive, check, desktop, launch, setup_copy, stop  # noqa: E402

SETTINGS = {
    "gamma": 0.995,          # per decision (design.md)
    "lam": 0.95,
    "reward_scale": 0.01,    # the critic learns returns / 100
    "lr": 3e-4,              # at the start; falls in a straight line to 0 over --total-updates (decided 2026-12-19)
    "clip": 0.2,
    "epochs": 4,
    "minibatch": 8192,
    "entropy": 0.01,
    "value_weight": 0.5,
    "max_grad_norm": 0.5,
    "hidden": 128,
    "checkpoint_minutes": 5,
    "keep_checkpoint_minutes": 30,
}


_kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
_kernel32.OpenProcess.restype = ctypes.c_void_p
_kernel32.OpenProcess.argtypes = (ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32)
_kernel32.GetExitCodeProcess.argtypes = (ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint32))
_kernel32.CloseHandle.argtypes = (ctypes.c_void_p,)


def process_alive(pid):
    """Cheap enough to call every couple of seconds (tasklist takes ~0.1 s)."""
    handle = _kernel32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        return False
    code = ctypes.c_uint32()
    ok = _kernel32.GetExitCodeProcess(handle, ctypes.byref(code))
    _kernel32.CloseHandle(handle)
    return bool(ok) and code.value == 259  # STILL_ACTIVE


def advantages(records, tail_value, gamma, lam, scale):
    """GAE over one copy's buffer, in order. Deaths and boss ends are terminal; a cut-off continues
    with the value of the state reached (end_value); the buffer's last step with the tail value."""
    n = len(records)
    reward = records["reward"].astype(np.float64) * scale
    value = records["value"].astype(np.float64)
    end = records["end"]
    adv = np.zeros(n)
    running = 0.0
    for t in range(n - 1, -1, -1):
        if end[t] == END_NONE:
            next_value = value[t + 1] if t + 1 < n else tail_value
            delta = reward[t] + gamma * next_value - value[t]
            running = delta + gamma * lam * running
        else:
            next_value = records["end_value"][t] if end[t] == END_CUTOFF else 0.0
            running = reward[t] + gamma * next_value - value[t]
        adv[t] = running
    return adv, adv + value


class EpisodeTail:
    """Reads the episodes a copy's hook has written since the last call."""

    def __init__(self, path):
        self.path, self.offset, self.header = path, 0, None

    def new(self):
        if not self.path.exists():
            return []
        with open(self.path, "rb") as f:
            f.seek(self.offset)
            data = f.read()
        cut = data.rfind(b"\n") + 1  # complete lines only; the rest is still being written
        self.offset += cut
        complete = data[:cut].decode(errors="replace").split("\n")[:-1]
        rows = []
        for line in complete:
            fields = line.strip().split(",")
            if self.header is None:
                self.header = fields
                continue
            if len(fields) == len(self.header):
                rows.append(dict(zip(self.header, fields)))
        return rows


def finite(model):
    return all(torch.isfinite(p).all() for p in model.parameters())


def save_checkpoint(path, model, optimizer, update, totals, s):
    """Written beside the file, then renamed over it: a kill or power cut mid-write leaves the old one."""
    temporary = path.with_name(path.name + ".tmp")
    torch.save({"model": model.state_dict(), "optimizer": optimizer.state_dict(), "update": update,
                "totals": totals, "settings": s}, temporary)
    os.replace(temporary, path)


def section_stats(rows):
    if not rows:
        return {"episodes": 0}
    f = lambda k: np.array([float(r[k]) for r in rows])  # noqa: E731
    end = f("end")
    return {
        "episodes": len(rows),
        "return": round(float(f("return").mean()), 2),
        "frames": round(float(f("frames").mean()), 1),
        "damage": round(float(f("damage").mean()), 2),
        "phase_bonus": round(float(f("phase").mean()), 3),
        "deaths": int((end == 1).sum()),
        "cutoffs": int((end == 2).sum()),
        "boss_done": int((end == 3).sum()),
        "boss_beaten": int((f("clear") > 0).sum()),
    }


DIAGNOSE_FIELDS = ("frame", "game_frames", "stage_frame", "player_state", "game_mode", "speed", "weights_update",
                   "ai_train", "ai_sync", "train_frames", "sync_wait_ms", "ai_episodes")


def diagnose(copies):
    """Each copy's state, read twice a second apart, so it shows whether its frames still advance."""
    def read(c):
        state = {"alive": alive(c["pid"])}
        try:
            state.update({f: c["hook"].get(f) for f in DIAGNOSE_FIELDS})
        except Exception as e:  # noqa: BLE001
            state["hook_error"] = repr(e)
        try:
            h = c["steps"].header()
            state.update(steps_count=h["count"], steps_full=h["full"], steps_update=h["update"])
        except Exception as e:  # noqa: BLE001
            state["steps_error"] = repr(e)
        return state
    first = {c["job"]: read(c) for c in copies}
    time.sleep(1.0)
    out = {}
    for c in copies:
        second = read(c)
        second["frames_in_1s"] = (second.get("frame", 0) or 0) - (first[c["job"]].get("frame", 0) or 0)
        second["game_frames_in_1s"] = (second.get("game_frames", 0) or 0) - (first[c["job"]].get("game_frames", 0) or 0)
        second["steps_in_1s"] = (second.get("steps_count", 0) or 0) - (first[c["job"]].get("steps_count", 0) or 0)
        out[c["job"]] = second
    return out


STALL_SECONDS = 30  # into a round: a copy that isn't recording steps by now is replaced
SLOW_SECONDS = 120  # a copy that is still recording steps gets this long


def only_slow(state, update, waited):
    """Whether an unfinished copy (its diagnose() state) should be waited for, not replaced: it is
    recording steps, or finished while being looked at. Steps, not frames: a copy taken out of AI
    mode keeps running its game but never fills its buffer."""
    return bool(waited < SLOW_SECONDS and state.get("alive") and state.get("steps_update") == update
                and (state.get("steps_full") or state.get("steps_in_1s", 0) > 0))


def share_steps(jobs, speeds, new, total, floor, cap):
    """Steps each copy records next round. Shares follow measured speed, at least `floor` and at most
    `cap` each. A copy in `new` (it joined the run under way) stays at the floor until its speed is
    measured. At the start of a run nothing is measured, and all get the same."""
    known = sorted(speeds[j] for j in jobs if j in speeds)
    fallback = known[len(known) // 2] if known else 1.0
    quota = {j: floor for j in jobs}
    free = {j: speeds.get(j, fallback) for j in jobs if j in speeds or j not in new}
    left = total - floor * len(jobs)
    while left > 0 and free:
        weight = sum(free.values())
        extra = {j: left * r / weight for j, r in free.items()}
        left = 0
        for j in list(free):
            want = quota[j] + extra[j]
            if want >= cap:
                left += want - cap
                quota[j] = cap
                del free[j]
            else:
                quota[j] = want
    return {j: int(q) for j, q in quota.items()}


def ppo_update(model, optimizer, batch, s, device):
    inputs = torch.from_numpy(batch["inputs"]).to(device)
    actions = torch.from_numpy(batch["action"]).long().to(device)
    old_logp = torch.from_numpy(batch["log_probability"]).to(device)
    adv = torch.from_numpy(batch["adv"]).float().to(device)
    returns = torch.from_numpy(batch["returns"]).float().to(device)
    n = len(actions)
    stats = {"policy_loss": [], "value_loss": [], "entropy": [], "kl": [], "clipped": []}
    for _ in range(s["epochs"]):
        order = torch.randperm(n, device=device)
        for start in range(0, n, s["minibatch"]):
            i = order[start:start + s["minibatch"]]
            logits, value = model(inputs[i])
            dist = torch.distributions.Categorical(logits=logits)
            logp = dist.log_prob(actions[i])
            ratio = torch.exp(logp - old_logp[i])
            a = adv[i]
            policy_loss = -torch.min(ratio * a, torch.clamp(ratio, 1 - s["clip"], 1 + s["clip"]) * a).mean()
            value_loss = 0.5 * ((value - returns[i]) ** 2).mean()
            entropy = dist.entropy().mean()
            loss = policy_loss + s["value_weight"] * value_loss - s["entropy"] * entropy
            optimizer.zero_grad()
            loss.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), s["max_grad_norm"])
            optimizer.step()
            with torch.no_grad():
                stats["policy_loss"].append(policy_loss.item())
                stats["value_loss"].append(value_loss.item())
                stats["entropy"].append(entropy.item())
                stats["kl"].append((old_logp[i] - logp).mean().item())
                stats["clipped"].append(((ratio - 1).abs() > s["clip"]).float().mean().item())
    out = {k: round(float(np.mean(v)), 5) for k, v in stats.items()}
    with torch.no_grad():
        values = torch.cat([model(inputs[j:j + 16384])[1] for j in range(0, n, 16384)])
        out["explained_variance"] = round(float(1 - torch.var(returns - values) / (torch.var(returns) + 1e-8)), 4)
    return out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--name", required=True)
    parser.add_argument("--per-section", default="3,3,3,3",
                        help="copies for sections 1 to 4, for example 5,3,1,3")
    parser.add_argument("--build", default="build", help="native/<folder> to launch, e.g. build-next")
    parser.add_argument("--max-replacements", type=int, default=3,
                        help="replacements per section within an hour before a failing copy is dropped instead")
    parser.add_argument("--resume", action="store_true")
    parser.add_argument("--eval-updates", type=int, default=0,
                        help="every N updates, keep that checkpoint and evaluate it (greedy, fixed starts, "
                             "--eval-seeds) as its own desktop job, one at a time; tools/train/evals.py tabulates them")
    parser.add_argument("--eval-seeds", default="1001,1002,1003,1004,1005,1007")
    parser.add_argument("--eval-full-runs", type=int, default=100,
                        help="full Stage 1 runs per seed in each automatic evaluation (0 for none); needs a "
                             "hook build with full runs (ai_eval 2, from 2026-12-18)")
    parser.add_argument("--refresh-updates", type=int, default=0,
                        help="give each copy fresh start points every N updates, staggered across copies: a new "
                             "copy for the same section plays its own setup pass, joins, and the old one stops (0: off)")
    parser.add_argument("--seed", type=int, default=0)
    parser.add_argument("--total-updates", type=int, default=10000,
                        help="planned length: the learning rate falls in a straight line from its start value to 0 "
                             "over this many updates, and the run stops after the last (0: constant rate, no end). "
                             "To extend a run, --resume with a larger value: the decay stretches from where it is")
    parser.add_argument("--stop-at", type=int, default=0,
                        help="stop after this many updates, before the planned length, leaving the decay planned "
                             "for --total-updates (a short test that matches a longer run's early updates; 0: off)")
    parser.add_argument("--whole-game", type=int, default=0, metavar="N",
                        help="whole-game training (agreed 2026-12-21): N copies that each train one of the 27 sections "
                             "and change section at each refresh (--refresh-updates), chosen by choose.py; "
                             "--full-copies then play whole-game episodes (ai_full_stage 2). --per-section is ignored")
    parser.add_argument("--max-gap", type=int, default=600,
                        help="whole-game: a section not practised for this many updates goes first (choose.py)")
    parser.add_argument("--quotas", type=int, default=None, choices=(0, 1),
                        help="per-copy step quotas by speed (default: on with --whole-game, off otherwise)")
    parser.add_argument("--min-quota", type=int, default=512, help="the fewest steps a copy gives each round")
    parser.add_argument("--full-copies", type=int, default=0,
                        help="copies whose episodes are the whole of Stage 1 (ai_full_stage), besides --per-section")
    parser.add_argument("--init-from", default="",
                        help="RUN/CHECKPOINT: start from that checkpoint's network, optimizer and update count "
                             "(a new run carrying on from another; --resume is for the run's own latest)")
    args = parser.parse_args()
    run_random.BUILD = REPO / "native" / args.build
    run_random.HIDDEN = SETTINGS["hidden"]
    if args.quotas is None:
        args.quotas = 1 if args.whole_game else 0
    if args.whole_game:
        counts = None
        assert args.refresh_updates > 0, "--whole-game changes sections at refreshes: give --refresh-updates"
        slots = [None] * args.whole_game  # sections chosen below, once the run state is loaded
    else:
        counts = [int(n) for n in args.per_section.split(",")]
        assert len(counts) == 4 and sum(counts) > 0, "--per-section needs four counts"
        slots = [section for section, n in zip((1, 2, 3, 4), counts) for _ in range(n)]
    full_from = len(slots)  # slot numbers past this play full-stage episodes
    full_kind = 2 if args.whole_game else 1  # ai_full_stage: whole game, or Stage 1
    slots += [1] * args.full_copies
    s = SETTINGS
    run = Run(args.name)
    checkpoints = run.dir / "checkpoints"
    checkpoints.mkdir(exist_ok=True)
    stop_file = run.dir / "stop"
    if stop_file.exists():
        stop_file.unlink()
    device = "cuda" if torch.cuda.is_available() else "cpu"

    def event(**values):
        values["time"] = time.strftime("%Y-%m-%dT%H:%M:%S")
        with open(run.dir / "events.jsonl", "a") as f:
            f.write(json.dumps(values) + "\n")

    def kind(c):
        """A copy's section for counts and events: 1 to 27, or "full" for a full-stage copy."""
        return "full" if c.get("full") else c["section"]

    # Whole-game section choice (choose.py), carried on from the run's own rounds. section_updates:
    # copy-updates per section, kept in sections.json as a record.
    TRAINABLE = [k for k in S.SECTIONS if k not in S.NOT_TRAINED]  # 24: 180 frames long
    section_file = run.dir / "sections.json"
    try:
        section_updates = {int(k): v for k, v in json.loads(section_file.read_text()).items()}
    except (OSError, ValueError):
        section_updates = {}
    chooser = SectionChooser(TRAINABLE, np.random.default_rng([args.seed + 7, int(time.time())]), args.max_gap)
    if args.whole_game and args.resume and (run.dir / "rounds.jsonl").exists():
        with open(run.dir / "rounds.jsonl", encoding="utf-8") as f:
            chooser.load(f)

    copies, launched = [], []
    model = optimizer = None
    update = 0
    totals = {"steps": 0, "episodes": 0, "rounds": 0}
    # Sampled play over the last 250 updates, per section: deaths and episodes (decided 2026-12-19).
    recent = collections.deque(maxlen=250)

    def learning_rate(k):
        """For update k (counted from 1)."""
        if args.total_updates <= 0:
            return s["lr"]
        return s["lr"] * max(0.0, 1.0 - (k - 1) / args.total_updates)
    try:
        run.set(phase="launching", settings=s, total_updates=args.total_updates, device=device, error=None,
                th14_left=None,
                per_section=counts, replacements=0)
        session = time.strftime("%m%d-%H%M%S")  # new copy names each start, so a resume never reuses a job
        for n, section in enumerate(slots):
            job = f"{args.name}-{session}-c{n + 1}"
            if section is None:
                section, _ = chooser.choose({c["section"] for c in copies if not c["full"]}, update)
            copies.append({"job": job, "section": section, "slot": n + 1, "pid": launch(job),
                           "full": full_kind if n >= full_from else False, "weights_tag": weights_tag(args.name)})
            launched.append(copies[-1])
            time.sleep(1)

        def write_copies():
            (run.dir / "copies.json").write_text(json.dumps(
                [{k: c.get(k, False) for k in ("job", "pid", "section", "slot", "full")} for c in copies], indent=1))

        write_copies()
        run.set(phase="setup")
        errors = []
        weights_ready = threading.Event()
        threads = [threading.Thread(target=setup_copy, args=(c, weights_ready, errors)) for c in copies]
        for t in threads:
            t.start()
        # The network's input size comes from whichever copy makes its step buffer first. (Waiting on
        # copy 1 alone failed a start when copy 1 needed a relaunch; the time allows for one.)
        deadline = time.monotonic() + 420
        first = None
        while first is None:
            for c in copies:
                try:
                    first = Steps(c["pid"])
                    break
                except (RuntimeError, OSError, ValueError):
                    pass
            if first is None:
                if time.monotonic() > deadline:
                    raise RuntimeError("no step buffer from any copy")
                time.sleep(0.2)
        torch.manual_seed(args.seed)
        model = PolicyValue(first.inputs, s["hidden"]).to(device)
        optimizer = torch.optim.Adam(model.parameters(), lr=s["lr"], eps=1e-5)
        if args.resume or args.init_from:
            source = checkpoints / "latest.pt" if args.resume else \
                REPO / "runs" / args.init_from.split("/")[0] / "checkpoints" / f"{args.init_from.split('/')[1]}.pt"
            saved = torch.load(source, map_location=device)
            grown = grow_inputs(saved, first.inputs)
            if grown:
                event(kind="inputs added", count=grown, inputs=first.inputs)
            model.load_state_dict(saved["model"])
            optimizer.load_state_dict(saved["optimizer"])
            update, totals = saved["update"], saved["totals"]
            event(kind="resumed" if args.resume else "initialized", source=str(source), update=update)
        weights = Weights(model, weights_tag(args.name))
        update += 1
        weights.publish(model, update)
        weights_ready.set()
        for t in threads:
            t.join()
        for e in errors:
            event(kind="setup failed", detail=e)
        copies = [c for c in copies if "hook" in c and not any(e.startswith(c["job"] + ":") for e in errors)]
        for c in copies:
            c["steps"] = Steps(c["pid"])
            c["quota"] = c["steps"].wanted()  # 4096 until the quotas are set (the first buffer is under way)
            c["episodes"] = EpisodeTail(REPO / "runs" / c["job"] / "hook.log.episodes")
        run.set(phase="running", copies_alive=len(copies))
        started = last_checkpoint = last_kept = time.monotonic()
        last = started

        # Watchdog: a copy that exits, or stalls while the others carry on, is replaced by a new
        # copy for the same section. The new copy plays its setup pass in the background and joins
        # at the start of a round once ready. Too many replacements for one section in an hour, and
        # a failing copy is dropped instead, so a broken section can't relaunch forever.
        pending, failures = [], {}
        replacement_count = [0]

        def start_copy(new):
            def work():
                try:
                    new["pid"] = launch(new["job"])
                    launched.append(new)
                    errs = []
                    setup_copy(new, weights_ready, errs)  # weights_ready is already set
                    if errs:
                        raise RuntimeError("; ".join(errs))
                    new["steps"] = Steps(new["pid"])
                    if args.quotas:
                        # A new copy starts at the smallest quota until its speed is measured. It used
                        # to start at the quota of the copy it replaced, often a different section's:
                        # Stage 4's boss got 8,473 steps where its share is about 1,250, and was replaced
                        # as stalled (whole-run1, update 16,961). Never below the steps already written.
                        new["joined"] = True
                        new["steps"].set_wanted(max(args.min_quota, new["steps"].header()["count"] + 64))
                    new["quota"] = new["steps"].wanted()
                    new["episodes"] = EpisodeTail(REPO / "runs" / new["job"] / "hook.log.episodes")
                    new["ready"] = True
                except Exception as e:  # noqa: BLE001 - recorded at the next round
                    new["error"] = repr(e)

            threading.Thread(target=work, daemon=True).start()
            pending.append(new)

        # Fresh start points: copy slot i refreshes at updates i * N / copies + k * N, one at a time.
        refresh_count = [0]
        slots = sorted(c["slot"] for c in copies)
        last_refresh = {slot: update for slot in slots}

        def refresh_due():
            n = args.refresh_updates
            if n <= 0 or any(p.get("refreshes") for p in pending):
                return None
            # The slot that has waited longest goes first, so frequent refreshes can't starve any.
            for i, slot in sorted(enumerate(slots), key=lambda kv: last_refresh[kv[1]] - kv[0] * n // len(slots)):
                offset = i * n // len(slots)
                # (and not again within half a period, e.g. right after the run starts)
                due = update - offset >= 0 and (update - offset) // n > (last_refresh[slot] - offset) // n \
                    and update - last_refresh[slot] >= n // 2
                old = next((c for c in copies if c["slot"] == slot), None)
                if due and old and not any(p["slot"] == slot for p in pending):
                    return old
            return None

        def refresh(old):
            last_refresh[old["slot"]] = update
            refresh_count[0] += 1
            section, how = old["section"], None
            if args.whole_game and not old.get("full"):
                held = {c["section"] for c in copies + pending if not c.get("full") and c is not old}
                section, how = chooser.choose(held, update)
            new = {"job": f"{args.name}-{session}-c{old['slot']}-f{refresh_count[0]}", "section": section,
                   "slot": old["slot"], "full": old.get("full", False), "weights_tag": weights_tag(args.name),
                   "refreshes": old["job"]}
            event(kind="refresh started", job=old["job"], new_job=new["job"], section=kind(old),
                  new_section=kind(new), chosen_by=how, update=update)
            start_copy(new)

        def replace(old, reason, state=None):
            stop(old["job"], old["pid"])
            # A refresh already under way for this slot becomes the replacement.
            refreshing = next((p for p in pending if p.get("refreshes") == old["job"]), None)
            if refreshing:
                refreshing["refreshes"] = None
                event(kind="copy replaced", job=old["job"], new_job=refreshing["job"], section=kind(old),
                      reason=reason + " (its refresh takes over)", state=state, update=update)
                return
            now = time.monotonic()
            recent = [t for t in failures.get(kind(old), []) if now - t < 3600]
            if len(recent) >= args.max_replacements:
                event(kind="copy dropped", job=old["job"], section=kind(old), reason=reason,
                      detail=f"{len(recent)} replacements for this section in the last hour", state=state,
                      update=update)
                failures[kind(old)] = recent
                return
            failures[kind(old)] = recent + [now]
            replacement_count[0] += 1
            new = {"job": f"{args.name}-{session}-c{old['slot']}-r{replacement_count[0]}",
                   "section": old["section"], "slot": old["slot"], "full": old.get("full", False),
                   "weights_tag": weights_tag(args.name)}
            event(kind="copy replaced", job=old["job"], new_job=new["job"], section=kind(old), reason=reason,
                  state=state, update=update)
            run.set(replacements=replacement_count[0])
            start_copy(new)

        evaluating = [None]
        speeds = {}  # steps per second while collecting, per copy job (averaged over rounds)

        def set_quotas(filled, round_start):
            """Per-copy step quotas (agreed 2026-12-21): every round waited for the slowest copy, and
            in the whole game Stage 4's copies run 10 times slower than Stage 1's. Each copy's share of
            the round's steps follows its own speed, so they all fill at about the same time; at
            least --min-quota each, and the same total as before (4096 a copy)."""
            for c in copies:
                c["rounds"] = c.get("rounds", 0) + 1
                # A copy's first round says nothing: its buffer began filling before the round did.
                if c["job"] in filled and c["rounds"] > 1:
                    rate = c["quota"] / max(filled[c["job"]] - round_start, 0.02)
                    old = speeds.get(c["job"])
                    speeds[c["job"]] = rate if old is None else 0.5 * old + 0.5 * rate
            total = 4096 * len(copies)
            quota = share_steps([c["job"] for c in copies], speeds, {c["job"] for c in copies if c.get("joined")},
                                total, min(args.min_quota, total // len(copies)),
                                min(c["steps"].capacity for c in copies))
            for c in copies:
                c["quota"] = quota[c["job"]]
                c["steps"].set_wanted(c["quota"])

        def evaluate_due():
            """Keeps update N's checkpoint and starts its evaluation, unless the last is still running."""
            if args.eval_updates <= 0 or (update - 1) % args.eval_updates or update - 1 == 0:
                return
            tag = f"update-{update - 1}"
            save(tag)
            if evaluating[0]:
                status = REPO / "runs" / evaluating[0] / "status.json"
                try:
                    phase = json.loads(status.read_text()).get("phase", "")
                except (OSError, ValueError):
                    phase = ""
                if not phase.startswith("done") and phase != "failed":
                    event(kind="evaluation skipped", checkpoint=tag, busy=evaluating[0], update=update - 1)
                    return
            name = f"{args.name}-eval-{update - 1}"
            # Whole game: 3 seeds (the first three), as agreed; Stage 1 runs used all of --eval-seeds.
            eval_seeds = ",".join(args.eval_seeds.split(",")[:3]) if args.whole_game else args.eval_seeds
            desktop("-Action", "start", "-Job", f"{name}-job", "-Exe", sys.executable, "-Cwd", str(REPO),
                    "-ArgLine", f"tools\\train\\evaluate.py --name {name} --run {args.name} --checkpoint {tag} "
                                f"--seeds {eval_seeds} --policies greedy --build {args.build} " +
                                # Whole game (agreed 2026-12-21): 20 episodes a seed in every section, and
                                # 20 whole-game runs a seed. Stage 1: 100 episodes a seed, full Stage 1 runs.
                                (f"--sections all --episodes 20 --full-runs 20 --whole-game" if args.whole_game
                                 else f"--episodes 100 --full-runs {args.eval_full_runs}"))
            evaluating[0] = name
            event(kind="evaluation started", checkpoint=tag, name=name, update=update - 1)

        def save(tag="latest"):
            save_checkpoint(checkpoints / f"{tag}.pt", model, optimizer, update, totals, s)

        while not stop_file.exists() and (copies or pending):
            for new in [p for p in pending if p.get("ready") or p.get("error")]:
                pending.remove(new)
                if new.get("ready"):
                    old = next((c for c in copies if c["job"] == new.get("refreshes")), None)
                    if old:
                        copies.remove(old)
                        stop(old["job"], old["pid"])
                    copies.append(new)
                    event(kind="refreshed" if new.get("refreshes") else "copy joined", job=new["job"],
                          replaced=new.get("refreshes"), section=kind(new), update=update)
                    write_copies()
                elif new.get("refreshes"):
                    # The old copy is still training: only this attempt is lost.
                    event(kind="refresh failed", job=new["job"], section=kind(new), error=new["error"])
                    if "pid" in new:
                        stop(new["job"], new["pid"])
                else:
                    event(kind="replacement failed", job=new["job"], section=kind(new), error=new["error"])
                    if "pid" in new:
                        replace(new, "replacement failed")
            due = refresh_due()
            if due:
                refresh(due)
            if not copies:
                time.sleep(0.5)
                continue
            # Every live copy's buffer, full with this round's weights.
            filled = {}
            # A round normally takes about 1.5 s; every other copy waits while one is stuck.
            waiting_since = time.monotonic()
            deadline = waiting_since + STALL_SECONDS
            slow_noted = False
            next_alive_check = time.monotonic() + 2
            while len(filled) < len(copies):
                for c in copies:
                    if c["job"] not in filled and c["steps"].full() and c["steps"].header()["update"] == update:
                        filled[c["job"]] = time.monotonic()
                if time.monotonic() > next_alive_check:
                    next_alive_check = time.monotonic() + 2
                    dead = [c for c in copies if c["job"] not in filled and not alive(c["pid"])]
                    for c in dead:
                        copies.remove(c)
                        replace(c, "exited")
                    if dead:
                        write_copies()
                        continue
                if len(filled) < len(copies) and time.monotonic() > deadline:
                    unfinished = [c for c in copies if c["job"] not in filled]
                    states = diagnose(unfinished)
                    waited = time.monotonic() - waiting_since
                    stalled = [c for c in unfinished if not only_slow(states[c["job"]], update, waited)]
                    if len(stalled) < len(unfinished) and not slow_noted:
                        slow_noted = True
                        event(kind="slow copies", update=update, quotas={c["job"]: c["quota"] for c in unfinished},
                              copies=states)
                    if not stalled:
                        deadline = time.monotonic() + 5
                        continue
                    if len(stalled) == len(copies) and len(copies) > 1 and not stop_file.exists():
                        # Every copy at once: a shared cause, not one broken copy. Keep them for
                        # inspection and keep waiting, recording their state every few minutes.
                        event(kind="all copies stalled", update=update, copies=states)
                        run.set(stalled_since=time.strftime("%Y-%m-%dT%H:%M:%S"))
                        deadline = time.monotonic() + 300
                        continue
                    for c in stalled:
                        copies.remove(c)
                        replace(c, "stalled", states.get(c["job"]))
                    write_copies()
                    deadline = time.monotonic() + 5  # any slow ones left are still waited for
                    continue
                if stop_file.exists() and len(filled) < len(copies):
                    break
                time.sleep(0.002)
            if stop_file.exists() and len(filled) < len(copies):
                break
            run.set(stalled_since=None)
            if not copies:
                continue
            all_full = time.monotonic()
            parts, problems = [], {}
            for c in copies:
                records, header = c["steps"].take()
                p = check(records)
                if header["count"] < c["quota"] or header["update"] != update or not header["full"]:
                    p.append(f"incomplete buffer: {header['count']} of {c['quota']} steps, "
                             f"update {header['update']}, full {header['full']}")
                if not np.isfinite(header["tail_value"]):
                    p.append("tail value not finite")
                if p:
                    # Left out of this round: one bad buffer would spread through the whole update.
                    problems[c["job"]] = p
                    continue
                adv, ret = advantages(records, header["tail_value"], s["gamma"], s["lam"], s["reward_scale"])
                parts.append((records, adv, ret))
            if problems:
                event(kind="buffers left out", update=update, problems=problems)
            if not parts:
                update += 1
                weights.publish(model, update)  # nothing to learn from: the copies go on with the same network
                continue
            batch = {k: np.concatenate([p[0][k] for p in parts]) for k in ("inputs", "action", "log_probability",
                                                                              "section")}
            batch["adv"] = np.concatenate([p[1] for p in parts])
            batch["returns"] = np.concatenate([p[2] for p in parts])
            for sec in np.unique(batch["section"]):
                m = batch["section"] == sec
                batch["adv"][m] = (batch["adv"][m] - batch["adv"][m].mean()) / (batch["adv"][m].std() + 1e-8)
            gathered = time.monotonic()
            lr = learning_rate(update)
            for group in optimizer.param_groups:
                group["lr"] = lr
            losses = ppo_update(model, optimizer, batch, s, device)
            losses["lr"] = lr
            if not finite(model):
                raise RuntimeError(f"the network has non-finite weights after update {update}; not published")
            trained = time.monotonic()
            if args.quotas:
                set_quotas(filled, last)  # before the new weights, which start every copy's next rollout
            update += 1
            weights.publish(model, update)
            published = time.monotonic()
            per_section = {}
            for c in copies:
                per_section.setdefault(kind(c), []).extend(c["episodes"].new())
            sections = {str(k): section_stats(v) for k, v in sorted(per_section.items(), key=lambda kv: str(kv[0]))}
            totals["steps"] += len(batch["action"])
            totals["episodes"] += sum(v["episodes"] for v in sections.values())
            totals["rounds"] += 1
            recent.append({k: (v.get("deaths", 0), v["episodes"]) for k, v in sections.items()})
            rolling = {}
            for row_sections in recent:
                for k, (d, n) in row_sections.items():
                    t = rolling.setdefault(k, [0, 0])
                    t[0] += d
                    t[1] += n
            death_rate = {k: {"deaths": d, "episodes": n, "rate": round(d / n, 4) if n else None}
                          for k, (d, n) in sorted(rolling.items())}
            if args.whole_game:
                for c in copies:
                    if not c.get("full"):
                        section_updates[c["section"]] = section_updates.get(c["section"], 0) + 1
                chooser.practised(update - 1, {c["section"] for c in copies if not c.get("full")},
                                  {int(k): (v.get("deaths", 0), v["episodes"]) for k, v in sections.items()
                                   if k.isdigit()})
                section_file.write_text(json.dumps({str(k): v for k, v in sorted(section_updates.items())}))
            row = {"update": update - 1, "time": time.strftime("%H:%M:%S"),
                   "collect_s": round(all_full - last, 3), "gather_s": round(gathered - all_full, 3),
                   "train_s": round(trained - gathered, 3), "copies": len(copies),
                   "steps": len(batch["action"]), **losses, "sections": sections, "problems": problems,
                   "quotas": {f'{c["slot"]}:{kind(c)}': c["quota"] for c in sorted(copies, key=lambda c: c["slot"])}}
            run.round(row)
            evaluate_due()
            last = published
            now = time.monotonic()
            if now - last_checkpoint > s["checkpoint_minutes"] * 60:
                save()
                last_checkpoint = now
                if now - last_kept > s["keep_checkpoint_minutes"] * 60:
                    save(f"update-{update - 1}")
                    last_kept = now
                event(kind="checkpoint", update=update - 1)
            run.set(update=update - 1, totals=totals, copies_alive=len(copies), copies_pending=len(pending),
                    elapsed_min=round((now - started) / 60, 1), last=row, lr=lr,
                    death_rate_last_250=death_rate, death_rate_updates=len(recent))
            if args.total_updates > 0 and update - 1 >= args.total_updates:
                break
            if args.stop_at > 0 and update - 1 >= args.stop_at:
                break
        save()
        reason = "stop file" if stop_file.exists() else \
            "planned length reached" if args.total_updates > 0 and update - 1 >= args.total_updates else \
            "stop-at reached" if args.stop_at > 0 and update - 1 >= args.stop_at else "no copies left"
        event(kind="stopped", update=update - 1, reason=reason)
        run.set(phase="stopped")
    except Exception as e:  # noqa: BLE001 - recorded in status
        if model is not None and optimizer is not None and update > 1 and finite(model):
            save_checkpoint(checkpoints / "latest.pt", model, optimizer, update, totals, s)
        run.set(phase="failed", error=repr(e))
        event(kind="failed", error=repr(e))
        raise
    finally:
        # Only copies still running: launched also holds every copy a refresh or replacement already
        # stopped (about 800 after a night), and stopping each again took many minutes at exit.
        # One entry per running game: alive() follows the handle held for each game launched here, so
        # an id an old copy left, since given to another program, never matches.
        seen, live = set(), []
        for c in reversed(launched):
            if c["pid"] not in seen and alive(c["pid"]):
                seen.add(c["pid"])
                live.append(c)
        for c in live:
            if "hook" in c:
                try:
                    c["hook"].set("ai_sync", 0)
                except Exception:  # noqa: BLE001
                    pass
        for c in live:
            stop(c["job"], c["pid"])
        run.set(th14_left=sum(alive(pid) for pid in {c["pid"] for c in launched}))



if __name__ == "__main__":
    main()
