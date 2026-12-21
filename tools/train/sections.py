"""The whole game's 27 sections in play order, numbered from 1 (native/episode.c SECTIONS, which
numbers them from 0). Each: (stage, kind, first boss phase, last boss phase or -1 for the rest)."""

OPENING, MIDBOSS, SECOND, BOSS = 0, 1, 2, 3
KIND_NAMES = {OPENING: "opening", MIDBOSS: "midboss", SECOND: "second stretch", BOSS: "boss"}

SECTIONS = {}
_n = 1
for _stage in range(1, 7):
    for _kind in (OPENING, MIDBOSS, SECOND):
        SECTIONS[_n] = (_stage, _kind, 0, -1)
        _n += 1
    # Stage 5's and Stage 6's boss fights are split by phase (7 and 10 phases).
    for first, last in {5: ((0, 3), (4, -1)), 6: ((0, 3), (4, 7), (8, -1))}.get(_stage, ((0, -1),)):
        SECTIONS[_n] = (_stage, BOSS, first, last)
        _n += 1
assert len(SECTIONS) == 27 and SECTIONS[21] == (5, BOSS, 4, -1) and SECTIONS[27] == (6, BOSS, 8, -1)

# Left out of section training: Stage 6's second stretch is 180 frames.
NOT_TRAINED = {24}


def stage(section):
    return SECTIONS[section][0]


def kind(section):
    return SECTIONS[section][1]


def final_part(section):
    """A boss section that ends with the boss beaten (not an earlier part of a split fight)."""
    return kind(section) == BOSS and SECTIONS[section][3] == -1


def name(section):
    s, k, first, last = SECTIONS[section]
    text = f"Stage {s} {KIND_NAMES[k]}"
    if k == BOSS and (first or last >= 0):
        text += f", phases {first + 1}-{last + 1}" if last >= 0 else f", phases {first + 1}-end"
    return text


def parse(text):
    """'all', '1,2,3' or '1-4,9' to a sorted list of section numbers."""
    if text.strip() == "all":
        return sorted(SECTIONS)
    out = set()
    for part in text.split(","):
        part = part.strip()
        if not part or part == "none":
            continue
        if "-" in part:
            a, b = part.split("-")
            out.update(range(int(a), int(b) + 1))
        else:
            out.add(int(part))
    return sorted(out)
